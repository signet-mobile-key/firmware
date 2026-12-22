#pragma once

#include "mira_ui.h"

/* Internal system-facing API. The public app API in mira_ui.h has priority
 * over network state, which in turn has priority over demo state. */
void mira_ui_set_system_state(mira_state_id_t id);
void mira_ui_clear_system_state(void);
void mira_ui_set_demo_state(mira_state_id_t id);
void mira_ui_clear_demo_state(void);
