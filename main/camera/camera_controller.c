#ifdef RR_CONTROLLER_HOST_TEST
#include "camera_controller_test_platform.h"
#else
#include "camera_controller.h"
#include "gopro/gopro.h"
#include "management/management.h"
#include <stdbool.h>

#include "esp_log.h"
#include "esp_bt.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "ble.h"
#include "connect_logic.h"
#include "dji/dji_action2.h"
#include "dji/dji_rs_sdk.h"
#endif
#include <stdatomic.h>
#include "camera_picker.h"
#include "ble_saved_scan.h"
#include "dji_wake.h"
#include "recording_feedback.h"
#include "dji/dji_nano.h"
#include "camera_telemetry.h"
#include <string.h>

static recording_feedback_t s_record_feedback;
static camera_telemetry_t s_telemetry;
static uint32_t s_feedback_generation;
static uint32_t s_manual_sequence;
static bool s_manual_target;
static bool s_manual_pairing;
static _Atomic(const char *) s_action2_issue = "";
const char *camera_controller_pair_issue(void) { return s_action2_issue; }
static uint8_t s_stop_countdown;
static bool s_stop_review;
static atomic_flag s_request_lock = ATOMIC_FLAG_INIT;
static portMUX_TYPE s_feedback_mux = portMUX_INITIALIZER_UNLOCKED;
static atomic_bool s_initialized;
/* One atomic handoff: a queued pair either owns a new task or takes over
 * the current Action 2 reconnect worker, never a task that already exited. */
enum { DJI_IDLE, DJI_ALLOCATING, DJI_RECONNECTING, DJI_PAIR_QUEUED };
static atomic_int s_dji_worker;
static camera_protocol_t s_selected;

static const char *TAG = "CAMERA_CONTROLLER";

static volatile camera_phase_t s_phase = CAMERA_PHASE_INITIALIZING;
static volatile camera_protocol_t s_protocol = CAMERA_PROTOCOL_NONE;
static volatile uint16_t s_pairing_code;
static atomic_bool s_command_busy;
static volatile int s_last_command_result;
static bool s_rs_saved;
static atomic_bool s_rs_save_error;
static uint8_t s_rs_profile[7];
static atomic_bool s_wake_enabled;
static int64_t s_next_wake_us;
enum { WAKE_OFF, WAKE_NO_PEER, WAKE_WAIT, WAKE_AWAKE, WAKE_TIMEOUT, WAKE_NO_STATUS,
       WAKE_ASLEEP, WAKE_UNKNOWN, WAKE_RADIO_ERROR, WAKE_LINK_ERROR, WAKE_CANCELLED, WAKE_PAUSED,
       WAKE_UNCONFIRMED };
static atomic_int s_wake_result;
static atomic_bool s_wake_connected;
static void finish_wake(int result)
{
    if (atomic_exchange(&s_wake_enabled, false)) s_wake_result = result;
}

const char *camera_controller_wake_status(void)
{
    if (s_selected != CAMERA_PROTOCOL_DJI_RSDK) return "";
    switch (s_wake_result) {
    case WAKE_NO_PEER: return "No saved camera";
    case WAKE_WAIT: return dji_wake_broadcast_count() ? "Broadcast sent, awaiting status" : "Waiting for camera";
    case WAKE_AWAKE: return dji_wake_broadcast_count() ? "Awake confirmed after broadcast" : "Already awake";
    case WAKE_TIMEOUT: return "Timed out without a camera connection";
    case WAKE_NO_STATUS: return "Timed out without fresh camera status";
    case WAKE_ASLEEP: return "Timed out, camera still asleep";
    case WAKE_UNKNOWN: return "Power state unconfirmed";
    case WAKE_RADIO_ERROR: return "Broadcast failed or stop unconfirmed";
    case WAKE_LINK_ERROR: return "Target or handshake failed";
    case WAKE_CANCELLED: return "Cancelled by setup or pairing";
    case WAKE_PAUSED: return "Link paused";
    case WAKE_UNCONFIRMED: return "Timed out before awake confirmation";
    default: return "Disabled at startup";
    }
}

enum { STATUS_IDLE, STATUS_RETRY, STATUS_SEND_FAILED, STATUS_RECONNECT,
       STATUS_DISCONNECT_FAILED, STATUS_COOLDOWN, STATUS_RESTORED, STATUS_RECONNECTED };
static atomic_int s_recovery;
/* Written only under command ownership, including pairing. */
static unsigned s_subscriptions;
static int64_t s_next_subscription, s_reconnect_after;
static bool s_rebuilding;

static bool recovery_pending(void)
{
    int result = s_recovery;
    return result != STATUS_IDLE && result != STATUS_RESTORED && result != STATUS_RECONNECTED;
}

const char *camera_controller_recovery_status(void)
{
    if (s_selected != CAMERA_PROTOCOL_DJI_RSDK) return "";
    switch (s_recovery) {
    case STATUS_RETRY: return "Resubscribed, waiting for status";
    case STATUS_SEND_FAILED: return "Subscription send failed";
    case STATUS_RECONNECT: return "Reconnecting, waiting for status";
    case STATUS_DISCONNECT_FAILED: return "Disconnect failed, waiting to retry";
    case STATUS_COOLDOWN: return "No fresh status, reconnect cooldown";
    case STATUS_RESTORED: return "Fresh status after subscription retry";
    case STATUS_RECONNECTED: return "Fresh status after reconnect";
    default: return "No recovery attempted";
    }
}

static void observe_wake(const camera_snapshot_t *snapshot)
{
    if (esp_timer_get_time() >= 30000000) {
        if (snapshot && snapshot->valid)
            finish_wake(snapshot->sleeping ? WAKE_ASLEEP : WAKE_UNCONFIRMED);
        else finish_wake(s_wake_connected ? WAKE_NO_STATUS : WAKE_TIMEOUT);
    } else if (snapshot && snapshot->valid && (snapshot->power_on || snapshot->recording)) {
        finish_wake(snapshot->power_on ? WAKE_AWAKE : WAKE_UNKNOWN);
    }
}

