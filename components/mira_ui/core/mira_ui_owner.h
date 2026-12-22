#pragma once

#include "mira_ui_core.h"

typedef enum {
    MIRA_UI_SOURCE_NONE = 0,
    MIRA_UI_SOURCE_DEMO,
    MIRA_UI_SOURCE_NETWORK,
    MIRA_UI_SOURCE_APP
} mira_ui_source_t;

typedef struct {
    mira_ui_core_t core;
    bool app_active;
    bool network_active;
    bool demo_active;
    uint32_t app_id;
    uint32_t network_id;
    uint32_t demo_id;
    mira_ui_state_desc_t app_desc;
    mira_ui_state_desc_t network_desc;
    mira_ui_state_desc_t demo_desc;
} mira_ui_owner_t;

void mira_ui_owner_init(mira_ui_owner_t *owner, uint32_t seed);
bool mira_ui_owner_set_demo(mira_ui_owner_t *owner, const mira_ui_state_desc_t *desc, uint32_t now_ms);
bool mira_ui_owner_clear_demo(mira_ui_owner_t *owner, uint32_t now_ms);
bool mira_ui_owner_set_network(mira_ui_owner_t *owner, const mira_ui_state_desc_t *desc, uint32_t now_ms);
bool mira_ui_owner_release_network(mira_ui_owner_t *owner, uint32_t now_ms);
bool mira_ui_owner_set_app(mira_ui_owner_t *owner, const mira_ui_state_desc_t *desc, uint32_t now_ms);
bool mira_ui_owner_release_app(mira_ui_owner_t *owner, uint32_t now_ms);
void mira_ui_owner_step(mira_ui_owner_t *owner, uint32_t now_ms);
const mira_ui_core_t *mira_ui_owner_core(const mira_ui_owner_t *owner);
mira_ui_source_t mira_ui_owner_source(const mira_ui_owner_t *owner);
const mira_ui_state_desc_t *mira_ui_owner_active_desc(const mira_ui_owner_t *owner);
