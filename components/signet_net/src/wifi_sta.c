#include "signet_net.h"
#include "net_internal.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "sdkconfig.h"
#if CONFIG_ESP_WIFI_ENTERPRISE_SUPPORT
#include "esp_eap_client.h"
#endif
#include "esp_log.h"
#include "esp_timer.h"
#include "signet_ui.h"
#include "signet_ui_system.h"
#include "signet_net_logic.h"
#include "signet_ota_health.h"
#include "signet_vpn.h"
#include "signet_cert.h"

#define WIFI_BIT_START BIT0
#define WIFI_BIT_GOT_IP BIT1
#define WIFI_BIT_DISCONNECTED BIT2
#define WIFI_BIT_STOP BIT3

static const char *TAG = "signet_wifi";

static signet_config_t s_cfg;
static EventGroupHandle_t s_events;
static TaskHandle_t s_task;
static esp_netif_t *s_sta_netif;
static volatile bool s_active;
static bool s_wifi_inited;
static bool s_handlers;
static uint32_t s_start_ms;

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static signet_net_status_t s_status = {SIGNET_WIFI_IDLE, SIGNET_VPN_DISABLED};

static void set_wifi_phase(signet_wifi_phase_t phase)
{
    portENTER_CRITICAL(&s_lock);
    s_status.wifi = phase;
    portEXIT_CRITICAL(&s_lock);
}

static void set_vpn_phase(signet_vpn_phase_t phase)
{
    portENTER_CRITICAL(&s_lock);
    s_status.vpn = phase;
    portEXIT_CRITICAL(&s_lock);
}

static void publish_status(void)
{
    signet_net_status_t status;
    portENTER_CRITICAL(&s_lock);
    status = s_status;
    portEXIT_CRITICAL(&s_lock);
    /* While the setup portal is active (including its login probe), keep the
     * particle display on the setup state and expose station details only to
     * the portal status API. */
    if (signet_net_setup_active()) {
        signet_ui_set_system_state(SIGNET_STATE_SETUP);
        return;
    }
    signet_state_id_t state = signet_net_logic_map_state(&status);
    signet_ui_set_system_state(state);
    signet_net_notify_state(state);
}

static void wifi_event_handler(void *arg, esp_event_base_t base,
                               int32_t id, void *data)
{
    (void)arg;
    (void)data;
    if (!s_active || !s_events) return;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        xEventGroupSetBits(s_events, WIFI_BIT_START);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupSetBits(s_events, WIFI_BIT_DISCONNECTED);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        /* ESP-IDF does not create the IPv6 link-local address itself. Without
         * it lwIP never runs ND6/SLAAC, even with IPv6 autoconfig enabled. */
        if (s_sta_netif) {
            esp_err_t err = esp_netif_create_ip6_linklocal(s_sta_netif);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "IPv6 link-local creation: %s", esp_err_to_name(err));
            }
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(s_events, WIFI_BIT_GOT_IP);
    }
}

#if CONFIG_SIGNET_VPN_ENABLED
static void vpn_state_changed(signet_vpn_state_t state, const char *error, void *ctx)
{
    (void)error;
    (void)ctx;
    if (!s_active) return;
    switch (state) {
    case SIGNET_VPN_CONNECTED:
        set_vpn_phase(SIGNET_VPN_CONNECTED);
        break;
    case SIGNET_VPN_NEEDS_LOGIN:
        set_vpn_phase(SIGNET_VPN_NEEDS_LOGIN);
        break;
    case SIGNET_VPN_ERROR:
        set_vpn_phase(SIGNET_VPN_ERROR);
        break;
    case SIGNET_VPN_STOPPED:
        set_vpn_phase(s_cfg.vpn_enabled ? SIGNET_VPN_CONNECTING : SIGNET_VPN_DISABLED);
        break;
    case SIGNET_VPN_CONNECTING:
    default:
        set_vpn_phase(SIGNET_VPN_CONNECTING);
        break;
    }
    publish_status();
}

#endif

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

static bool network_is_enterprise(uint8_t security)
{
    return security == SIGNET_WIFI_SECURITY_WPA2_ENTERPRISE ||
           security == SIGNET_WIFI_SECURITY_WPA3_ENTERPRISE;
}

