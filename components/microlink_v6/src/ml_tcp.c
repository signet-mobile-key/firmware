/**
 * @file ml_tcp.c
 * @brief MicroLink v2 TCP Socket API
 *
 * Provides TCP connections over the Tailscale VPN tunnel.
 * Uses standard BSD sockets routed through the WireGuard netif.
 *
 * lwIP routes 100.64.0.0/10 traffic through the WG netif automatically
 * (set up in ml_wg_mgr.c). This module triggers the WG handshake,
 * waits for tunnel establishment, then lets standard TCP through.
 *
 * Runs on the application's task. The peer table and WireGuard handshake
 * state belong to the wg_mgr task, so the handshake (and CallMeMaybe) is
 * requested through its queue (ML_PEER_REQ_HANDSHAKE), and the tunnel state
 * is read from the session table wg_mgr publishes (ml_wg_mgr_peer_is_up).
 */

#include "microlink_internal.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include <string.h>

static const char *TAG = "ml_tcp";

/* Ask wg_mgr for a handshake + CallMeMaybe toward dest */
static void tcp_request_handshake(microlink_t *ml, uint32_t dest_ip,
                                  const uint8_t *dest_ip6, bool is_ipv6) {
    esp_err_t err = ml_wg_mgr_post_request_addr(ml, ML_PEER_REQ_HANDSHAKE,
                                                 is_ipv6 ? 0 : dest_ip,
                                                 is_ipv6 ? dest_ip6 : NULL,
                                                 is_ipv6);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not queue WG handshake request (%s)", esp_err_to_name(err));
    }
}

static bool tcp_peer_is_up(microlink_t *ml, uint32_t dest_ip,
                           const uint8_t *dest_ip6, bool is_ipv6) {
    return ml_wg_mgr_peer_is_up_addr(ml, is_ipv6 ? 0 : dest_ip,
                                     is_ipv6 ? dest_ip6 : NULL, is_ipv6);
}

static void tcp_bind_source(microlink_t *ml, int fd, bool is_ipv6) {
    if (is_ipv6) {
#if LWIP_IPV6
        if (!ml->has_vpn_ip6) {
            ESP_LOGW(TAG, "No tailnet IPv6 address for source binding (continuing)");
            return;
        }
        struct sockaddr_in6 src;
        memset(&src, 0, sizeof(src));
        src.sin6_family = AF_INET6;
        src.sin6_port = 0;  /* ephemeral */
        memcpy(&src.sin6_addr, ml->vpn_ip6, 16);
        if (bind(fd, (struct sockaddr *)&src, sizeof(src)) != 0) {
            ESP_LOGW(TAG, "bind() to VPN IPv6 failed: errno=%d (continuing)", errno);
        } else {
            ip6_addr_t a6;
            char src_str[46];
            memcpy(a6.addr, ml->vpn_ip6, 16);
            ip6addr_ntoa_r(&a6, src_str, sizeof(src_str));
            ESP_LOGI(TAG, "TCP socket bound to VPN IPv6 %s", src_str);
        }
#endif
        return;
    }

    /* Bind to our VPN IP so lwIP routes through the WG netif.
     * Without this, the PPP default route may catch 100.x.x.x traffic
     * and send it out the cellular modem raw (unroutable). */
    if (ml->vpn_ip != 0) {
        struct sockaddr_in src = {
            .sin_family = AF_INET,
            .sin_port = 0,  /* ephemeral */
            .sin_addr.s_addr = htonl(ml->vpn_ip),
        };
        if (bind(fd, (struct sockaddr *)&src, sizeof(src)) != 0) {
            ESP_LOGW(TAG, "bind() to VPN IP failed: errno=%d (continuing)", errno);
        } else {
            char src_str[16];
            microlink_ip_to_str(ml->vpn_ip, src_str);
            ESP_LOGI(TAG, "TCP socket bound to VPN IP %s", src_str);
        }
    }
}

static int tcp_open_socket(microlink_t *ml, bool is_ipv6,
                           const struct timeval *tv, const struct timeval *rtv) {
    int family = is_ipv6 ? AF_INET6 : AF_INET;
    int fd = socket(family, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) {
        ESP_LOGE(TAG, "socket(AF_%s) failed: %d", is_ipv6 ? "INET6" : "INET", errno);
        return -1;
    }

    tcp_bind_source(ml, fd, is_ipv6);

    /* Set connect/send timeout */
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, tv, sizeof(*tv));

    /* Set recv timeout */
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, rtv, sizeof(*rtv));

    /* TCP keepalive for long-lived connections over VPN */
    int keepalive = 1;
    int keepidle = 30;
    int keepintvl = 10;
    int keepcnt = 3;
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &keepalive, sizeof(keepalive));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &keepidle, sizeof(keepidle));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &keepintvl, sizeof(keepintvl));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &keepcnt, sizeof(keepcnt));

    /* Disable Nagle for low-latency sends */
    int nodelay = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
    return fd;
}

