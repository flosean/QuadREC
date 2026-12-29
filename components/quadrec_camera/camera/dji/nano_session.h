#pragma once

#include "camera_types.h"
#if !defined(RR_CONTROLLER_HOST_TEST) && !defined(RR_NANO_HOST_TEST)
#include "esp_err.h"
#endif

/* One selected Nano. The product owns radio lifetime, persistent identity
 * and camera list. This session only drives an already-open connection. */
typedef struct {
    uint32_t start, ping, last_status;
    unsigned setup;
} nano_session_t;

void nano_session_reset(camera_phase_t phase, bool save_error);
bool nano_session_begin(nano_session_t *link, const uint8_t identifier[16], bool saving_profile);
camera_phase_t nano_session_check(nano_session_t *link);
bool nano_session_service(nano_session_t *link);
void nano_session_saved(void);
bool nano_take_pair_request(void);
#ifdef QUADREC_SELECTED_LINK
void nano_session_observe(void (*callback)(uint32_t));
esp_err_t nano_session_shutter(bool start, uint32_t requested_ms);
#endif

void dji_nano_request_pairing(void);
esp_err_t dji_nano_request_recording(bool start);
void dji_nano_get_state(camera_controller_state_t *state);