static esp_err_t apply_network_config(const signet_wifi_network_t *net,
                                      bool *eap_enabled)
{
#if CONFIG_ESP_WIFI_ENTERPRISE_SUPPORT
    if (*eap_enabled) {
        esp_err_t derr = esp_wifi_sta_enterprise_disable();
        if (derr != ESP_OK && derr != ESP_ERR_INVALID_STATE) {
            return derr;
        }
        *eap_enabled = false;
    }
#else
    (void)eap_enabled;
#endif
    if (!net) return ESP_ERR_INVALID_ARG;

    wifi_config_t wc;
    memset(&wc, 0, sizeof wc);
    size_t ssid_len = strlen(net->ssid);
    if (ssid_len > sizeof wc.sta.ssid) ssid_len = sizeof wc.sta.ssid;
    memcpy(wc.sta.ssid, net->ssid, ssid_len);
    wc.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;

    bool enterprise = network_is_enterprise(net->security);
    switch (net->security) {
    case SIGNET_WIFI_SECURITY_OPEN:
        wc.sta.threshold.authmode = WIFI_AUTH_OPEN;
        wc.sta.pmf_cfg.capable = true;
        wc.sta.pmf_cfg.required = false;
        break;
    case SIGNET_WIFI_SECURITY_OWE:
        wc.sta.threshold.authmode = WIFI_AUTH_OWE;
        wc.sta.owe_enabled = 1;
        wc.sta.pmf_cfg.capable = true;
        wc.sta.pmf_cfg.required = true;
        break;
    case SIGNET_WIFI_SECURITY_WPA2_PSK:
        strlcpy((char *)wc.sta.password, net->password, sizeof wc.sta.password);
        wc.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
        wc.sta.pmf_cfg.capable = true;
        wc.sta.pmf_cfg.required = false;
        break;
    case SIGNET_WIFI_SECURITY_WPA3_PSK:
        strlcpy((char *)wc.sta.password, net->password, sizeof wc.sta.password);
        wc.sta.threshold.authmode = WIFI_AUTH_WPA3_PSK;
        wc.sta.pmf_cfg.capable = true;
        wc.sta.pmf_cfg.required = true;
        break;
    case SIGNET_WIFI_SECURITY_WPA2_ENTERPRISE:
        wc.sta.threshold.authmode = WIFI_AUTH_WPA2_ENTERPRISE;
        wc.sta.pmf_cfg.capable = true;
        wc.sta.pmf_cfg.required = false;
        break;
    case SIGNET_WIFI_SECURITY_WPA3_ENTERPRISE:
        wc.sta.threshold.authmode = WIFI_AUTH_WPA3_ENTERPRISE;
        wc.sta.pmf_cfg.capable = true;
        wc.sta.pmf_cfg.required = true;
        break;
    default:
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &wc);
    if (err != ESP_OK) return err;

    if (enterprise) {
#if CONFIG_ESP_WIFI_ENTERPRISE_SUPPORT
        int id_len = (int)strlen(net->identity);
        int pass_len = (int)strlen(net->password);
        err = esp_eap_client_set_identity((const unsigned char *)net->identity, id_len);
        if (err == ESP_OK) {
            err = esp_eap_client_set_username((const unsigned char *)net->identity, id_len);
        }
        if (err == ESP_OK) {
            err = esp_eap_client_set_password((const unsigned char *)net->password, pass_len);
        }
        if (err == ESP_OK) {
            err = esp_eap_client_set_phase2_method(ESP_EAP_PHASE2_MSCHAPV2);
        }
        if (err == ESP_OK) {
            err = esp_eap_client_set_eap_methods(ESP_EAP_TYPE_PEAP);
        }
        if (err == ESP_OK) {
            err = esp_wifi_sta_enterprise_enable();
        }
        if (err != ESP_OK) return err;
        *eap_enabled = true;
#else
        return ESP_ERR_NOT_SUPPORTED;
#endif
    }
    return ESP_OK;
}

static void cleanup_enterprise(bool *eap_enabled)
{
#if CONFIG_ESP_WIFI_ENTERPRISE_SUPPORT
    if (eap_enabled && *eap_enabled) {
        esp_err_t err = esp_wifi_sta_enterprise_disable();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            ESP_LOGW(TAG, "enterprise disable: %s", esp_err_to_name(err));
        }
        *eap_enabled = false;
    }
#else
    (void)eap_enabled;
