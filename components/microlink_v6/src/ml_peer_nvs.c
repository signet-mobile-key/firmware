/**
 * @file ml_peer_nvs.c
 * @brief Peer NVS Persistence - Cache peers across reboots
 *
 * Stores peer data (public key, disco key, VPN IP, endpoints) in NVS flash.
 * On boot, wg_mgr loads cached peers immediately so DISCO probing can start
 * before the control plane registration completes.
 *
 * Storage: single NVS blob containing a packed array of peer entries.
 * Supports up to ML_NVS_MAX_PEERS (64) with LRU eviction when full.
 * The entire table is written as one blob (~5.8KB max) for efficiency, so
 * writes are kept rare (flash wear): a save whose stored fields did not
 * change only bumps the LRU counter in RAM, and wg_mgr brackets each batch
 * of peer updates with ml_peer_nvs_batch_begin()/end() so a full netmap or
 * a stale-peer sweep costs one write, not one per peer.
 *
 * Reference: microlink v1 microlink_peer_registry.c
 */

#include "microlink_internal.h"
#include "wireguard-filter.h"   /* wg_endpoint_ip4_is_valid_underlay() */
#include "esp_log.h"
#include "nvs_flash.h"
#include "nvs.h"
#include <string.h>

static const char *TAG = "ml_peer_nvs";

#define PEER_NVS_NAMESPACE  "ml_peers"
#define PEER_NVS_BLOB_KEY   "tbl"
#ifdef CONFIG_ML_NVS_MAX_PEERS
#define ML_NVS_MAX_PEERS    CONFIG_ML_NVS_MAX_PEERS
#else
#define ML_NVS_MAX_PEERS    64  /* Fallback default */
#endif

/* v2 compact peer storage: carries both address families and IPv6 endpoints. */
typedef struct __attribute__((packed)) {
    uint32_t vpn_ip;                /* IPv4 in host byte order, 0 if none */
    uint8_t vpn_ip6[16];            /* tailnet IPv6, if has_ip6 */
    uint8_t has_ip6;
    uint8_t public_key[32];
    uint8_t disco_key[32];
    uint16_t derp_region;
    struct {
        uint8_t is_ipv6;
        uint8_t ip6[16];
        uint32_t ip;
        uint16_t port;
    } __attribute__((packed)) endpoints[2];
    uint8_t endpoint_count;
    char hostname_short[7];         /* truncated */
    uint16_t lru_counter;           /* higher = more recently used */
} peer_nvs_entry_t;

/* Legacy pre-IPv6 entry (92 bytes) kept for migration. */
typedef struct __attribute__((packed)) {
    uint32_t vpn_ip;
    uint8_t public_key[32];
    uint8_t disco_key[32];
    uint16_t derp_region;
    struct {
        uint32_t ip;
        uint16_t port;
    } __attribute__((packed)) endpoints[2];
    uint8_t endpoint_count;
    char hostname_short[7];
    uint16_t lru_counter;
} legacy_peer_nvs_entry_t;
_Static_assert(sizeof(legacy_peer_nvs_entry_t) == 92, "legacy NVS entry layout changed");

#define PEER_NVS_MAGIC   0x32504C4DU   /* "MLP2" */
#define PEER_NVS_VERSION 2U

/* In-memory table (loaded from NVS blob). Flexible entries array keeps the
 * heap footprint proportional to the cached peer count instead of reserving
 * ML_NVS_MAX_PEERS entries even when only a few peers exist. */
#define PEER_NVS_INITIAL_CAPACITY 4
typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t count;                 /* Number of valid entries */
    uint16_t lru_clock;             /* Monotonic LRU counter */
    uint16_t reserved;
    peer_nvs_entry_t entries[];     /* capacity tracked in s_capacity */
} peer_nvs_table_t;

