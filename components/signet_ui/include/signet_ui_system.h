#pragma once

#include "signet_ui.h"

/* Internal system-facing API. The public app API in signet_ui.h has priority
 * over network state, which in turn has priority over demo state. */
void signet_ui_set_system_state(signet_state_id_t id);
void signet_ui_clear_system_state(void);
void signet_ui_set_demo_state(signet_state_id_t id);
void signet_ui_clear_demo_state(void);