#endif
}

static void schedule_next_network(unsigned *idx, unsigned *round_attempt,
                                  unsigned count, uint32_t now, uint32_t *retry_at)
{
    unsigned next = (*idx + 1u) % count;
    uint32_t delay;
    if (next == 0) {
        delay = signet_net_logic_backoff_ms(*round_attempt);
        if (*round_attempt < 1000u) (*round_attempt)++;
    } else {
        delay = 1000u;
    }
    *idx = next;
    *retry_at = now + delay;
}

static void sta_cleanup(bool wifi_started, bool destroy_netif)
{
    signet_https_portal_stop();
#if CONFIG_SIGNET_VPN_ENABLED
    signet_cert_stop();
    if (s_cfg.vpn_enabled) {
        signet_vpn_stop();
    }
#endif
    if (wifi_started && s_wifi_inited) {
        esp_wifi_stop();
        esp_wifi_deinit();
        s_wifi_inited = false;
    }
    if (destroy_netif && s_sta_netif) {
        esp_netif_destroy_default_wifi(s_sta_netif);
        s_sta_netif = NULL;
    }
}

static void station_task(void *arg)
{
    uint32_t start_ms = arg ? *(uint32_t *)arg : 0;
    if (start_ms == 0) start_ms = now_ms();
    signet_recovery_t recovery;
    signet_recovery_init(&recovery, start_ms);
    unsigned round_attempt = 0;
    unsigned net_idx = 0;
    uint32_t retry_at = 0;
    bool retry_pending = false;
    bool recovery_triggered = false;
    bool connected = false;
    bool connecting = false;
    uint32_t attempt_deadline = 0;
    bool eap_enabled = false;
    bool wifi_started = false;
    bool setup_coexist = signet_net_setup_active();
    bool owns_wifi = false;
    bool owns_sta_netif = true;
    uint32_t https_gen = 0;
    bool https_fail_reported = false;
#if CONFIG_SIGNET_VPN_ENABLED
    bool cert_started = false;
#endif

    set_wifi_phase(SIGNET_WIFI_IDLE);
    set_vpn_phase(s_cfg.vpn_enabled ? SIGNET_VPN_CONNECTING : SIGNET_VPN_DISABLED);
    publish_status();

    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "esp_netif_init: %s", esp_err_to_name(err));
        goto fail;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "event loop: %s", esp_err_to_name(err));
        goto fail;
    }
    if (setup_coexist) {
        s_sta_netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        if (!s_sta_netif) {
            ESP_LOGE(TAG, "setup station netif is unavailable");
            goto fail;
        }
        owns_sta_netif = false;
    } else {
        s_sta_netif = esp_netif_create_default_wifi_sta();
        if (!s_sta_netif) {
            ESP_LOGE(TAG, "could not create station netif");
            goto fail;
        }
    }
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&init);
    if (err == ESP_OK) {
        s_wifi_inited = true;
        owns_wifi = true;
    } else if (err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "esp_wifi_init: %s", esp_err_to_name(err));
        goto fail;
    }
    if (!s_handlers) {
        esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                            wifi_event_handler, NULL, NULL);
        esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                            wifi_event_handler, NULL, NULL);
        s_handlers = true;
    }

    esp_wifi_set_storage(WIFI_STORAGE_RAM);

    /* A login probe runs alongside the captive setup AP, so preserve APSTA
     * and leave the already-started Wi-Fi driver/AP under the setup owner. */
    setup_coexist = signet_net_setup_active();
    err = esp_wifi_set_mode(setup_coexist ? WIFI_MODE_APSTA : WIFI_MODE_STA);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "trying Wi-Fi network %s (%s)", s_cfg.wifi_networks[0].ssid,
                 signet_wifi_security_name(s_cfg.wifi_networks[0].security));
        err = apply_network_config(&s_cfg.wifi_networks[0], &eap_enabled);
    }
    if (err == ESP_OK && !setup_coexist) err = esp_wifi_start();
    /* This device is wall/USB powered and must stay reachable for HTTP,
     * Tailscale and OTA. Modem sleep delays inbound packets until the AP's
     * DTIM beacon (observed 200-700 ms RTT at this site), which stalls TLS,
     * DISCO/DERP and large OTA uploads. */
    if (err == ESP_OK) err = esp_wifi_set_ps(WIFI_PS_NONE);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "starting station failed: %s", esp_err_to_name(err));
        goto fail;
    }
    if (!setup_coexist) wifi_started = true;
