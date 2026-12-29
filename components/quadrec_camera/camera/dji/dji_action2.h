#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "../camera_types.h"

#ifndef RR_CONTROLLER_HOST_TEST
#include "esp_err.h"
#include "esp_gap_ble_api.h"
#endif

typedef enum {
    DJI_ACTION2_IDLE,
    DJI_ACTION2_SESSION_SETUP,
    DJI_ACTION2_WAITING_APPROVAL,
    DJI_ACTION2_READY,
    DJI_ACTION2_REJECTED,
} dji_action2_stage_t;

typedef struct {
    dji_action2_stage_t stage;
    action2_link_t link;
    bool recording;
    bool recording_valid;
    bool saving;
    bool battery_valid;
    camera_snapshot_t snapshot;
    bool command_pending;
    bool profile_save_error;
    int last_command_result;
    int8_t rssi;
} dji_action2_state_t;

typedef void (*dji_action2_disconnect_callback_t)(void);

void dji_action2_init(dji_action2_disconnect_callback_t disconnect_callback);
#ifndef QUADREC_SELECTED_LINK
/* Flight supplies ground and STOP policy. Registered before BLE starts. */
void dji_action2_set_idle_policy(bool (*allowed)(bool confirm));
#endif
void dji_action2_load_profile(void);
bool dji_action2_get_profile(uint8_t address[ESP_BD_ADDR_LEN], uint8_t *address_type);
bool dji_action2_alternate(unsigned index, uint8_t address[6], uint8_t *address_type);
bool dji_action2_approval_requested(void);
bool dji_action2_peer_protected(void);
void dji_action2_reset(void);
void dji_action2_detach(void);
esp_err_t dji_action2_begin_session(void);
esp_err_t dji_action2_begin_selected(void);
bool dji_action2_confirm_selected(void);
esp_err_t dji_action2_trigger_pairing(void);
esp_err_t dji_action2_set_recording(bool recording, bool auto_video);
bool dji_action2_is_ready(void);
void dji_action2_get_state(dji_action2_state_t *state);
#ifdef QUADREC_SELECTED_LINK
/* Register before connecting. Called on the Bluetooth callback, once per
 * post-approval 02/70 sample, including unknown/transitional raw states. */
void dji_action2_observe(void (*sample)(uint32_t received_ms));
bool dji_action2_idle(void);
#endif