static nvs_handle_t s_nvs = 0;
static bool s_initialized = false;
static peer_nvs_table_t *s_table = NULL;  /* PSRAM-allocated working copy */
static size_t s_capacity = 0;             /* Number of entries in s_table */
static int s_batch_depth = 0;             /* >0: flushes are deferred */
static bool s_dirty = false;              /* stored fields changed since the last flush */

static size_t table_alloc_size(size_t capacity) {
    return sizeof(peer_nvs_table_t) + capacity * sizeof(peer_nvs_entry_t);
}

static bool grow_table(size_t new_capacity) {
    if (new_capacity < s_capacity) return true;
    if (new_capacity > ML_NVS_MAX_PEERS) new_capacity = ML_NVS_MAX_PEERS;
    if (new_capacity <= s_capacity) return false;
    peer_nvs_table_t *grown = realloc(s_table, table_alloc_size(new_capacity));
    if (!grown) return false;
    s_table = grown;
    memset(s_table->entries + s_capacity, 0,
           (new_capacity - s_capacity) * sizeof(peer_nvs_entry_t));
    s_capacity = new_capacity;
    return true;
}

static bool ensure_capacity(size_t capacity) {
    if (capacity < PEER_NVS_INITIAL_CAPACITY) capacity = PEER_NVS_INITIAL_CAPACITY;
    if (capacity > ML_NVS_MAX_PEERS) capacity = ML_NVS_MAX_PEERS;
    if (s_table && s_capacity >= capacity) return true;
    peer_nvs_table_t *grown = realloc(s_table, table_alloc_size(capacity));
    if (!grown) return false;
    if (!s_table) {
        memset(grown, 0, table_alloc_size(capacity));
    } else {
        memset(grown->entries + s_capacity, 0,
               (capacity - s_capacity) * sizeof(peer_nvs_entry_t));
    }
    s_table = grown;
    s_capacity = capacity;
    return true;
}

static bool s_migrated;
static bool s_had_valid_blob;