#if CONFIG_SIGNET_VPN_ENABLED
    if (!setup_coexist && s_cfg.vpn_enabled && s_cfg.web_https) {
        signet_cert_start(true);
        cert_started = true;
    }
#endif

    /* Wait for STA_START before the first connect, then start reconnecting.
     * Setup coexistence shares an already-started driver/AP, so the one-shot
     * STA_START notification may belong to the setup owner. */
    EventBits_t bits = xEventGroupGetBits(s_events);
    if (!setup_coexist) {
        bits = xEventGroupWaitBits(
            s_events, WIFI_BIT_START | WIFI_BIT_STOP, pdTRUE, pdFALSE,
            pdMS_TO_TICKS(1000));
    }
    if (bits & WIFI_BIT_STOP) goto done;

    set_wifi_phase(SIGNET_WIFI_CONNECTING);
    publish_status();
    connecting = true;
    attempt_deadline = now_ms() + 10000u;
    xEventGroupClearBits(s_events, WIFI_BIT_GOT_IP | WIFI_BIT_DISCONNECTED);
    err = esp_wifi_connect();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "first connect: %s", esp_err_to_name(err));
        xEventGroupSetBits(s_events, WIFI_BIT_DISCONNECTED);
    }

    for (;;) {
        bits = xEventGroupWaitBits(s_events,
                                   WIFI_BIT_GOT_IP | WIFI_BIT_DISCONNECTED | WIFI_BIT_STOP,
                                   pdTRUE, pdFALSE, pdMS_TO_TICKS(1000));
        uint32_t now = now_ms();
        if (bits & WIFI_BIT_STOP) break;

#if CONFIG_SIGNET_VPN_ENABLED
        if (!cert_started && !signet_net_setup_active() &&
            s_cfg.vpn_enabled && s_cfg.web_https) {
            signet_cert_start(true);
            cert_started = true;
        }
#endif

        if (bits & WIFI_BIT_GOT_IP) {
            connected = true;
            connecting = false;
            retry_pending = false;
            round_attempt = 0;
            ESP_LOGI(TAG, "Wi-Fi connected to %s", s_cfg.wifi_networks[net_idx].ssid);
            if (!s_cfg.vpn_enabled) {
                signet_recovery_on_progress(&recovery);
            }
            set_wifi_phase(SIGNET_WIFI_CONNECTED);
            if (s_cfg.vpn_enabled) {
                set_vpn_phase(SIGNET_VPN_CONNECTING);
            } else {
                set_vpn_phase(SIGNET_VPN_DISABLED);
            }
            publish_status();
#if CONFIG_SIGNET_VPN_ENABLED
            if (s_cfg.vpn_enabled) {
                esp_err_t verr = signet_vpn_start(&s_cfg, vpn_state_changed, NULL);
                if (verr != ESP_OK) {
                    ESP_LOGE(TAG, "VPN start: %s", esp_err_to_name(verr));
                    set_vpn_phase(SIGNET_VPN_ERROR);
                    publish_status();
                }
            }
#else
            if (s_cfg.vpn_enabled) {
                set_vpn_phase(SIGNET_VPN_ERROR);
                publish_status();
            }
#endif
        }

        bool connection_failed = false;
        if (bits & WIFI_BIT_DISCONNECTED) {
            if (connected || connecting) {
                connection_failed = true;
            }
        }
        if (!connection_failed && !connected && connecting &&
            (int32_t)(now - attempt_deadline) >= 0) {
            connecting = false;
            (void)esp_wifi_disconnect();
            connection_failed = true;
        }
        if (connection_failed) {
            if (connected) {
#if CONFIG_SIGNET_VPN_ENABLED
                if (s_cfg.vpn_enabled) signet_vpn_stop();
#endif
            }
            connected = false;
            connecting = false;
            if (!recovery_triggered) {
                if (!signet_net_setup_active() &&
                    signet_recovery_on_failure(&recovery, now)) {
                    recovery_triggered = true;
                    retry_pending = false;
                    ESP_LOGW(TAG, "60 s of Wi-Fi failures; requesting setup mode");
                    signet_boot_request_setup();
                } else {
                    unsigned prev_idx = net_idx;
                    schedule_next_network(&net_idx, &round_attempt, s_cfg.wifi_count,
                                          now, &retry_at);
                    retry_pending = true;
                    ESP_LOGW(TAG, "Wi-Fi %s failed; trying %s (%s) in %u ms",
                             s_cfg.wifi_networks[prev_idx].ssid,
                             s_cfg.wifi_networks[net_idx].ssid,
                             signet_wifi_security_name(s_cfg.wifi_networks[net_idx].security),
                             (unsigned)(retry_at - now));
                }
            }
            set_wifi_phase(SIGNET_WIFI_ERROR);
            set_vpn_phase(SIGNET_VPN_DISABLED);
            publish_status();
        }

        /* Recovery covers Wi-Fi or VPN staying failed for 60 s. Wi-Fi
         * connected with VPN disabled or online clears the failure clock. */
        if (!recovery_triggered) {
            bool vpn_failed = false;
            if (connected && s_cfg.vpn_enabled) {
                portENTER_CRITICAL(&s_lock);
                vpn_failed = (s_status.vpn == SIGNET_VPN_ERROR);
                bool vpn_ok = (s_status.vpn == SIGNET_VPN_CONNECTED);
                portEXIT_CRITICAL(&s_lock);
                if (vpn_ok) signet_recovery_on_progress(&recovery);
            }
            bool service_failing = (!connected) || vpn_failed;
            if (service_failing && !signet_net_setup_active() &&
                signet_recovery_on_failure(&recovery, now)) {
                recovery_triggered = true;
                retry_pending = false;
                ESP_LOGW(TAG, "continuous Wi-Fi/VPN failure timeout; requesting setup mode");
                signet_boot_request_setup();
            }
        }

        if (!connected && !recovery_triggered && retry_pending &&
            (int32_t)(now - retry_at) >= 0) {
            retry_pending = false;
            const signet_wifi_network_t *net = &s_cfg.wifi_networks[net_idx];
            ESP_LOGI(TAG, "trying Wi-Fi network %s (%s)", net->ssid,
                     signet_wifi_security_name(net->security));
            esp_err_t cerr = apply_network_config(net, &eap_enabled);
            if (cerr == ESP_OK) {
                set_wifi_phase(SIGNET_WIFI_CONNECTING);
                publish_status();
                connecting = true;
                attempt_deadline = now + 10000u;
                xEventGroupClearBits(s_events, WIFI_BIT_GOT_IP | WIFI_BIT_DISCONNECTED);
                cerr = esp_wifi_connect();
            }
            if (cerr != ESP_OK) {
                ESP_LOGW(TAG, "connect %s: %s", net->ssid, esp_err_to_name(cerr));
                connecting = false;
                if (!recovery_triggered) {
                    unsigned prev_idx = net_idx;
                    schedule_next_network(&net_idx, &round_attempt, s_cfg.wifi_count,
                                          now, &retry_at);
                    retry_pending = true;
                    ESP_LOGW(TAG, "Wi-Fi %s failed; trying %s (%s) in %u ms",
                             s_cfg.wifi_networks[prev_idx].ssid,
                             s_cfg.wifi_networks[net_idx].ssid,
                             signet_wifi_security_name(s_cfg.wifi_networks[net_idx].security),
                             (unsigned)(retry_at - now));
                    set_wifi_phase(SIGNET_WIFI_ERROR);
                    set_vpn_phase(SIGNET_VPN_DISABLED);
                    publish_status();
                }
            }
        }

        /* Normal-mode config UI: HTTPS on 443 only while the VPN is connected
         * and a certificate matching the advertised domain is available. */
        if (!signet_net_setup_active() && s_cfg.vpn_enabled && s_cfg.web_https) {
            bool vpn_connected;
            portENTER_CRITICAL(&s_lock);
            vpn_connected = (s_status.vpn == SIGNET_VPN_CONNECTED);
            portEXIT_CRITICAL(&s_lock);
            char domain[SIGNET_VPN_FQDN_MAX] = "";
            if (!signet_vpn_get_cert_domain(domain, sizeof domain) || !domain[0]) {
                (void)signet_vpn_get_fqdn(domain, sizeof domain);
            }
            bool ready = vpn_connected && domain[0] && signet_cert_is_ready(domain);
            if (!ready) {
                if (signet_https_portal_active()) signet_https_portal_stop();
                https_fail_reported = false;
            } else {
                uint32_t gen = signet_cert_generation();
                if (signet_https_portal_active() && gen != https_gen) {
                    signet_https_portal_stop();
                }
                if (!signet_https_portal_active()) {
                    esp_err_t herr = signet_https_portal_start();
                    if (herr == ESP_OK) {
                        https_gen = gen;
                        https_fail_reported = false;
                        ESP_LOGI(TAG, "HTTPS config UI ready at https://%s/", domain);
                    } else if (!https_fail_reported) {
                        https_fail_reported = true;
                        ESP_LOGW(TAG, "HTTPS config UI start failed: %s", esp_err_to_name(herr));
                    }
                }
            }
        } else if (signet_https_portal_active()) {
            signet_https_portal_stop();
        }

        if (recovery_triggered) {
            /* Wait for the main loop to stop the station and reboot. */
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }

done:
    cleanup_enterprise(&eap_enabled);
    sta_cleanup(owns_wifi && wifi_started, owns_sta_netif);
    portENTER_CRITICAL(&s_lock);
    s_status.wifi = SIGNET_WIFI_IDLE;
    s_status.vpn = SIGNET_VPN_DISABLED;
    portEXIT_CRITICAL(&s_lock);
    goto finish;

fail:
    set_wifi_phase(SIGNET_WIFI_ERROR);
    publish_status();
    cleanup_enterprise(&eap_enabled);
    sta_cleanup(owns_wifi && wifi_started, owns_sta_netif);

finish:
    portENTER_CRITICAL(&s_lock);
    s_active = false;
    s_task = NULL;
    portEXIT_CRITICAL(&s_lock);
    vTaskDelete(NULL);
}