/* ============================================================================
 * Internal Types
 * ========================================================================== */

struct microlink_tcp_socket {
    microlink_t *ml;
    int fd;
    bool peer_is_ipv6;
    uint32_t peer_ip;
    uint8_t peer_ip6[16];
    uint16_t peer_port;
    bool connected;
};

static microlink_tcp_socket_t *tcp_connect_common(microlink_t *ml, bool is_ipv6,
                                                   uint32_t dest_ip,
                                                   const uint8_t *dest_ip6,
                                                   uint16_t dest_port,
                                                   uint32_t timeout_ms) {
    if (!ml || dest_port == 0 ||
        (is_ipv6 ? (!dest_ip6 || !ml_addr_usable_v6(dest_ip6)) : dest_ip == 0)) {
        ESP_LOGE(TAG, "Invalid args");
        return NULL;
    }
    if (ml->state != ML_STATE_CONNECTED) {
        ESP_LOGE(TAG, "Not connected to Tailscale (state=%d)", ml->state);
        return NULL;
    }
#if !LWIP_IPV6
    if (is_ipv6) {
        ESP_LOGE(TAG, "IPv6 is not enabled");
        return NULL;
    }
#endif

    char ip_str[46];
    if (is_ipv6) {
        ip6_addr_t a6;
        memcpy(a6.addr, dest_ip6, 16);
        ip6addr_ntoa_r(&a6, ip_str, sizeof(ip_str));
    } else {
        microlink_ip_to_str(dest_ip, ip_str);
    }
    ESP_LOGI(TAG, "TCP connect to %s:%u (timeout=%lums)", ip_str, dest_port,
             (unsigned long)timeout_ms);

    /* Trigger WG handshake + DISCO to wake up the peer connection.
     * The tunnel may already be up if there's been recent traffic (wg_mgr
     * then leaves the session alone). */
    tcp_request_handshake(ml, dest_ip, dest_ip6, is_ipv6);

    /* Wait for WG tunnel to establish with this peer.
     * Poll the addr-aware session table — once the WG handshake completes,
     * lwIP can route TCP through the tunnel. Without a valid session,
     * connect() will fail with EHOSTUNREACH. */
    uint32_t wait_ms = 0;
    uint32_t max_wait = timeout_ms > 0 ? timeout_ms : 15000;
    bool tunnel_up = tcp_peer_is_up(ml, dest_ip, dest_ip6, is_ipv6);

    while (!tunnel_up && wait_ms < max_wait) {
        vTaskDelay(pdMS_TO_TICKS(500));
        wait_ms += 500;

        tunnel_up = tcp_peer_is_up(ml, dest_ip, dest_ip6, is_ipv6);

        /* Re-trigger handshake every 5s in case the first was dropped */
        if (!tunnel_up && (wait_ms % 5000) == 0) {
            ESP_LOGI(TAG, "WG tunnel not up after %lums, re-triggering handshake",
                     (unsigned long)wait_ms);
            tcp_request_handshake(ml, dest_ip, dest_ip6, is_ipv6);
        }
    }

    if (tunnel_up) {
        ESP_LOGI(TAG, "WG tunnel up after %lums", (unsigned long)wait_ms);
    } else {
        ESP_LOGW(TAG, "WG tunnel not up after %lums, attempting connect anyway",
                 (unsigned long)max_wait);
    }

    /* Set connect/send timeout */
    uint32_t remaining = (timeout_ms > wait_ms) ? (timeout_ms - wait_ms) : 10000;
    struct timeval tv = {
        .tv_sec = remaining / 1000,
        .tv_usec = (remaining % 1000) * 1000,
    };
    struct timeval rtv = { .tv_sec = 10, .tv_usec = 0 };

    int fd = tcp_open_socket(ml, is_ipv6, &tv, &rtv);
    if (fd < 0) return NULL;

    /* Connect */
    struct sockaddr_storage dest;
    socklen_t dest_len = 0;
    memset(&dest, 0, sizeof(dest));
    if (is_ipv6) {
        struct sockaddr_in6 *d6 = (struct sockaddr_in6 *)&dest;
        d6->sin6_family = AF_INET6;
        d6->sin6_port = htons(dest_port);
        memcpy(&d6->sin6_addr, dest_ip6, 16);
        dest_len = sizeof(*d6);
    } else {
        struct sockaddr_in *d4 = (struct sockaddr_in *)&dest;
        d4->sin_family = AF_INET;
        d4->sin_port = htons(dest_port);
        /* Convert host byte order IP to network byte order */
        d4->sin_addr.s_addr = htonl(dest_ip);
        dest_len = sizeof(*d4);
    }

    int64_t t_start = esp_timer_get_time();

    if (connect(fd, (struct sockaddr *)&dest, dest_len) != 0) {
        int err = errno;
        ESP_LOGE(TAG, "connect() to %s:%u failed: errno=%d", ip_str, dest_port, err);

        /* If tunnel wasn't ready, retry once after triggering handshake again */
        if (err == EHOSTUNREACH || err == ENETUNREACH || err == ETIMEDOUT) {
            close(fd);
            ESP_LOGI(TAG, "Retrying after re-triggering WG handshake...");
            tcp_request_handshake(ml, dest_ip, dest_ip6, is_ipv6);
            vTaskDelay(pdMS_TO_TICKS(3000));

            fd = tcp_open_socket(ml, is_ipv6, &tv, &rtv);
            if (fd < 0) return NULL;

            if (connect(fd, (struct sockaddr *)&dest, dest_len) != 0) {
                ESP_LOGE(TAG, "Retry connect() failed: errno=%d", errno);
                close(fd);
                return NULL;
            }
        } else {
            close(fd);
            return NULL;
        }
    }

    int64_t t_end = esp_timer_get_time();
    ESP_LOGI(TAG, "TCP connected to %s:%u (%ld ms)", ip_str, dest_port,
             (long)((t_end - t_start) / 1000));

    /* Allocate handle */
    microlink_tcp_socket_t *sock = calloc(1, sizeof(microlink_tcp_socket_t));
    if (!sock) {
        close(fd);
        return NULL;
    }
    sock->ml = ml;
    sock->fd = fd;
    sock->peer_is_ipv6 = is_ipv6;
    sock->peer_ip = is_ipv6 ? 0 : dest_ip;
    if (is_ipv6) memcpy(sock->peer_ip6, dest_ip6, 16);
    sock->peer_port = dest_port;
    sock->connected = true;

    return sock;
}

