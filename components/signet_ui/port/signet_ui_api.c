#include <string.h>
#include "signet_ui.h"
#include "signet_ui_system.h"
#include "signet_ui_internal.h"

typedef enum {
    REQ_NONE = 0,
    REQ_APP_STATE,
    REQ_APP_CUSTOM,
    REQ_APP_RELEASE,
    REQ_SYS_STATE,
    REQ_SYS_CUSTOM,
    REQ_SYS_CLEAR,
    REQ_DEMO_STATE,
    REQ_DEMO_CLEAR
} request_kind_t;

typedef struct {
    request_kind_t kind;
    signet_state_id_t id;
    signet_ui_state_desc_t desc;
} request_t;

static signet_ui_owner_t s_owner;
static request_t s_request;
static bool s_initialized;

static void queue_request(request_kind_t kind, signet_state_id_t id,
                          const signet_ui_state_desc_t *desc)
{
    signet_ui_port_lock();
    s_request.kind = kind;
    s_request.id = id;
    if (desc != NULL)
        s_request.desc = *desc;
    signet_ui_port_unlock();
}

signet_ui_owner_t *signet_ui_api_owner(void)
{
    return &s_owner;
}

esp_err_t signet_ui_init(void)
{
    if (!s_initialized) {
        signet_ui_owner_init(&s_owner, 0x4d495241u);
        memset(&s_request, 0, sizeof(s_request));
        s_initialized = true;
    }
    return ESP_OK;
}

esp_err_t signet_ui_start(void)
{
    if (!s_initialized)
        return ESP_ERR_INVALID_STATE;
    return signet_ui_esp_start_task();
}

void signet_ui_set_state(signet_state_id_t id)
{
    if (id < SIGNET_STATE_BOOT || id > SIGNET_STATE_LAST_BUILTIN)
        return;
    queue_request(REQ_APP_STATE, id, NULL);
}

static bool custom_desc_valid(const signet_ui_state_desc_t *desc)
{
    return desc != NULL && desc->name[0] != '\0' &&
           memchr(desc->name, '\0', sizeof(desc->name)) != NULL &&
           desc->particle_count > 0 &&
           desc->particle_count <= SIGNET_UI_MAX_PARTICLES;
}

esp_err_t signet_ui_set_custom_state(const signet_ui_state_desc_t *desc)
{
    if (!custom_desc_valid(desc))
        return ESP_ERR_INVALID_ARG;
    queue_request(REQ_APP_CUSTOM, (signet_state_id_t)desc->id, desc);
    return ESP_OK;
}

void signet_ui_set_system_custom_state(const signet_ui_state_desc_t *desc)
{
    if (!custom_desc_valid(desc))
        return;
    queue_request(REQ_SYS_CUSTOM, (signet_state_id_t)desc->id, desc);
}

void signet_ui_release_to_system(void)
{
    queue_request(REQ_APP_RELEASE, (signet_state_id_t)0, NULL);
}

void signet_ui_set_display_enabled(bool enabled)
{
    signet_ui_esp_set_display_enabled(enabled);
}

void signet_ui_set_system_state(signet_state_id_t id)
{
    if (id < SIGNET_STATE_BOOT || id > SIGNET_STATE_LAST_BUILTIN)
        return;
    queue_request(REQ_SYS_STATE, id, NULL);
}

void signet_ui_clear_system_state(void)
{
    queue_request(REQ_SYS_CLEAR, (signet_state_id_t)0, NULL);
}

void signet_ui_set_demo_state(signet_state_id_t id)
{
    if (id < SIGNET_STATE_BOOT || id > SIGNET_STATE_LAST_BUILTIN)
        return;
    queue_request(REQ_DEMO_STATE, id, NULL);
}

void signet_ui_clear_demo_state(void)
{
    queue_request(REQ_DEMO_CLEAR, (signet_state_id_t)0, NULL);
}

signet_state_id_t signet_ui_get_state(void)
{
    signet_state_id_t id;
    signet_ui_port_lock();
    id = (signet_state_id_t)s_owner.core.state_id;
    signet_ui_port_unlock();
    return id;
}

/* Called by the display task once per frame. Keeps the most recent request
 * (latest wins); repeated calls never allocate or block the caller. */
void signet_ui_apply_requests(uint32_t now_ms)
{
    request_t request;
    signet_ui_port_lock();
    request = s_request;
    s_request.kind = REQ_NONE;
    signet_ui_port_unlock();

    if (request.kind == REQ_NONE || !s_initialized)
        return;

    const signet_ui_state_desc_t *desc = NULL;
    signet_ui_port_lock();
    switch (request.kind) {
    case REQ_APP_STATE:
        desc = signet_ui_builtin_state(request.id);
        if (desc != NULL) signet_ui_owner_set_app(&s_owner, desc, now_ms);
        break;
    case REQ_APP_CUSTOM:
        desc = &request.desc;
        signet_ui_owner_set_app(&s_owner, desc, now_ms);
        break;
    case REQ_APP_RELEASE:
        signet_ui_owner_release_app(&s_owner, now_ms);
        break;
    case REQ_SYS_STATE:
        desc = signet_ui_builtin_state(request.id);
        if (desc != NULL) signet_ui_owner_set_network(&s_owner, desc, now_ms);
        break;
    case REQ_SYS_CUSTOM:
        desc = &request.desc;
        signet_ui_owner_set_network(&s_owner, desc, now_ms);
        break;
    case REQ_SYS_CLEAR:
        signet_ui_owner_release_network(&s_owner, now_ms);
        break;
    case REQ_DEMO_STATE:
        desc = signet_ui_builtin_state(request.id);
        if (desc != NULL) signet_ui_owner_set_demo(&s_owner, desc, now_ms);
        break;
    case REQ_DEMO_CLEAR:
        signet_ui_owner_clear_demo(&s_owner, now_ms);
        break;
    default:
        break;
    }
    signet_ui_port_unlock();
}
