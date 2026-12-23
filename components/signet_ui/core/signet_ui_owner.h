#pragma once

#include "signet_ui_core.h"

typedef enum {
    SIGNET_UI_SOURCE_NONE = 0,
    SIGNET_UI_SOURCE_DEMO,
    SIGNET_UI_SOURCE_NETWORK,
    SIGNET_UI_SOURCE_APP
} signet_ui_source_t;

typedef struct {
    signet_ui_core_t core;
    bool app_active;
    bool network_active;
    bool demo_active;
    uint32_t app_id;
    uint32_t network_id;
    uint32_t demo_id;
    signet_ui_state_desc_t app_desc;
    signet_ui_state_desc_t network_desc;
    signet_ui_state_desc_t demo_desc;
} signet_ui_owner_t;

void signet_ui_owner_init(signet_ui_owner_t *owner, uint32_t seed);
bool signet_ui_owner_set_demo(signet_ui_owner_t *owner, const signet_ui_state_desc_t *desc, uint32_t now_ms);
bool signet_ui_owner_clear_demo(signet_ui_owner_t *owner, uint32_t now_ms);
bool signet_ui_owner_set_network(signet_ui_owner_t *owner, const signet_ui_state_desc_t *desc, uint32_t now_ms);
bool signet_ui_owner_release_network(signet_ui_owner_t *owner, uint32_t now_ms);
bool signet_ui_owner_set_app(signet_ui_owner_t *owner, const signet_ui_state_desc_t *desc, uint32_t now_ms);
bool signet_ui_owner_release_app(signet_ui_owner_t *owner, uint32_t now_ms);
void signet_ui_owner_step(signet_ui_owner_t *owner, uint32_t now_ms);
const signet_ui_core_t *signet_ui_owner_core(const signet_ui_owner_t *owner);
signet_ui_source_t signet_ui_owner_source(const signet_ui_owner_t *owner);
const signet_ui_state_desc_t *signet_ui_owner_active_desc(const signet_ui_owner_t *owner);