static void load_table(void) {
    s_migrated = false;
    s_had_valid_blob = false;
    if (!ensure_capacity(PEER_NVS_INITIAL_CAPACITY)) return;
    memset(s_table, 0, table_alloc_size(s_capacity));

    size_t blob_len = 0;
    if (nvs_get_blob(s_nvs, PEER_NVS_BLOB_KEY, NULL, &blob_len) != ESP_OK ||
        blob_len < 4 || blob_len > 64 * 1024) {
        return;
    }
    uint8_t *raw = malloc(blob_len);
    if (!raw) return;
    size_t len = blob_len;
    if (nvs_get_blob(s_nvs, PEER_NVS_BLOB_KEY, raw, &len) != ESP_OK || len < 4) {
        free(raw);
        return;
    }

    bool is_v2 = len >= sizeof(peer_nvs_table_t);
    if (is_v2) {
        /* Header: magic(4), version(2), count(2), lru(2), reserved(2). */
        uint32_t magic;
        uint16_t version;
        memcpy(&magic, raw, sizeof(magic));
        memcpy(&version, raw + 4, sizeof(version));
        is_v2 = (magic == PEER_NVS_MAGIC && version == PEER_NVS_VERSION);
    }

    if (is_v2) {
        size_t max_entries = (len - sizeof(peer_nvs_table_t)) / sizeof(peer_nvs_entry_t);
        if (max_entries > ML_NVS_MAX_PEERS) max_entries = ML_NVS_MAX_PEERS;
        if (!ensure_capacity(max_entries)) { free(raw); return; }
        uint16_t count;
        uint16_t lru;
        memcpy(&count, raw + 6, sizeof(count));
        memcpy(&lru, raw + 8, sizeof(lru));
        if (count > max_entries || count > ML_NVS_MAX_PEERS) {
            ESP_LOGW(TAG, "Peer cache count %u invalid (blob holds %u), resetting",
                     (unsigned)count, (unsigned)max_entries);
            free(raw);
            return;
        }
        s_table->magic = PEER_NVS_MAGIC;
        s_table->version = PEER_NVS_VERSION;
        s_table->count = count;
        s_table->lru_clock = lru;
        memcpy(s_table->entries, raw + sizeof(peer_nvs_table_t),
               (size_t)count * sizeof(peer_nvs_entry_t));
        for (int i = 0; i < count; i++) {
            if (s_table->entries[i].endpoint_count > 2) {
                s_table->entries[i].endpoint_count = 2;
            }
            s_table->entries[i].has_ip6 = s_table->entries[i].has_ip6 ? 1 : 0;
        }
        s_had_valid_blob = true;
        free(raw);
        return;
    }

    /* Legacy v1/v2 blob: 4-byte header (uint16 count, uint16 lru_clock)
     * followed by 92-byte IPv4-only entries. Convert into the v2 table. */
    if ((len - 4) % sizeof(legacy_peer_nvs_entry_t) != 0) {
        ESP_LOGW(TAG, "Ignoring malformed legacy peer cache (%u bytes)", (unsigned)len);
        free(raw);
        return;
    }
    size_t max_entries = (len - 4) / sizeof(legacy_peer_nvs_entry_t);
    if (max_entries > ML_NVS_MAX_PEERS) max_entries = ML_NVS_MAX_PEERS;
    if (!ensure_capacity(max_entries)) { free(raw); return; }
    /* ensure_capacity may have just zeroed/reallocated: clear again. */
    memset(s_table, 0, table_alloc_size(s_capacity));
    uint16_t count;
    uint16_t lru;
    memcpy(&count, raw, sizeof(count));
    memcpy(&lru, raw + 2, sizeof(lru));
    if (count > max_entries || count > ML_NVS_MAX_PEERS) {
        ESP_LOGW(TAG, "Legacy peer cache count %u invalid, resetting", (unsigned)count);
        free(raw);
        return;
    }
    s_table->magic = PEER_NVS_MAGIC;
    s_table->version = PEER_NVS_VERSION;
    s_table->count = count;
    s_table->lru_clock = lru;
    for (uint16_t i = 0; i < count; i++) {
        const legacy_peer_nvs_entry_t *old_e = (const legacy_peer_nvs_entry_t *)
            (raw + 4 + (size_t)i * sizeof(legacy_peer_nvs_entry_t));
        peer_nvs_entry_t *e = &s_table->entries[i];
        e->vpn_ip = old_e->vpn_ip;
        memcpy(e->public_key, old_e->public_key, 32);
        memcpy(e->disco_key, old_e->disco_key, 32);
        e->derp_region = old_e->derp_region;
        e->lru_counter = old_e->lru_counter;
        memcpy(e->hostname_short, old_e->hostname_short, sizeof(e->hostname_short));
        uint8_t n = old_e->endpoint_count > 2 ? 2 : old_e->endpoint_count;
        e->endpoint_count = n;
        for (uint8_t j = 0; j < n; j++) {
            e->endpoints[j].ip = old_e->endpoints[j].ip;
            e->endpoints[j].port = old_e->endpoints[j].port;
            e->endpoints[j].is_ipv6 = 0;
        }
    }
    s_migrated = true;
    s_had_valid_blob = true;
    ESP_LOGI(TAG, "Migrated legacy peer cache (%u entries)", (unsigned)count);
    free(raw);
}

static esp_err_t write_table(void) {
    s_table->magic = PEER_NVS_MAGIC;
    s_table->version = PEER_NVS_VERSION;
    s_table->reserved = 0;
    size_t blob_size = sizeof(peer_nvs_table_t) +
                       (size_t)s_table->count * sizeof(peer_nvs_entry_t);
    esp_err_t err = nvs_set_blob(s_nvs, PEER_NVS_BLOB_KEY, s_table, blob_size);
    if (err == ESP_OK) {
        err = nvs_commit(s_nvs);
    }
    if (err == ESP_OK) {
        s_dirty = false;
    } else {
        ESP_LOGW(TAG, "Peer cache write failed: %s", esp_err_to_name(err));
    }
    return err;
}

