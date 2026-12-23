#pragma once

#include "mira_agent_types.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Start the USB OTG host and FIDO2 HID event task. Idempotent: returns true
 * once the transport has started. */
bool mira_usb_hid_init(void);

/* True only while a FIDO2 HID interface (usage page 0xF1D0) is claimed. */
bool mira_usb_hid_present(void);

/* Stable transport operation table and opaque context for the session. */
const mira_hid_transport_ops_t *mira_usb_hid_ops(void);
void *mira_usb_hid_ctx(void);

#ifdef __cplusplus
}
#endif