void camera_controller_cancel_wake(void)
{
    if (!s_wake_enabled) return;
    camera_snapshot_t snapshot = {0};
    if (s_phase == CAMERA_PHASE_READY && connect_logic_get_state() == PROTOCOL_CONNECTED)
        dji_rs_sdk_get_snapshot(&snapshot);
    observe_wake(&snapshot);
    finish_wake(WAKE_CANCELLED);
}

static bool take_command(void)
{
    return !atomic_exchange(&s_command_busy, true);
}

static void set_recording_task(void *argument)
{
    bool recording = (uintptr_t)argument != 0;
    camera_controller_state_t state;
    camera_controller_get_state(&state);
    if (state.phase != CAMERA_PHASE_READY || !state.recording_valid || state.saving) {
        s_last_command_result = -1;
    } else if (state.protocol == CAMERA_PROTOCOL_DJI_ACTION2) {
        s_last_command_result = dji_action2_set_recording(recording, management_settings()->action2_auto_video);
    } else if (state.protocol == CAMERA_PROTOCOL_DJI_RSDK) {
        s_last_command_result = dji_rs_sdk_set_recording(recording);
        if (s_last_command_result == -2 || s_last_command_result == -3)
            connect_logic_ble_disconnect();
    } else {
        s_last_command_result = -1;
    }
    ESP_LOGI(TAG, "External record target=%u result=%d", recording, s_last_command_result);
    s_command_busy = false;
    vTaskDelete(NULL);
}