/* The table changed: write it now, or at the end of the current batch. */
static esp_err_t flush_table(void) {
    if (!s_table) return ESP_ERR_INVALID_STATE;
    s_dirty = true;
    if (s_batch_depth > 0) return ESP_OK;
    return write_table();
}

void ml_peer_nvs_batch_begin(void) {
    s_batch_depth++;
}

void ml_peer_nvs_batch_end(void) {
    if (s_batch_depth > 0) s_batch_depth--;
    if (s_batch_depth == 0 && s_dirty && s_initialized && s_table) {
        write_table();
    }
}

/* The 16-bit LRU clock would wrap after 65535 saves, after which fresh
 * entries would look oldest and be evicted first. Renumber the entries
 * 1..count in their current LRU order and restart the clock above them. */
static void lru_renormalise(void) {
    uint16_t n = s_table->count;
    uint16_t *rank = calloc(n ? n : 1, sizeof(uint16_t));
    for (int i = 0; i < n; i++) {
        uint16_t r = 1;
        for (int j = 0; j < n; j++) {
            uint16_t cj = s_table->entries[j].lru_counter;
            uint16_t ci = s_table->entries[i].lru_counter;
            if (cj < ci || (cj == ci && j < i)) r++;
        }
        if (rank) {
            rank[i] = r;
        } else {
            s_table->entries[i].lru_counter = 1;   /* no memory: order lost, not correctness */
        }
    }
    if (rank) {
        for (int i = 0; i < n; i++) s_table->entries[i].lru_counter = rank[i];
        free(rank);
    }
    s_table->lru_clock = n;
    ESP_LOGI(TAG, "LRU clock renormalised (%u entries)", (unsigned)n);
}

esp_err_t ml_peer_nvs_init(void) {
    if (s_initialized) return ESP_OK;

    esp_err_t err = nvs_open(PEER_NVS_NAMESPACE, NVS_READWRITE, &s_nvs);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "NVS open failed: %d (peer cache disabled)", err);
        return err;
    }

    s_initialized = true;
    load_table();
    if (s_table && s_migrated && s_had_valid_blob) {
        write_table();
    }

    ESP_LOGI(TAG, "Peer NVS initialized: %d cached peers (max %d)",
             s_table ? s_table->count : 0, ML_NVS_MAX_PEERS);

    return ESP_OK;
}

void ml_peer_nvs_deinit(void) {
    if (!s_initialized) return;
    nvs_close(s_nvs);
    s_initialized = false;
    if (s_table) {
        free(s_table);
        s_table = NULL;
        s_capacity = 0;
    }
}