/* ============================================================================
 * Public API
 * ========================================================================== */

microlink_tcp_socket_t *microlink_tcp_connect(microlink_t *ml, uint32_t dest_ip,
                                                uint16_t dest_port,
                                                uint32_t timeout_ms) {
    return tcp_connect_common(ml, false, dest_ip, NULL, dest_port, timeout_ms);
}

microlink_tcp_socket_t *microlink_tcp_connect_ip6(microlink_t *ml,
                                                   const uint8_t dest_ip6[16],
                                                   uint16_t dest_port,
                                                   uint32_t timeout_ms) {
    return tcp_connect_common(ml, true, 0, dest_ip6, dest_port, timeout_ms);
}

esp_err_t microlink_tcp_send(microlink_tcp_socket_t *sock, const void *data, size_t len) {
    if (!sock || !sock->connected || sock->fd < 0) return ESP_ERR_INVALID_STATE;
    if (!data || len == 0) return ESP_ERR_INVALID_ARG;

    size_t sent = 0;
    while (sent < len) {
        int n = send(sock->fd, (const uint8_t *)data + sent, len - sent, 0);
        if (n <= 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                vTaskDelay(pdMS_TO_TICKS(10));
                continue;
            }
            ESP_LOGE(TAG, "TCP send failed: n=%d errno=%d (sent %d/%d)",
                     n, errno, (int)sent, (int)len);
            sock->connected = false;
            return ESP_FAIL;
        }
        sent += n;
    }

    return ESP_OK;
}

int microlink_tcp_recv(microlink_tcp_socket_t *sock, void *buffer, size_t len,
                        uint32_t timeout_ms) {
    if (!sock || !sock->connected || sock->fd < 0) return -1;
    if (!buffer || len == 0) return -1;

    if (timeout_ms > 0) {
        struct timeval tv = {
            .tv_sec = timeout_ms / 1000,
            .tv_usec = (timeout_ms % 1000) * 1000,
        };
        setsockopt(sock->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    }

    int n = recv(sock->fd, buffer, len, 0);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return 0;  /* Timeout, no data */
        }
        ESP_LOGE(TAG, "TCP recv failed: errno=%d", errno);
        sock->connected = false;
        return -1;
    }
    if (n == 0) {
        /* Peer closed connection */
        ESP_LOGI(TAG, "TCP peer closed connection");
        sock->connected = false;
        return -1;
    }

    return n;
}

bool microlink_tcp_is_connected(const microlink_tcp_socket_t *sock) {
    return sock && sock->connected && sock->fd >= 0;
}

void microlink_tcp_close(microlink_tcp_socket_t *sock) {
    if (!sock) return;

    if (sock->fd >= 0) {
        /* Graceful shutdown */
        shutdown(sock->fd, SHUT_RDWR);
        close(sock->fd);
        sock->fd = -1;
    }

    char ip_str[46];
    if (sock->peer_is_ipv6) {
        ip6_addr_t a6;
        memcpy(a6.addr, sock->peer_ip6, 16);
        ip6addr_ntoa_r(&a6, ip_str, sizeof(ip_str));
    } else {
        microlink_ip_to_str(sock->peer_ip, ip_str);
    }
    ESP_LOGI(TAG, "TCP socket to %s:%u closed", ip_str, sock->peer_port);

    sock->connected = false;
    free(sock);
}