esp_err_t signet_net_start_station(const signet_config_t *cfg, uint32_t start_ms)
{
    if (!cfg) return ESP_ERR_INVALID_ARG;
    if (s_task) return ESP_ERR_INVALID_STATE;

    s_cfg = *cfg;
    s_start_ms = start_ms;
    s_events = xEventGroupCreate();
    if (!s_events) return ESP_ERR_NO_MEM;
    portENTER_CRITICAL(&s_lock);
    s_status.wifi = SIGNET_WIFI_IDLE;
    s_status.vpn = s_cfg.vpn_enabled ? SIGNET_VPN_CONNECTING : SIGNET_VPN_DISABLED;
    s_active = true;
    portEXIT_CRITICAL(&s_lock);

    TaskHandle_t handle = NULL;
    vTaskSuspendAll();
    BaseType_t created = xTaskCreate(station_task, "signet_wifi", 6144, &s_start_ms, 5, &handle);
    if (created == pdPASS) s_task = handle;
    xTaskResumeAll();
    if (created != pdPASS) {
        s_active = false;
        vEventGroupDelete(s_events);
        s_events = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void signet_net_publish_status(void)
{
    publish_status();
}

void signet_net_get_station_status(signet_net_status_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&s_lock);
    *out = s_status;
    portEXIT_CRITICAL(&s_lock);
}

bool signet_net_station_active(void)
{
    portENTER_CRITICAL(&s_lock);
    bool active = s_active;
    portEXIT_CRITICAL(&s_lock);
    return active;
}

bool signet_net_wifi_connected(void)
{
    portENTER_CRITICAL(&s_lock);
    bool connected = s_active && s_status.wifi == SIGNET_WIFI_CONNECTED;
    portEXIT_CRITICAL(&s_lock);
    return connected;
}

bool signet_net_ota_health_confirmed(uint32_t elapsed_ms)
{
    return signet_ota_health_should_confirm(elapsed_ms, signet_net_wifi_connected());
}

void signet_net_stop_station(void)
{
    EventGroupHandle_t ev = s_events;
    if (ev) xEventGroupSetBits(ev, WIFI_BIT_STOP);
    for (;;) {
        portENTER_CRITICAL(&s_lock);
        bool alive = s_task != NULL;
        portEXIT_CRITICAL(&s_lock);
        if (!alive) break;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (s_events) {
        vEventGroupDelete(s_events);
        s_events = NULL;
    }
    portENTER_CRITICAL(&s_lock);
    s_active = false;
    portEXIT_CRITICAL(&s_lock);
}