esp_err_t ml_peer_nvs_save(const ml_peer_t *peer) {
    if (!s_initialized || !peer || !s_table) return ESP_ERR_INVALID_STATE;

    /* Advance LRU clock */
    if (s_table->lru_clock >= UINT16_MAX - 1) {
        lru_renormalise();
    }
    s_table->lru_clock++;

    /* Build entry */
    peer_nvs_entry_t entry;
    memset(&entry, 0, sizeof(entry));

    entry.vpn_ip = peer->vpn_ip;
    if (peer->has_ip6) {
        memcpy(entry.vpn_ip6, peer->vpn_ip6, 16);
        entry.has_ip6 = 1;
    }
    memcpy(entry.public_key, peer->public_key, 32);
    memcpy(entry.disco_key, peer->disco_key, 32);
    entry.derp_region = peer->derp_region;
    entry.lru_counter = s_table->lru_clock;

    /* Store up to 2 endpoints, preserving IPv6 ones too. */
    int stored = 0;
    for (int i = 0; i < peer->endpoint_count && stored < 2; i++) {
        if (peer->endpoints[i].is_ipv6) {
            if (!ml_addr_usable_v6(peer->endpoints[i].ip6)) continue;
            entry.endpoints[stored].is_ipv6 = 1;
            memcpy(entry.endpoints[stored].ip6, peer->endpoints[i].ip6, 16);
            entry.endpoints[stored].port = peer->endpoints[i].port;
            stored++;
        } else if (peer->endpoints[i].ip != 0) {
            entry.endpoints[stored].ip = peer->endpoints[i].ip;
            entry.endpoints[stored].port = peer->endpoints[i].port;
            stored++;
        }
    }
    entry.endpoint_count = stored;

    /* Truncated hostname for display */
    strncpy(entry.hostname_short, peer->hostname, sizeof(entry.hostname_short) - 1);

    /* Find existing entry by VPN address (update) or public key (re-keyed).
     * Do not match zero IPv4 addresses: IPv6-only peers have vpn_ip == 0. */
    int slot = -1;
    for (int i = 0; i < s_table->count; i++) {
        const peer_nvs_entry_t *cur = &s_table->entries[i];
        bool same_v4 = peer->vpn_ip != 0 && cur->vpn_ip == peer->vpn_ip;
        bool same_v6 = peer->has_ip6 && cur->has_ip6 &&
                       memcmp(cur->vpn_ip6, peer->vpn_ip6, 16) == 0;
        if (same_v4 || same_v6 ||
            memcmp(cur->public_key, peer->public_key, 32) == 0) {
            slot = i;
            break;
        }
    }

    if (slot >= 0) {
        /* Nothing that is stored changed (endpoint changes beyond the first
         * two IPv4 ones, the hostname past 7 characters, online state...):
         * remember the use in RAM, don't rewrite the blob. */
        peer_nvs_entry_t cur = s_table->entries[slot];
        cur.lru_counter = entry.lru_counter;
        if (memcmp(&cur, &entry, sizeof(entry)) == 0) {
            s_table->entries[slot].lru_counter = entry.lru_counter;
            return ESP_OK;
        }
        /* Update existing entry */
        s_table->entries[slot] = entry;
    } else if (s_table->count < ML_NVS_MAX_PEERS &&
               (s_table->count < s_capacity ||
                grow_table(s_capacity < PEER_NVS_INITIAL_CAPACITY
                           ? PEER_NVS_INITIAL_CAPACITY : s_capacity * 2))) {
        /* Append new entry */
        slot = s_table->count;
        s_table->entries[slot] = entry;
        s_table->count++;
    } else {
        /* LRU eviction: find entry with lowest lru_counter */
        int lru_idx = 0;
        uint16_t min_lru = s_table->entries[0].lru_counter;
        for (int i = 1; i < s_table->count; i++) {
            if (s_table->entries[i].lru_counter < min_lru) {
                min_lru = s_table->entries[i].lru_counter;
                lru_idx = i;
            }
        }
        ESP_LOGI(TAG, "LRU evict: %s (slot=%d lru=%d)",
                 s_table->entries[lru_idx].hostname_short, lru_idx, min_lru);
        s_table->entries[lru_idx] = entry;
        slot = lru_idx;
    }

    esp_err_t err = flush_table();
    if (err == ESP_OK) {
        ESP_LOGD(TAG, "Saved peer %s (slot=%d/%d)",
                 entry.hostname_short, slot, s_table->count);
    }

    return err;
}