static esp_err_t dispatch_recording(bool recording, bool setup)
{
    if (!s_initialized || management_active() != setup) return ESP_ERR_INVALID_STATE;
    if (s_selected == CAMERA_PROTOCOL_GOPRO) return gopro_request_recording(recording);
    if (s_selected == CAMERA_PROTOCOL_DJI_NANO) return dji_nano_request_recording(recording);
    camera_controller_state_t state;
    camera_controller_get_state(&state);
    if (!camera_can_set_recording(&state, recording) || !take_command()) return ESP_ERR_INVALID_STATE;
    if (xTaskCreate(set_recording_task, "camera_record", 4096,
                    (void *)(uintptr_t)recording, 5, NULL) != pdPASS) {
        s_command_busy = false;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

typedef enum { RECORD_BUTTON, RECORD_FLIGHT, RECORD_SETUP } record_source_t;

static esp_err_t recording_request(bool recording, record_source_t source, uint32_t sequence)
{
    if (atomic_flag_test_and_set(&s_request_lock)) return ESP_ERR_INVALID_STATE;
    bool setup = source == RECORD_SETUP;
    if (management_active() != setup || (source == RECORD_FLIGHT && sequence != s_manual_sequence)) {
        atomic_flag_clear(&s_request_lock);
        return ESP_ERR_INVALID_STATE;
    }
    camera_controller_state_t before;
    camera_controller_get_state(&before);
    /* A stale page must never toggle a clip or overwrite pending feedback. */
    if (setup && (recording == before.recording || !camera_can_set_recording(&before, recording) ||
                  before.record_result == CAMERA_RECORD_STARTING || before.record_result == CAMERA_RECORD_STOPPING ||
                  before.record_result == CAMERA_RECORD_UNKNOWN)) {
        atomic_flag_clear(&s_request_lock);
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t result = ESP_ERR_INVALID_STATE;
    if (setup && !recording) {
        /* A bench STOP has no flight retry policy or persistent countdown. */
        result = dispatch_recording(false, true);
    } else if (s_initialized && camera_can_set_recording(&before, recording)) {
        bool old_pending = false;
        uint8_t old_remaining = 0;
        esp_err_t loaded = management_stop_load(&old_pending, &old_remaining);
        /* Replace durable intent before START so a reset cannot resurrect an old
         * STOP against a new clip. A failed save must never block an actual STOP. */
        esp_err_t saved = management_stop_save(!recording, 0);
        result = recording && saved != ESP_OK ? saved : dispatch_recording(recording, setup);
        if (result != ESP_OK && loaded == ESP_OK) (void)management_stop_save(old_pending, old_remaining);
    }
    portENTER_CRITICAL(&s_feedback_mux);
    recording_feedback_request(&s_record_feedback, (uint32_t)(esp_timer_get_time() / 1000),
                               recording, result == ESP_OK);
    ++s_feedback_generation;
    if (source == RECORD_BUTTON && result == ESP_OK) {
        ++s_manual_sequence;
        s_manual_target = recording;
        s_manual_pairing = false;
        s_stop_countdown = 0;
        s_stop_review = false;
    }
    portEXIT_CRITICAL(&s_feedback_mux);
    atomic_flag_clear(&s_request_lock);
    return result;
}

esp_err_t camera_controller_request_hilight(void)
{
    if (!s_initialized || management_active() || s_selected != CAMERA_PROTOCOL_GOPRO)
        return ESP_ERR_INVALID_STATE;
    return gopro_request_hilight();
}

esp_err_t camera_controller_request_recording(bool recording) { return recording_request(recording, RECORD_BUTTON, 0); }
esp_err_t camera_controller_test_recording(bool recording) { return recording_request(recording, RECORD_SETUP, 0); }
esp_err_t camera_controller_automate_recording(bool recording, uint32_t sequence)
{ return recording_request(recording, RECORD_FLIGHT, sequence); }
esp_err_t camera_controller_persist_stop(bool pending, uint8_t remaining, uint32_t sequence)
{
    if (atomic_flag_test_and_set(&s_request_lock)) return ESP_ERR_INVALID_STATE;
    /* An old bridge snapshot must not restore STOP after a newer manual START. */
    esp_err_t result = sequence == s_manual_sequence ? management_stop_save(pending, remaining) : ESP_ERR_INVALID_STATE;
    atomic_flag_clear(&s_request_lock);
    return result;
}
void camera_controller_stop_status(uint8_t seconds, bool review, uint32_t sequence)
{
    portENTER_CRITICAL(&s_feedback_mux);
    if ((!seconds && !review) || sequence == s_manual_sequence) {
        s_stop_countdown = seconds;
        s_stop_review = review;
    }
    portEXIT_CRITICAL(&s_feedback_mux);
}

static void pair_camera(bool use_saved);
static void start_reconnect(void);

static void action2_disconnected(void)
{
    s_protocol = CAMERA_PROTOCOL_DJI_ACTION2;
    s_phase = CAMERA_PHASE_RECONNECTING;
    ESP_LOGW(TAG, "Action 2 link lost; reconnecting");
    start_reconnect();
}

static void detach_action2(void)
{
    dji_action2_detach();
    if (s_ble_profile.connection_status.is_connected) {
        connect_logic_ble_disconnect();
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

void camera_controller_prepare_restart(void)
{
    /* A reset with a live link leaves the camera waiting for its supervision
     * timeout. Suppress automatic reconnect and give BLE time to close. */
    if (s_initialized && s_selected == CAMERA_PROTOCOL_DJI_ACTION2 &&
        s_ble_profile.connection_status.is_connected) detach_action2();
}

/* Called from the BLE task as well as the reconnect worker. Never access
 * NVS here. The worker checks durable STOP intent before and after the link. */
static bool switch_idle(void)
{
    if (!management_ground_allowed() || s_command_busy || dji_action2_peer_protected() ||
        !management_stop_healthy()) return false;
    portENTER_CRITICAL(&s_feedback_mux);
    bool stopping = s_stop_review || s_stop_countdown;
    portEXIT_CRITICAL(&s_feedback_mux);
    return !stopping;
}

static bool allow_alternate_open(void)
{
    return s_dji_worker == DJI_RECONNECTING && switch_idle();
}

static bool can_switch_action2(void)
{
    bool pending;
    uint8_t remaining;
    return switch_idle() && management_stop_load(&pending, &remaining) == ESP_OK && !pending;
}

static bool action2_idle_recovery(bool confirm)
{
    if (s_dji_worker != DJI_IDLE || !switch_idle()) return false;
    portENTER_CRITICAL(&s_feedback_mux);
    bool unresolved = s_record_feedback.pending || s_record_feedback.target_valid ||
                      s_record_feedback.was_recording;
    portEXIT_CRITICAL(&s_feedback_mux);
    if (unresolved) return false;
    if (!confirm) return true;
    if (atomic_flag_test_and_set(&s_request_lock)) return false;
    bool allowed = can_switch_action2() && s_dji_worker == DJI_IDLE && switch_idle();
    atomic_flag_clear(&s_request_lock);
    return allowed;
}

static bool confirm_alternate(void)
{
    dji_action2_state_t active;
    dji_action2_get_state(&active);
    if (!active.recording_valid || active.recording || active.saving || active.command_pending ||
        atomic_flag_test_and_set(&s_request_lock)) return false;
    bool accepted = s_dji_worker == DJI_RECONNECTING && can_switch_action2() &&
                    s_ble_profile.connection_status.is_connected && dji_action2_confirm_selected();
    if (accepted) {
        /* Discard stale flight requests and telemetry belonging to the old peer. */
        portENTER_CRITICAL(&s_feedback_mux);
        ++s_manual_sequence;
        ++s_feedback_generation;
        s_manual_pairing = true;
        s_record_feedback = (recording_feedback_t){0};
        s_telemetry = (camera_telemetry_t){0};
        portEXIT_CRITICAL(&s_feedback_mux);
    }
    atomic_flag_clear(&s_request_lock);
    return accepted;
}

static void reconnect_task(void *argument)
{
    (void)argument;
    /* A task may run before xTaskCreate returns. Only a live worker can
     * accept a handoff, never a pending allocation that could fail. */
    s_dji_worker = DJI_RECONNECTING;
    uint8_t address[ESP_BD_ADDR_LEN];
    uint8_t address_type;
    const TickType_t interval = pdMS_TO_TICKS(1000);
    TickType_t last_attempt = xTaskGetTickCount() - interval;
    bool first_link = true;
    bool retry_primary = false;
    uint8_t skipped = 0;

    while (!dji_action2_is_ready() && s_dji_worker == DJI_RECONNECTING &&
           dji_action2_get_profile(address, &address_type)) {
        s_phase = CAMERA_PHASE_RECONNECTING;
        TickType_t elapsed = xTaskGetTickCount() - last_attempt;
        if (elapsed < interval) vTaskDelay(interval - elapsed);
        if (s_dji_worker == DJI_PAIR_QUEUED) break;
        last_attempt = xTaskGetTickCount();

        if (picker_link_begin(false, NULL) == PICK_BLOCKED) continue;
        /* One scan for the entire saved set. Only a completed scan without
         * the primary can open an alternate, never a failed GATT exchange. */
        ble_alternates_t list = {0};
        ble_set_reconnect_target(address, address_type);
        if (!retry_primary && dji_action2_alternate(1, list.peers[0], &list.peers[0][6]) &&
            can_switch_action2()) {
            list.count = 1;
            while (list.count < 4 && dji_action2_alternate(list.count + 1, list.peers[list.count],
                                                           &list.peers[list.count][6])) ++list.count;
            list.skipped = skipped;
            ble_offer_alternates(&list, allow_alternate_open);
        }
        int connected = connect_logic_ble_connect_target(&first_link);
        unsigned choice = ble_chosen_alternate();
        retry_primary = !choice && !ble_reconnect_target_absent();
        /* A saved peer that advertises but never verifies must not starve
         * the others. A successful verification exits the worker. */
        if (choice && choice <= list.count) skipped |= (uint8_t)(1u << (choice - 1));
        else skipped = 0;
        picker_link_end();
        if (connected != 0) continue;
        bool alternate = choice != 0;
        if (choice > list.count) {
            detach_action2();
            continue;
        }
        if (alternate) {
            memcpy(address, list.peers[choice - 1], 6);
            address_type = list.peers[choice - 1][6];
        }
        ble_diagnostics_t remote;
        ble_get_diagnostics(&remote);
        if (s_dji_worker == DJI_RECONNECTING && remote.address_type == address_type &&
            !memcmp(address, s_ble_profile.remote_bda, 6) && (!alternate || can_switch_action2()) &&
            (alternate ? dji_action2_begin_selected() : dji_action2_begin_session()) == ESP_OK) {
            int deadline = 100;
            for (int i = 0; i < deadline && s_dji_worker == DJI_RECONNECTING &&
                            s_ble_profile.connection_status.is_connected; ++i) {
                if (alternate && !management_ground_allowed()) break;
                if (dji_action2_is_ready() && (!alternate || confirm_alternate())) {
                    s_phase = CAMERA_PHASE_READY;
                    ESP_LOGI(TAG, "Action 2 session restored%s", alternate ? " (saved alternate)" : "");
                    break;
                }
                /* Allow time for a human approval plus the first fresh report. */
                if (dji_action2_approval_requested() && management_ground_allowed()) deadline = 600;
                vTaskDelay(pdMS_TO_TICKS(100));
            }
            if (s_phase == CAMERA_PHASE_READY && dji_action2_is_ready()) break;
        }
        if (s_dji_worker == DJI_RECONNECTING) detach_action2();
    }

    /* Manual discovery can reuse this worker instead of allocating another stack. */
    int expected = DJI_RECONNECTING;
    if (!atomic_compare_exchange_strong(&s_dji_worker, &expected, DJI_IDLE) && expected == DJI_PAIR_QUEUED) {
        detach_action2();
        pair_camera(false);
    }
    vTaskDelete(NULL);
}

static void start_reconnect(void)
{
    int expected = DJI_IDLE;
    if (!atomic_compare_exchange_strong(&s_dji_worker, &expected, DJI_ALLOCATING)) return;
    BaseType_t created = xTaskCreate(reconnect_task, "action2_reconnect", 8192,
                                     NULL, 5, NULL);
    if (created != pdPASS) {
        s_phase = CAMERA_PHASE_SCAN_FAILED;
        s_dji_worker = DJI_IDLE;
        ESP_LOGE(TAG, "Could not start Action 2 reconnect task");
    }
}

/* The boot window is tied to module uptime, never to a reconnect. The worker
 * owns the picker link and command slot for the entire radio transaction. */
static bool boot_wake_allowed(void)
{
    if (!s_wake_enabled) return false;
    if (management_active() || picker_used() ||
        s_selected != CAMERA_PROTOCOL_DJI_RSDK || !s_rs_saved || s_rs_save_error ||
        management_settings()->link_paused) {
        camera_controller_cancel_wake();
        return false;
    }
    if (!s_ble_profile.connection_status.is_connected) {
        observe_wake(NULL);
        return s_wake_enabled;
    }
    camera_snapshot_t snapshot = {0};
    dji_rs_sdk_get_snapshot(&snapshot);
    observe_wake(&snapshot);
    return s_wake_enabled && snapshot.valid && snapshot.sleeping && !snapshot.recording;
}

static void try_boot_wake(void)
{
    int64_t now = esp_timer_get_time();
    if (!boot_wake_allowed() || now < s_next_wake_us || now > 27500000) return;
    s_next_wake_us = now + 8000000;
    if (!dji_wake_broadcast(s_rs_profile, boot_wake_allowed)) {
        finish_wake(WAKE_RADIO_ERROR);
        ESP_LOGW(TAG, "DJI wake unavailable. Continuing normal reconnection");
    }
}

static void pair_camera(bool use_saved)
{
    bool explicit_pair = s_dji_worker == DJI_PAIR_QUEUED;
    if (!take_command()) {
        if (explicit_pair) picker_finish(false, false);
        s_dji_worker = DJI_IDLE;
        return;
    }
    uint8_t peer[7];
    picker_link_t pick = picker_link_begin(explicit_pair, peer);
    s_dji_worker = DJI_IDLE;
    if (pick == PICK_BLOCKED) {
        if (explicit_pair) picker_finish(false, false);
        s_command_busy = false;
        return;
    }
    bool targeted = pick == PICK_SELECTED;
    if (targeted) s_action2_issue = "";
    if (explicit_pair || targeted || !use_saved) {
        camera_controller_cancel_wake();
        s_recovery = STATUS_IDLE;
        s_rebuilding = false;
        s_reconnect_after = 0;
    }
    s_last_command_result = 0;
    s_protocol = CAMERA_PROTOCOL_NONE;

    connect_state_t state = connect_logic_get_state();
    if (state == BLE_CONNECTED || state == PROTOCOL_CONNECTED) {
        if (s_selected == CAMERA_PROTOCOL_DJI_ACTION2) dji_action2_detach();
        connect_logic_ble_disconnect();
        vTaskDelay(pdMS_TO_TICKS(800));
    }

    if (s_selected == CAMERA_PROTOCOL_DJI_ACTION2) dji_action2_reset();
    else dji_rs_sdk_reset();
    s_phase = CAMERA_PHASE_SCANNING;
    bool remembered = use_saved && s_selected == CAMERA_PROTOCOL_DJI_RSDK && s_rs_saved;
    if (targeted) ble_set_reconnect_target(peer, peer[6]);
    else if (remembered) ble_set_reconnect_target(s_rs_profile, s_rs_profile[6]);
    bool first_link = true;
    bool selected_action2 = targeted && s_selected == CAMERA_PROTOCOL_DJI_ACTION2;
    int connected = selected_action2 ? connect_logic_ble_connect_target(&first_link) :
                                      connect_logic_ble_connect(remembered || targeted);
    /* The list can outlive an advertising interval. Retry once, still pinned
     * to the chosen address and type. Never repeat a protocol approval. */
    if (selected_action2 && connected != 0 &&
        !s_ble_profile.connection_status.is_connected && ble_connect_attempt_finished()) {
        ble_set_reconnect_target(peer, peer[6]);
        first_link = false;
        connected = connect_logic_ble_connect_target(&first_link);
    }
    ble_diagnostics_t remote;
    ble_get_diagnostics(&remote);
    bool wrong_peer = remembered && connected == 0 &&
        (remote.address_type != s_rs_profile[6] || memcmp(s_ble_profile.remote_bda, s_rs_profile, 6));
    if (connected != 0 || wrong_peer || !picker_matches(s_ble_profile.remote_bda, remote.address_type)) {
        s_phase = s_ble_profile.connection_status.is_connected
            ? CAMERA_PHASE_GATT_MISMATCH
            : CAMERA_PHASE_SCAN_FAILED;
        if (wrong_peer) {
            finish_wake(WAKE_LINK_ERROR);
            connect_logic_ble_disconnect();
        } else if (remembered && connected != 0 && !s_ble_profile.connection_status.is_connected &&
                   connect_logic_get_state() == BLE_INIT_COMPLETE && ble_reconnect_target_absent()) {
            try_boot_wake();
        }
        if (targeted) {
            if (selected_action2 && !picker_matches(s_ble_profile.remote_bda, remote.address_type) && !connected)
                s_action2_issue = "peer";
            if (s_ble_profile.connection_status.is_connected) connect_logic_ble_disconnect();
            picker_finish(false, false);
        }
        picker_link_end();
        s_command_busy = false;
        return;
    }

    if (s_selected == CAMERA_PROTOCOL_DJI_RSDK) {
        s_pairing_code = (uint16_t)(esp_random() % 10000);
        s_phase = CAMERA_PHASE_VERIFYING;
        dji_rs_sdk_connect_result_t result = dji_rs_sdk_connect(s_pairing_code, remembered);
        if (result != DJI_RSDK_CONNECT_READY) finish_wake(WAKE_LINK_ERROR);
        if (targeted && result == DJI_RSDK_CONNECT_READY) {
            /* Subscription acknowledgement alone does not prove that status is arriving. */
            camera_snapshot_t snapshot = {0};
            for (unsigned i = 0; i < 80 && connect_logic_get_state() == PROTOCOL_CONNECTED; ++i) {
                dji_rs_sdk_get_snapshot(&snapshot);
                if (snapshot.valid) break;
                vTaskDelay(pdMS_TO_TICKS(100));
            }
            if (!snapshot.valid || connect_logic_get_state() != PROTOCOL_CONNECTED ||
                !picker_matches(s_ble_profile.remote_bda, remote.address_type))
                result = DJI_RSDK_CONNECT_SUBSCRIBE_FAILED;
        }
        s_protocol = CAMERA_PROTOCOL_DJI_RSDK;
        s_phase = result == DJI_RSDK_CONNECT_READY ? CAMERA_PHASE_READY :
                  result == DJI_RSDK_CONNECT_REJECTED ? CAMERA_PHASE_PAIR_REJECTED :
                  result == DJI_RSDK_CONNECT_SUBSCRIBE_FAILED ? CAMERA_PHASE_SUBSCRIBE_FAILED :
                  CAMERA_PHASE_SCAN_FAILED;
        if (result == DJI_RSDK_CONNECT_READY) {
            s_wake_connected = true;
            /* A natural disconnect can also interrupt a subscription retry. */
            if (recovery_pending()) {
                s_rebuilding = true;
                s_recovery = STATUS_RECONNECT;
            }
            s_subscriptions = 0;
            s_next_subscription = esp_timer_get_time() + 5000000;
            ble_diagnostics_t diagnostics;
            ble_get_diagnostics(&diagnostics);
            uint8_t profile[7];
            memcpy(profile, s_ble_profile.remote_bda, 6);
            profile[6] = diagnostics.address_type;
            if (!s_rs_saved || s_rs_save_error || memcmp(profile, s_rs_profile, sizeof(profile))) {
                nvs_handle_t handle;
                esp_err_t saved = nvs_open("dji_rsdk", NVS_READWRITE, &handle);
                if (saved == ESP_OK) {
                    /* Invalidate previous consent before replacing the target,
                     * including when switching back to an older camera. */
                    saved = nvs_erase_key(handle, "wake_peer");
                    if (saved == ESP_ERR_NVS_NOT_FOUND) saved = ESP_OK;
                    if (saved == ESP_OK) saved = nvs_set_blob(handle, "target", profile, sizeof(profile));
                    if (saved == ESP_OK) saved = nvs_commit(handle);
                    nvs_close(handle);
                }
                if (saved != ESP_OK) ESP_LOGE(TAG, "Could not save R SDK camera: %s", esp_err_to_name(saved));
                /* Keep the selected target for this boot even if NVS failed.
                 * Retry the write on reconnect instead of returning to the old camera. */
                memcpy(s_rs_profile, profile, sizeof(profile));
                s_rs_saved = true;
                s_rs_save_error = saved != ESP_OK;
            }
        } else {
            connect_logic_ble_disconnect();
        }
        if (targeted) picker_finish(result == DJI_RSDK_CONNECT_READY, !s_rs_save_error);
    } else {
        s_protocol = CAMERA_PROTOCOL_DJI_ACTION2;
        s_phase = CAMERA_PHASE_ACTION2_SESSION;
        if (targeted || explicit_pair) {
            bool verified = false;
            if (dji_action2_begin_selected() == ESP_OK) {
                for (unsigned i = 0; i < 600 && s_ble_profile.connection_status.is_connected; ++i) {
                    if (targeted && !picker_matches(s_ble_profile.remote_bda, remote.address_type)) break;
                    if (dji_action2_confirm_selected()) { verified = true; break; }
                    vTaskDelay(pdMS_TO_TICKS(100));
                }
            }
            dji_action2_state_t active;
            dji_action2_get_state(&active);
            if (!verified) {
                s_action2_issue = !s_ble_profile.connection_status.is_connected ? "lost" :
                    active.stage == DJI_ACTION2_READY ? "status" :
                    active.stage == DJI_ACTION2_WAITING_APPROVAL ? "approval" : "setup";
                detach_action2();
                s_phase = CAMERA_PHASE_PAIR_REJECTED;
            }
            if (targeted) picker_finish(verified, !active.profile_save_error);
        } else if (dji_action2_begin_session() != ESP_OK) s_phase = CAMERA_PHASE_PAIR_REJECTED;
    }
    picker_link_end();
    s_command_busy = false;
}

static void pair_camera_task(void *argument)
{
    (void)argument;
    pair_camera(false);
    vTaskDelete(NULL);
}

/* A transport connection does not imply live camera status. Never use a
 * shutter command as a probe. A fresh push is the only success signal. */
static void recover_status(void)
{
    if (s_selected != CAMERA_PROTOCOL_DJI_RSDK || s_phase != CAMERA_PHASE_READY ||
        s_dji_worker != DJI_IDLE || management_settings()->link_paused ||
        connect_logic_get_state() != PROTOCOL_CONNECTED) return;
    camera_snapshot_t snapshot;
    dji_rs_sdk_get_snapshot(&snapshot);
    /* During setup keep observing an outstanding retry, without sending anything. */
    if (snapshot.valid ? !recovery_pending() : management_active()) return;
    if (!take_command()) return;
    if (picker_link_begin(false, NULL) != PICK_NORMAL) {
        s_command_busy = false;
        return;
    }
    ble_diagnostics_t peer;
    ble_get_diagnostics(&peer);
    if (s_phase != CAMERA_PHASE_READY || s_dji_worker != DJI_IDLE ||
        !s_rs_saved || s_rs_save_error || !s_ble_profile.connection_status.is_connected ||
        connect_logic_get_state() != PROTOCOL_CONNECTED || peer.address_type != s_rs_profile[6] ||
        memcmp(s_ble_profile.remote_bda, s_rs_profile, 6)) goto done;
    int64_t now = esp_timer_get_time();
    dji_rs_sdk_get_snapshot(&snapshot);
    if (snapshot.valid) {
        if (!recovery_pending()) goto done;
        s_recovery = s_rebuilding ? STATUS_RECONNECTED : STATUS_RESTORED;
        s_subscriptions = 0;
        s_rebuilding = false;
    } else if (!management_active() && now >= s_next_subscription) {
        if (s_subscriptions < 2) {
            ++s_subscriptions;
            s_next_subscription = now + 3000000;
            s_recovery = dji_rs_sdk_resubscribe() ? STATUS_RETRY : STATUS_SEND_FAILED;
        } else if (now < s_reconnect_after) {
            if (s_recovery != STATUS_DISCONNECT_FAILED) s_recovery = STATUS_COOLDOWN;
        } else {
            s_reconnect_after = now + 60000000;
            if (connect_logic_ble_disconnect() == 0) {
                s_rebuilding = true;
                s_recovery = STATUS_RECONNECT;
                s_phase = CAMERA_PHASE_RECONNECTING;
            } else s_recovery = STATUS_DISCONNECT_FAILED;
        }
    }
done:
    picker_link_end();
    s_command_busy = false;
}

static void wait_for_dji_startup(void)
{
    /* Only shorten the startup grace period for a known peer. Keep the
     * original window for discovery, slow GATT registration and maintenance. */
    bool saved = s_selected == CAMERA_PROTOCOL_DJI_ACTION2
        ? dji_action2_get_profile(NULL, NULL) : s_rs_saved;
    unsigned step_ms = saved ? 20 : 100;
    for (unsigned elapsed = 0; elapsed < 500; elapsed += step_ms) {
        vTaskDelay(pdMS_TO_TICKS(step_ms));
        if (saved && ble_client_registered() && !management_active()) break;
    }
}

static void auto_connect_task(void *argument)
{
    (void)argument;
    wait_for_dji_startup();
    if (s_selected == CAMERA_PROTOCOL_DJI_ACTION2 && dji_action2_get_profile(NULL, NULL)) {
        s_protocol = CAMERA_PROTOCOL_DJI_ACTION2;
        s_phase = CAMERA_PHASE_RECONNECTING;
        start_reconnect();
        vTaskDelete(NULL);
        return;
    }
    if (management_active()) camera_controller_cancel_wake();
    bool profile_error = false;
    if (s_selected == CAMERA_PROTOCOL_DJI_ACTION2) {
        dji_action2_state_t a2;
        dji_action2_get_state(&a2);
        profile_error = a2.profile_save_error;
        if (profile_error) {
            s_protocol = CAMERA_PROTOCOL_DJI_ACTION2;
            s_phase = CAMERA_PHASE_SCAN_FAILED;
        }
    }
    if (!profile_error && s_dji_worker == DJI_IDLE && !management_active() && (s_rs_saved || !picker_used()))
        pair_camera(s_rs_saved);
    /* The BLE callback only invalidates the link. Restore the full R SDK session
     * here, including approval, version query and status subscription. */
    while (s_selected == CAMERA_PROTOCOL_DJI_RSDK) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        dji_wake_retry_stop();
        if (s_wake_enabled && (management_active() || esp_timer_get_time() >= 30000000))
            camera_controller_cancel_wake();
        if (s_wake_enabled && s_phase == CAMERA_PHASE_READY && boot_wake_allowed() &&
            connect_logic_get_state() == PROTOCOL_CONNECTED && take_command()) {
            uint8_t unused[7];
            if (picker_link_begin(false, unused) == PICK_NORMAL) {
                try_boot_wake();
                picker_link_end();
            }
            s_command_busy = false;
        }
        recover_status();
        if (s_rs_saved && !s_command_busy && s_dji_worker == DJI_IDLE && !management_active() &&
            s_phase != CAMERA_PHASE_PAIR_REJECTED &&
            connect_logic_get_state() == BLE_INIT_COMPLETE) {
            pair_camera(true);
        }
    }
    vTaskDelete(NULL);
}

static esp_err_t init_dji(void)
{
    if (s_selected == CAMERA_PROTOCOL_DJI_ACTION2) {
        s_pairing_code = 5160;
        dji_action2_init(action2_disconnected);
        dji_action2_set_idle_policy(action2_idle_recovery);
    } else {
        esp_err_t result = dji_rs_sdk_init();
        if (result != ESP_OK) return result;
    }
    if (connect_logic_ble_init() != 0) return ESP_FAIL;
    if (s_selected == CAMERA_PROTOCOL_DJI_ACTION2) dji_action2_load_profile();
    else {
        s_rs_saved = s_wake_enabled = false;
        s_wake_connected = false;
        s_recovery = STATUS_IDLE;
        s_rebuilding = false;
        s_reconnect_after = 0;
        s_next_wake_us = 0;
        nvs_handle_t handle;
        if (nvs_open("dji_rsdk", NVS_READONLY, &handle) == ESP_OK) {
            size_t size = sizeof(s_rs_profile);
            s_rs_saved = nvs_get_blob(handle, "target", s_rs_profile, &size) == ESP_OK &&
                size == sizeof(s_rs_profile) && dji_wake_peer_valid(s_rs_profile);
            uint8_t approved[7];
            size = sizeof(approved);
            s_wake_enabled = s_rs_saved && nvs_get_blob(handle, "wake_peer", approved, &size) == ESP_OK &&
                size == sizeof(approved) && !memcmp(approved, s_rs_profile, size);
            nvs_close(handle);
        }
        s_wake_result = !s_rs_saved ? WAKE_NO_PEER : s_wake_enabled ? WAKE_WAIT : WAKE_OFF;
    }
    return ESP_OK;
}

esp_err_t camera_controller_init(void)
{
    s_selected = management_camera();
    /* Paused links keep their saved profiles and skip BLE entirely. */
    if (management_settings()->link_paused) {
        s_wake_enabled = false;
        s_wake_result = WAKE_PAUSED;
        s_initialized = false;
        return ESP_OK;
    }
    esp_err_t result;
    switch (s_selected) {
    case CAMERA_PROTOCOL_DJI_ACTION2:
    case CAMERA_PROTOCOL_DJI_RSDK: result = init_dji(); break;
    case CAMERA_PROTOCOL_DJI_NANO: result = dji_nano_init(); break;
    case CAMERA_PROTOCOL_GOPRO: result = gopro_init(management_settings()->gopro_auto_wake); break;
    default: result = ESP_ERR_INVALID_STATE; break;
    }
    if (result == ESP_OK) {
        // Set defaults after BLE initialization, before any camera starts scanning.
        const uint8_t tx = management_settings()->ble_tx;
        const esp_power_level_t power = tx == 1 ? ESP_PWR_LVL_P3 : tx == 2 ? ESP_PWR_LVL_P15 : ESP_PWR_LVL_P9;
        const esp_ble_power_type_t types[] = {ESP_BLE_PWR_TYPE_DEFAULT, ESP_BLE_PWR_TYPE_SCAN, ESP_BLE_PWR_TYPE_ADV};
        for (unsigned i = 0; i < sizeof(types) / sizeof(types[0]); ++i) {
            if (esp_ble_tx_power_set(types[i], power) != ESP_OK)
                ESP_LOGW(TAG, "BLE TX power setting failed for type %d", types[i]);
        }
    }
    s_phase = result == ESP_OK ? CAMERA_PHASE_IDLE : CAMERA_PHASE_SCAN_FAILED;
    s_initialized = result == ESP_OK;
    return result;
}

void camera_controller_start(void)
{
    if (!s_initialized) return;
    if (s_selected == CAMERA_PROTOCOL_GOPRO) { gopro_start(); return; }
    if (s_selected == CAMERA_PROTOCOL_DJI_NANO) { dji_nano_start(); return; }
    if (xTaskCreate(auto_connect_task, "dji_auto_connect", 8192, NULL, 5, NULL) != pdPASS)
        s_phase = CAMERA_PHASE_SCAN_FAILED;
}

void camera_controller_short_press(void)
{
    if (!s_initialized || management_active()) return;
    if (s_protocol == CAMERA_PROTOCOL_DJI_ACTION2) {
        dji_action2_state_t action2;
        dji_action2_get_state(&action2);
        if (action2.stage == DJI_ACTION2_SESSION_SETUP || action2.stage == DJI_ACTION2_REJECTED) {
            if (take_command()) {
                dji_action2_trigger_pairing();
                s_command_busy = false;
            }
            return;
        }
    }
    camera_controller_state_t state;
    camera_controller_get_state(&state);
    /* A button press without a known recording state has no toggle target.
     * Do not create a phantom failed command that blocks pairing. */
    if (camera_can_request_recording(&state)) camera_controller_request_recording(!state.recording);
}

static esp_err_t request_pairing(void)
{
    if (!s_initialized || s_command_busy || s_dji_worker == DJI_PAIR_QUEUED ||
        s_dji_worker == DJI_ALLOCATING) return ESP_ERR_INVALID_STATE;
    camera_controller_state_t state;
    camera_controller_get_state(&state);
    if (state.command_pending || ((state.link_connected || state.phase == CAMERA_PHASE_READY) &&
        (!state.recording_valid || state.recording || state.saving))) return ESP_ERR_INVALID_STATE;
    bool previous_stop;
    uint8_t remaining;
    esp_err_t loaded = management_stop_load(&previous_stop, &remaining);
    if (loaded != ESP_OK) return loaded;
    esp_err_t clear = management_stop_save(false, 0);
    if (clear != ESP_OK) return clear;
    portENTER_CRITICAL(&s_feedback_mux);
    s_record_feedback = (recording_feedback_t){0};
    ++s_feedback_generation;
    portEXIT_CRITICAL(&s_feedback_mux);
    if (s_selected == CAMERA_PROTOCOL_GOPRO) { gopro_request_pairing(); return ESP_OK; }
    if (s_selected == CAMERA_PROTOCOL_DJI_NANO) { dji_nano_request_pairing(); return ESP_OK; }
    esp_err_t result = ESP_ERR_INVALID_STATE;
    int expected = DJI_RECONNECTING;
    if (!s_command_busy && atomic_compare_exchange_strong(&s_dji_worker, &expected, DJI_PAIR_QUEUED))
        return ESP_OK;
    expected = DJI_IDLE;
    if (!s_command_busy && atomic_compare_exchange_strong(&s_dji_worker, &expected, DJI_PAIR_QUEUED)) {
        s_phase = CAMERA_PHASE_SCANNING;
        if (xTaskCreate(pair_camera_task, "dji_pair", 8192, NULL, 5, NULL) == pdPASS) return ESP_OK;
        s_phase = CAMERA_PHASE_SCAN_FAILED;
        s_dji_worker = DJI_IDLE;
        result = ESP_ERR_NO_MEM;
    }
    if (previous_stop) {
        esp_err_t restored = management_stop_save(true, remaining);
        if (restored != ESP_OK) return restored;
    }
    return result;
}

esp_err_t camera_controller_request_pairing(void)
{
    if (atomic_flag_test_and_set(&s_request_lock)) return ESP_ERR_INVALID_STATE;
    esp_err_t result = request_pairing();
    if (result == ESP_OK) {
        /* A pending STOP belongs to the previous camera. Invalidate any
         * bridge snapshot taken before pairing cleared the stored intent. */
        portENTER_CRITICAL(&s_feedback_mux);
        ++s_manual_sequence;
        s_manual_pairing = true;
        s_stop_countdown = 0;
        s_stop_review = false;
        portEXIT_CRITICAL(&s_feedback_mux);
    }
    atomic_flag_clear(&s_request_lock);
    return result;
}

static void get_raw_state(camera_controller_state_t *state)
{
    bool paused = management_settings()->link_paused;
    if (paused || !s_initialized) {
        *state = (camera_controller_state_t){.protocol = s_selected, .phase = paused ? CAMERA_PHASE_LINK_PAUSED : s_phase};
        return;
    }
    if (s_selected == CAMERA_PROTOCOL_GOPRO) { gopro_get_state(state); return; }
    if (s_selected == CAMERA_PROTOCOL_DJI_NANO) { dji_nano_get_state(state); return; }
    *state = (camera_controller_state_t) {
        .protocol = s_protocol,
        .phase = s_phase,
        .pairing_code = s_pairing_code,
        .last_command_result = s_last_command_result,
        .command_pending = s_command_busy || s_dji_worker == DJI_PAIR_QUEUED,
        .link_connected = s_ble_profile.connection_status.is_connected,
    };

    if (state->protocol == CAMERA_PROTOCOL_DJI_ACTION2) {
        dji_action2_state_t action2;
        dji_action2_get_state(&action2);
        state->last_command_result = action2.last_command_result;
        state->recording = action2.recording;
        state->recording_valid = action2.recording_valid;
        state->saving = action2.saving;
        state->battery_valid = action2.battery_valid;
        state->snapshot = action2.snapshot;
        state->command_pending |= action2.command_pending;
        state->profile_save_error = action2.profile_save_error;
        state->rssi = action2.rssi;
        state->action2 = action2.link;
        if (state->phase == CAMERA_PHASE_RECONNECTING) {
            if (state->link_connected && dji_action2_approval_requested())
                state->phase = CAMERA_PHASE_ACTION2_PAIRING;
        } else {
            switch (action2.stage) {
            case DJI_ACTION2_SESSION_SETUP: state->phase = CAMERA_PHASE_ACTION2_SESSION; break;
            case DJI_ACTION2_WAITING_APPROVAL: state->phase = CAMERA_PHASE_ACTION2_PAIRING; break;
            case DJI_ACTION2_READY: state->phase = CAMERA_PHASE_READY; break;
            case DJI_ACTION2_REJECTED: state->phase = CAMERA_PHASE_PAIR_REJECTED; break;
            default: break;
            }
        }
    }

    connect_state_t link = connect_logic_get_state();
    if (state->protocol == CAMERA_PROTOCOL_DJI_RSDK) {
        state->profile_save_error = s_rs_save_error;
        dji_rs_sdk_get_snapshot(&state->snapshot);
        if (s_wake_enabled && link == PROTOCOL_CONNECTED && s_phase == CAMERA_PHASE_READY)
            observe_wake(&state->snapshot);
        state->recording = state->snapshot.recording;
        state->recording_valid = state->snapshot.recording_valid && link == PROTOCOL_CONNECTED;
        state->battery_valid = state->snapshot.valid && state->snapshot.battery <= 100;
        if ((link != PROTOCOL_CONNECTED || !state->snapshot.valid) && state->phase == CAMERA_PHASE_READY) {
            state->phase = CAMERA_PHASE_WAITING_STATUS;
        }
    }
    if (state->phase == CAMERA_PHASE_IDLE) {
        if (link == BLE_NOT_INIT) {
            state->phase = CAMERA_PHASE_INITIALIZING;
        } else if (link == BLE_SEARCHING) {
            state->phase = CAMERA_PHASE_SCANNING;
        }
    }
}

void camera_controller_get_state(camera_controller_state_t *state)
{
    if (!state) return;
    portENTER_CRITICAL(&s_feedback_mux);
    uint32_t generation = s_feedback_generation;
    portEXIT_CRITICAL(&s_feedback_mux);
    get_raw_state(state);
    portENTER_CRITICAL(&s_feedback_mux);
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    camera_telemetry_apply(&s_telemetry, now, management_settings(), state);
    /* A snapshot taken before a new request cannot confirm that request. */
    if (generation == s_feedback_generation)
        recording_feedback_apply(&s_record_feedback, now, state);
    else
        state->record_result = s_record_feedback.result;
    state->manual_command_sequence = s_manual_sequence;
    state->manual_record_target = s_manual_target;
    state->manual_pairing = s_manual_pairing;
    state->stop_delay_remaining = s_stop_countdown;
    state->stop_review = s_stop_review;
    state->stop_persistence_error = !management_stop_healthy();
    portEXIT_CRITICAL(&s_feedback_mux);
}