int ml_peer_nvs_load_all(ml_peer_t *peers, int max_peers) {
    if (!s_initialized || !peers || !s_table) return 0;
    if (s_table->count == 0) return 0;

    int loaded = 0;
    for (int i = 0; i < s_table->count && loaded < max_peers; i++) {
        peer_nvs_entry_t *entry = &s_table->entries[i];
        bool has_v6 = entry->has_ip6 && ml_addr_usable_v6(entry->vpn_ip6);
        if (entry->vpn_ip == 0 && !has_v6) continue;

        ml_peer_t *p = &peers[loaded];
        memset(p, 0, sizeof(ml_peer_t));

        p->vpn_ip = entry->vpn_ip;
        if (has_v6) {
            memcpy(p->vpn_ip6, entry->vpn_ip6, 16);
            p->has_ip6 = true;
        }
        memcpy(p->public_key, entry->public_key, 32);
        memcpy(p->disco_key, entry->disco_key, 32);
        p->derp_region = entry->derp_region;
        p->active = true;
        p->wg_peer_index = -1;

        /* Restore hostname (truncated, ensure null-terminated) */
        memcpy(p->hostname, entry->hostname_short, sizeof(entry->hostname_short));
        p->hostname[sizeof(entry->hostname_short)] = '\0';

        /* Restore endpoints. Flash is not trusted: drop anything that is
         * not a usable underlay address (the same filter CallMeMaybe uses).
         * IPv6 endpoints are kept for discovery/CMM; underlay direct output
         * remains IPv4-only and uses DERP for IPv6-only peers. */
        p->endpoint_count = 0;
        for (int j = 0; j < entry->endpoint_count && j < 2; j++) {
            if (entry->endpoints[j].port == 0) continue;
            bool is6 = entry->endpoints[j].is_ipv6 != 0;
            if (is6) {
                if (!ml_addr_usable_v6(entry->endpoints[j].ip6)) continue;
                int k = p->endpoint_count++;
                memcpy(p->endpoints[k].ip6, entry->endpoints[j].ip6, 16);
                p->endpoints[k].port = entry->endpoints[j].port;
                p->endpoints[k].is_ipv6 = true;
            } else {
                if (!wg_endpoint_ip4_is_valid_underlay(entry->endpoints[j].ip)) continue;
                int k = p->endpoint_count++;
                p->endpoints[k].ip = entry->endpoints[j].ip;
                p->endpoints[k].port = entry->endpoints[j].port;
                p->endpoints[k].is_ipv6 = false;
            }
        }

        loaded++;

        char ip_str[46];
        if (p->vpn_ip != 0) {
            char v4[16];
            microlink_ip_to_str(p->vpn_ip, v4);
            strlcpy(ip_str, v4, sizeof(ip_str));
        } else {
            ip6_addr_t a6;
            memcpy(a6.addr, p->vpn_ip6, 16);
            ip6addr_ntoa_r(&a6, ip_str, sizeof(ip_str));
        }
        ESP_LOGI(TAG, "Loaded cached peer: %s (%s)", p->hostname, ip_str);
    }

    ESP_LOGI(TAG, "Loaded %d cached peers from NVS", loaded);
    return loaded;
}

/* Drop a peer from the cache (removed/revoked on the control plane), so it
 * is not re-installed from flash on the next boot. */
esp_err_t ml_peer_nvs_remove(const uint8_t *public_key) {
    if (!s_initialized || !s_table) return ESP_ERR_INVALID_STATE;
    for (int i = 0; i < s_table->count; i++) {
        if (memcmp(s_table->entries[i].public_key, public_key, 32) == 0) {
            s_table->entries[i] = s_table->entries[s_table->count - 1];
            memset(&s_table->entries[s_table->count - 1], 0, sizeof(peer_nvs_entry_t));
            s_table->count--;
            return flush_table();
        }
    }
    return ESP_ERR_NOT_FOUND;
}

esp_err_t ml_peer_nvs_clear(void) {
    if (!s_initialized) return ESP_ERR_INVALID_STATE;

    esp_err_t err = nvs_erase_all(s_nvs);
    if (err == ESP_OK) {
        nvs_commit(s_nvs);
        if (s_table) memset(s_table, 0, table_alloc_size(s_capacity));
        ESP_LOGI(TAG, "Peer NVS cleared");
    }
    return err;
}
