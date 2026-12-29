#include "dji_action2.h"
#include "dji_action2_status.h"
#include "action2_profiles.h"
#include <stdatomic.h>

#include <stdlib.h>
#include <string.h>

#ifndef RR_ACTION2_HOST_TEST
#include "esp_timer.h"
#include "esp_mac.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "ble.h"
#include "connect_logic.h"
#endif

#include "../camera_profile.h"

#define NVS_NAMESPACE "camlink"
#define DUML_MAX_FRAME_LENGTH 64

static const char *TAG = "DJI_ACTION2";
static const uint8_t pair_fixture[] = {
    0x0f, '0', '0', '1', '7', '4', '9', '3', '1', '9', '2', '8', '6', '1', '0', '2',
    0x04, '5', '1', '6', '0',
};
static uint8_t s_pair_request[sizeof(pair_fixture)];
static bool s_identity_ready;

static _Atomic(dji_action2_stage_t) s_stage;
static atomic_bool s_recording, s_record_pending, s_record_target, s_preparing;
static atomic_int s_last_result;
static portMUX_TYPE s_status_mux = portMUX_INITIALIZER_UNLOCKED;
static action2_status_t s_info;
static bool s_remembered;
static atomic_bool s_profile_busy, s_profile_save_error;
static atomic_bool s_selected_session;
static atomic_uint s_sequence = 0x0100;
static uint8_t s_mac[ESP_BD_ADDR_LEN];
static uint8_t s_address_type;
static action2_profiles_t s_profiles;
static bool s_migrate;
static atomic_bool s_approval_requested;
static atomic_bool s_protect_peer;
static portMUX_TYPE s_profiles_mux = portMUX_INITIALIZER_UNLOCKED;
#ifdef QUADREC_SELECTED_LINK
static atomic_bool s_keepalive_active;
static atomic_uint s_expected_status;
static atomic_uint s_expected_pair;
static void (*s_sample)(uint32_t);
void dji_action2_observe(void (*sample)(uint32_t)) { s_sample = sample; }
bool dji_action2_idle(void) { return !s_keepalive_active; }
#else
static TaskHandle_t s_keepalive_task;
static bool (*s_idle_policy)(bool confirm);
static atomic_bool s_idle_closing;
void dji_action2_set_idle_policy(bool (*allowed)(bool confirm)) { s_idle_policy = allowed; }
#endif
static uint32_t s_official_heartbeat_replies;
static atomic_uint s_polled_status_replies;
static atomic_uchar s_polled_status_raw;
static atomic_uchar s_sender = 0x02;
static atomic_bool s_identity_probe_received;
static atomic_bool s_identity_probe_waiting;
static atomic_uint s_probe_count, s_ready_ms;
static atomic_bool s_record_state_received, s_saving;
static _Atomic(TickType_t) s_record_state_tick;
static TickType_t s_record_command_tick;
static uint16_t s_record_command_sequence;

static bool record_status_known(uint8_t raw)
{
    return raw == 0x01 || raw == 0x81 || raw == 0xc1;
}

static bool recording_fresh(void)
{
#ifndef QUADREC_SELECTED_LINK
    if (s_idle_closing) return false;
#endif
    return s_stage == DJI_ACTION2_READY && s_record_state_received &&
        (TickType_t)(xTaskGetTickCount() - s_record_state_tick) < pdMS_TO_TICKS(5000);
}
static dji_action2_disconnect_callback_t s_disconnect_callback;

static duml_rx_t s_rx;
static _Atomic(TickType_t) s_rx_tick;
static void handle_frame(duml_frame_t frame);
static void notification_handler(const uint8_t *data, size_t length)
{
    TickType_t now = xTaskGetTickCount();
    if ((TickType_t)(now - s_rx_tick) >= pdMS_TO_TICKS(1000)) s_rx.used = 0;
    s_rx_tick = now;
    duml_rx_feed(&s_rx, data, length, handle_frame);
}

static esp_err_t send_duml_with_sequence(uint8_t receiver, uint16_t sequence,
                                         uint8_t flags, uint8_t command_set, uint8_t command_id,
                                         const uint8_t *payload, size_t payload_length)
{
    uint8_t frame[DUML_MAX_FRAME_LENGTH];
    size_t length = duml_build(frame, sizeof(frame), s_sender, receiver, sequence,
                               flags, command_set, command_id, payload, payload_length);
    if (!length) return ESP_ERR_INVALID_SIZE;
    return ble_write_without_response(s_ble_profile.conn_id, s_ble_profile.write_char_handle,
                                      frame, length);
}

static esp_err_t send_duml(uint8_t receiver, uint8_t flags, uint8_t command_set,
                           uint8_t command_id, const uint8_t *payload, size_t payload_length)
{
    return send_duml_with_sequence(receiver, (uint16_t)s_sequence++, flags, command_set, command_id,
                                   payload, payload_length);
}

static bool duml_self_test(void)
{
    static const uint8_t expected[] = {
        0x55, 0x22, 0x04, 0xea, 0x02, 0x07, 0x80, 0x92,
        0x40, 0x07, 0x45, 0x0f, 0x30, 0x30, 0x31, 0x37,
        0x34, 0x39, 0x33, 0x31, 0x39, 0x32, 0x38, 0x36,
        0x31, 0x30, 0x32, 0x04, 0x35, 0x31, 0x36, 0x30,
        0x2e, 0x42,
    };
    uint8_t frame[sizeof(expected)];
    duml_frame_t parsed;
    bool pairing_ok = duml_build(frame, sizeof(frame), 0x02, 0x07, 0x8092,
                      0x40, 0x07, 0x45, pair_fixture, sizeof(pair_fixture)) == sizeof(expected) &&
           memcmp(frame, expected, sizeof(expected)) == 0 && duml_parse(frame, sizeof(frame), &parsed) &&
           parsed.sequence == 0x8092 && parsed.payload_length == sizeof(s_pair_request);
    // Independent on-air fixture: official remote 02/70 query, capture frame 5840.
    static const uint8_t captured_query[] = {
        0x55, 0x0e, 0x04, 0x66, 0x53, 0x01, 0x04, 0x00,
        0x20, 0x02, 0x70, 0x01, 0x02, 0xb1,
    };
    static const uint8_t query[] = {0x01};
    action2_status_t test = {0};
    uint8_t battery_fixture[22] = {0};
    battery_fixture[21] = 40;
    bool status_ok = record_status_known(0x01) && record_status_known(0x81) &&
        record_status_known(0xc1) && !record_status_known(0xff) &&
        action2_read_battery(&test, battery_fixture, sizeof(battery_fixture), 0) &&
        !action2_read_battery(&test, battery_fixture, 21, 0);
    battery_fixture[21] = 101;
    status_ok = status_ok && !action2_read_battery(&test, battery_fixture, sizeof(battery_fixture), 0);
    return pairing_ok && status_ok &&
        duml_build(frame, sizeof(frame), 0x53, 0x01, 0x0400,
                   0x20, 0x02, 0x70, query, sizeof(query)) == sizeof(captured_query) &&
        memcmp(frame, captured_query, sizeof(captured_query)) == 0 &&
        duml_parse(captured_query, sizeof(captured_query), &parsed) &&
        parsed.command_set == 0x02 && parsed.command_id == 0x70 &&
        parsed.payload_length == 1 && parsed.payload[0] == 0x01;
}

static void remember_profile(void)
{
    ble_diagnostics_t diagnostics;
    nvs_handle_t handle;
    ble_get_diagnostics(&diagnostics);

    uint8_t key[7];
    memcpy(key, s_ble_profile.remote_bda, 6);
    key[6] = diagnostics.address_type;
    if (!action2_peer_valid(key)) { s_profile_save_error = true; return; }
    portENTER_CRITICAL(&s_profiles_mux);
    action2_profiles_t next = s_profiles;
    bool same = s_remembered && !s_migrate && !s_profile_save_error &&
                !memcmp(s_mac, key, 6) && s_address_type == key[6];
    memcpy(s_mac, s_ble_profile.remote_bda, sizeof(s_mac));
    s_address_type = diagnostics.address_type;
    s_remembered = true;
    portEXIT_CRITICAL(&s_profiles_mux);
    if (same) return;
    ble_set_reconnect_target(key, key[6]);

    if (!action2_promote(&next, key) || nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        s_profile_save_error = true;
        ESP_LOGW(TAG, "Could not open Action 2 profile storage");
        return;
    }
    /* One NVS blob: an interrupted promotion must not truncate the old list. */
    esp_err_t result = nvs_set_blob(handle, "a2_list_v1", &next, sizeof(next));
    if (result == ESP_OK) result = nvs_commit(handle);
    nvs_close(handle);
    if (result == ESP_OK) {
        portENTER_CRITICAL(&s_profiles_mux);
        s_profiles = next;
        s_migrate = false;
        portEXIT_CRITICAL(&s_profiles_mux);
        ESP_LOGI(TAG, "Action 2 saved (%u/5)", next.count);
    }
    s_profile_save_error = result != ESP_OK;
    if (result != ESP_OK) {
        ESP_LOGW(TAG, "Could not save Action 2 profile: %s", esp_err_to_name(result));
    }
}

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

#ifdef QUADREC_SELECTED_LINK
/* The selected-link worker accepts one reply to the latest poll. A delayed
 * reply from before the shutter, even for this same camera, is not evidence. */
static void query_status(void)
{
    const uint8_t query = 1;
    uint16_t seq = (uint16_t)s_sequence++;
    s_expected_status = 0x10000u | seq;
    if (send_duml_with_sequence(1, seq, 0x20, 2, 0x70, &query, 1) != ESP_OK)
        s_expected_status = 0;
}
#endif

static action2_status_t read_status(void)
{
    portENTER_CRITICAL(&s_status_mux);
    action2_status_t copy = s_info;
    portEXIT_CRITICAL(&s_status_mux);
    return copy;
}

static void clear_status(void)
{
#ifdef QUADREC_SELECTED_LINK
    s_expected_status = 0;
    s_expected_pair = 0;
#endif
    portENTER_CRITICAL(&s_status_mux);
    s_info = (action2_status_t){0};
    portEXIT_CRITICAL(&s_status_mux);
    s_record_state_received = false;
    s_polled_status_raw = 0;
    s_saving = false;
    s_recording = false;
}

static bool standby(void)
{
    return recording_fresh() && !s_recording && !s_saving && !s_record_pending;
}

static bool storage_poll_allowed(void)
{
    return recording_fresh() && !s_saving && !s_record_pending;
}

/* During a mode transition only the recording worker owns 02/EB. The
 * heartbeat and the independent 02/70 truth source continue throughout. */
static bool poll_info(uint8_t id, bool before_start)
{
    static const uint8_t mode[] = {6, 0xff, 1, 1, 0, 0, 0, 0, 0, 1, 0, 7, 0};
    static const uint8_t format[] = {1};
    const uint8_t *payload = id == A2_MODE ? mode : id == A2_FORMAT ? format : NULL;
    size_t n = id == A2_MODE ? sizeof(mode) : id == A2_FORMAT ? sizeof(format) : 0;
    uint16_t seq = (uint16_t)s_sequence++;
    uint32_t now = now_ms();
    portENTER_CRITICAL(&s_status_mux);
    a2_query_t *q = action2_query(&s_info, id);
    bool send = q && (before_start || !s_preparing) && s_stage == DJI_ACTION2_READY;
    if (send) *q = (a2_query_t){.sequence = seq, .pending = true, .sent_ms = now};
    portEXIT_CRITICAL(&s_status_mux);
    if (!send) return false;
    if (send_duml_with_sequence(1, seq, 0x20, 2, id, payload, n) == ESP_OK) return true;
    /* A failed write is not a silent camera. Never use legacy fallback on it. */
    portENTER_CRITICAL(&s_status_mux);
    if (q->sequence == seq) q->pending = false;
    portEXIT_CRITICAL(&s_status_mux);
    return false;
}

static void read_info(const duml_frame_t *f)
{
    uint32_t now = now_ms();
    portENTER_CRITICAL(&s_status_mux);
    bool accepted = action2_read_reply(&s_info, f, now);
    portEXIT_CRITICAL(&s_status_mux);
    if (!accepted && s_polled_status_replies < 10) {
        ESP_LOGI(TAG, "Ignored 02/%02x seq=%04x len=%u result=%d",
                 f->command_id, f->sequence, (unsigned)f->payload_length,
                 f->payload_length ? f->payload[0] : -1);
    }
}

/* Emit a compact sample on change or every 30 s so USB diagnosis doesn't
 * depend on seeing the first notifications after connection. */
static void log_status(unsigned cycle)
{
    static uint8_t last_mode, last_res, last_fps, last_battery;
    static uint32_t last_space;
    action2_status_t info = read_status();
    if (cycle % 60 != 0 && last_mode == info.mode && last_res == info.resolution &&
        last_fps == info.fps && last_battery == info.battery && last_space == info.free_mb) return;
    last_mode = info.mode;
    last_res = info.resolution;
    last_fps = info.fps;
    last_battery = info.battery;
    last_space = info.free_mb;
    camera_snapshot_t v;
    bool bat = action2_snapshot(&info, now_ms(), storage_poll_allowed(), &v);
    ESP_LOGI(TAG, "A2 status=%02x mode=%s(%02x) format=%s(%02x/%02x) free=%ld/%ldMB remain=%lds",
             (unsigned)s_polled_status_raw, v.mode_valid ? v.mode : "--", info.mode,
             v.parameters_valid ? v.parameters : "--", info.resolution, info.fps,
             v.remain_capacity_valid ? (long)v.remain_capacity : -1L,
             v.total_capacity_valid ? (long)v.total_capacity : -1L,
             v.remain_time_valid ? (long)v.remain_time : -1L);
    if (bat) ESP_LOGI(TAG, "A2 battery=%u%% mv=%u temp_c10=%d raw_ma=%ld", v.battery,
                      v.battery_mv, v.battery_temp_c10, (long)v.battery_ma);
}

#ifndef QUADREC_SELECTED_LINK
static bool idle_peer(void)
{
    return s_stage == DJI_ACTION2_READY && s_record_state_received && s_polled_status_raw == 0x01 &&
           !s_recording && !s_saving && !s_record_pending && !s_preparing && !s_profile_busy;
}

/* A queued NO_RSP write does not prove the peer heard it. Require silence
 * through six 500 ms status polls and three heartbeat probes. Even a partial
 * notification restarts the window. Never probe with a shutter command. */
static bool recover_idle_link(unsigned *polls, TickType_t *observed)
{
    TickType_t received = s_rx_tick;
    if (received != *observed) {
        *observed = received;
        *polls = 0;
    }
    if (!s_idle_policy || !idle_peer() || !s_idle_policy(false)) {
        *polls = 0;
        return false;
    }
    if (*polls < 6) { ++*polls; return false; }
    TickType_t silent = xTaskGetTickCount() - received;
    if (silent < pdMS_TO_TICKS(3000)) return false;
    *polls = 0;
    /* Block new recording requests before the final checks. A reply arriving
     * during the durable STOP lookup must veto the close. */
    s_idle_closing = true;
    if (s_idle_policy(true) && idle_peer() && connect_logic_get_state() == BLE_CONNECTED &&
        received == s_rx_tick && connect_logic_ble_disconnect() == 0) {
        ESP_LOGW(TAG, "Idle link silent for %lu ticks, reconnecting", (unsigned long)silent);
        return true;
    }
    s_idle_closing = false;
    return false;
}
#endif

static void keepalive_task(void *argument)
{
    static const uint8_t keepalive[] = {1, 1};
    static const uint8_t battery_query[4] = {0};
    unsigned cycle = 0;
    uint32_t last_status = now_ms(), replies = s_polled_status_replies;
    bool recovering = false;
#ifndef QUADREC_SELECTED_LINK
    unsigned idle_polls = 0;
    TickType_t observed = s_rx_tick;
#endif
    (void)argument;

    while (s_stage == DJI_ACTION2_READY && connect_logic_get_state() == BLE_CONNECTED) {
        if (s_record_pending && (TickType_t)(xTaskGetTickCount() - s_record_command_tick) >= pdMS_TO_TICKS(3000)) {
            s_record_pending = false;
            s_last_result = -3;
            ESP_LOGW(TAG, "Record ACK timeout, no automatic retry");
        }
        if (replies != s_polled_status_replies) {
            replies = s_polled_status_replies;
            last_status = now_ms();
            recovering = false;
        }
#ifndef QUADREC_SELECTED_LINK
        if (recover_idle_link(&idle_polls, &observed)) break;
#endif
        /* A live BLE connection can outlast the DUML session. Re-authenticate
         * once, then fall back to the existing saved-target reconnect worker. */
        if (!s_record_pending && !s_preparing && now_ms() - last_status >= 15000) {
            if (!recovering) {
                recovering = true;
                ESP_LOGW(TAG, "No 02/70 response, restoring Action 2 session");
                send_duml(7, 0x40, 7, 0x45, s_pair_request, sizeof(s_pair_request));
            } else if (now_ms() - last_status >= 20000) {
                if (connect_logic_ble_disconnect() == 0) break;
                last_status = now_ms();
            }
        }
        if (cycle % 2 == 0) {
            send_duml(0xf0, 0x40, 0, 0x2b, keepalive, sizeof(keepalive));
            send_duml(0x28, 0, 0, 0, NULL, 0);
        }
#ifdef QUADREC_SELECTED_LINK
        query_status();
#else
        static const uint8_t status_query[] = {1};
        send_duml(1, 0x20, 2, 0x70, status_query, sizeof(status_query));
#endif
        if (cycle % 4 == 3) send_duml(5, 0x20, 0x0d, 2, battery_query, sizeof(battery_query));
        if (cycle % 4 == 0) poll_info(A2_MODE, false);
        if (cycle % 4 == 2 && read_status().mode == A2_VIDEO) poll_info(A2_FORMAT, false);
        if (cycle % 6 == 1 && storage_poll_allowed()) poll_info(A2_SPACE, false);
        log_status(cycle++);
        vTaskDelay(pdMS_TO_TICKS(500));
    }
#ifdef QUADREC_SELECTED_LINK
    s_keepalive_active = false;
#else
    s_keepalive_task = NULL;
#endif
    vTaskDelete(NULL);
}

static void pair_complete(void)
{
    if (s_stage == DJI_ACTION2_READY) return;
    s_ready_ms = now_ms();
    s_profile_busy = true;
    if (s_selected_session) s_record_state_received = false;
    s_stage = DJI_ACTION2_READY;
    if (!s_selected_session) remember_profile();
    s_profile_busy = false;
#ifdef QUADREC_SELECTED_LINK
    if (!atomic_exchange(&s_keepalive_active, true)) {
        TaskHandle_t handle;
        if (xTaskCreate(keepalive_task, "action2_keepalive", 4096, NULL, 4, &handle) != pdPASS) {
            s_keepalive_active = false;
            connect_logic_ble_disconnect();
        }
    }
#else
    if (s_keepalive_task == NULL) {
        if (xTaskCreate(keepalive_task, "action2_keepalive", 4096, NULL, 4, &s_keepalive_task) != pdPASS)
            connect_logic_ble_disconnect();
    }
#endif
}

static void disconnect_handler(void)
{
    if (s_stage == DJI_ACTION2_READY)
        s_protect_peer = s_recording || s_saving || s_record_pending || s_preparing ||
                         s_polled_status_raw == 0x41 || (s_record_target && !s_record_state_received);
    s_rx.used = 0;
    ESP_LOGI(TAG, "Session ended: heartbeat replies=%lu status replies=%lu",
             (unsigned long)s_official_heartbeat_replies, (unsigned long)s_polled_status_replies);
    s_stage = DJI_ACTION2_IDLE;
    s_record_pending = false;
    if (s_disconnect_callback != NULL) {
        s_disconnect_callback();
    }
}

/* 07/19 includes a variable two-letter field (e.g. US or TW). It does
 * not identify the sender. Keep the envelope and route checks intact. */
static bool action2_remote_reply(const uint8_t *p, size_t n)
{
    if (n != 5 || p[0] != 0 || p[1] != 0xff || p[4] != 0) return false;
    for (unsigned i = 2; i <= 3; ++i) {
        if (!(p[i] >= 'A' && p[i] <= 'Z') && !(p[i] >= 'a' && p[i] <= 'z')) return false;
    }
    return true;
}

static void handle_frame(duml_frame_t frame)
{
    const uint16_t cmd = duml_command(frame);
    const bool reply = frame.flags == 0xc0;
    const bool camera_reply = reply && frame.sender == 1 && frame.receiver == s_sender;
    if (reply && cmd == 0x0719 &&
        frame.sender == 0x07 && frame.receiver == 0x02 && s_identity_probe_waiting) {
        ESP_LOGI(TAG, "07/19 identity probe reply len=%u",
                 (unsigned)frame.payload_length);
        ESP_LOG_BUFFER_HEX_LEVEL(TAG, frame.payload, frame.payload_length, ESP_LOG_INFO);
        if (action2_remote_reply(frame.payload, frame.payload_length)) s_identity_probe_received = true;
    } else if (reply && cmd == 0x0d02 &&
               frame.sender == 0x05 && frame.receiver == s_sender) {
        uint32_t now = now_ms();
        portENTER_CRITICAL(&s_status_mux);
        action2_read_battery(&s_info, frame.payload, frame.payload_length, now);
        portEXIT_CRITICAL(&s_status_mux);
    } else if (camera_reply && frame.command_set == 2 &&
               (frame.command_id == A2_MODE || frame.command_id == A2_FORMAT || frame.command_id == A2_SPACE)) {
        read_info(&frame);
    } else if (reply && cmd == 0x0000 &&
               frame.payload_length >= 1 && frame.sender == 0x28 && frame.receiver == s_sender) {
        ++s_official_heartbeat_replies;
        if (s_official_heartbeat_replies == 1 || frame.payload[0] != 0) {
            ESP_LOGI(TAG, "Official heartbeat probe reply: result=0x%02x", frame.payload[0]);
        }
    } else if (camera_reply && cmd == 0x0270 && frame.payload_length >= 6 && frame.payload[0] == 0) {
#ifdef QUADREC_SELECTED_LINK
        unsigned expected = 0x10000u | frame.sequence;
        if (s_stage != DJI_ACTION2_READY ||
            !atomic_compare_exchange_strong(&s_expected_status, &expected, 0)) return;
#endif
        bool known = record_status_known(frame.payload[1]);
        if (known) {
            s_saving = frame.payload[1] == 0xc1;
            s_recording = frame.payload[1] == 0x81;
        }
        uint8_t previous = s_polled_status_raw;
        s_polled_status_raw = frame.payload[1];
        s_record_state_tick = xTaskGetTickCount();
        s_record_state_received = known;
        ++s_polled_status_replies;
        if (previous != frame.payload[1]) {
            portENTER_CRITICAL(&s_status_mux);
            s_info.has_space = s_info.space_query.pending = false;
            portEXIT_CRITICAL(&s_status_mux);
            ESP_LOGI(TAG, "02/70 raw status=%02x %02x %02x %02x %02x",
                     frame.payload[1], frame.payload[2], frame.payload[3],
                     frame.payload[4], frame.payload[5]);
        }
#ifdef QUADREC_SELECTED_LINK
        if (s_stage == DJI_ACTION2_READY && s_sample) s_sample(now_ms());
#endif
    } else if (reply && cmd == 0x0745 && frame.sender == 7 && frame.receiver == s_sender &&
               frame.payload_length >= 2 && frame.payload[0] == 0 && frame.payload[1] == 2 &&
               s_stage == DJI_ACTION2_WAITING_APPROVAL) {
        s_approval_requested = true;
        ESP_LOGI(TAG, "Confirm the new board identity on Action 2");
    } else if (frame.flags == 0x40 && cmd == 0x0746 &&
               frame.payload_length >= 1 && frame.payload[0] == 0x01) {
#ifdef QUADREC_SELECTED_LINK
        if (s_stage != DJI_ACTION2_WAITING_APPROVAL || frame.sender != 7 ||
            frame.receiver != s_sender || !s_expected_pair) return;
        if (send_duml_with_sequence(0x07, frame.sequence, 0xc0, 0x07, 0x46, frame.payload, 1) != ESP_OK) return;
        s_expected_pair = 0;
#else
        send_duml_with_sequence(0x07, frame.sequence, 0xc0, 0x07, 0x46, frame.payload, 1);
#endif
        ESP_LOGI(TAG, "Pairing approved and acknowledged");
        pair_complete();
    } else if (reply && cmd == 0x0745 &&
               frame.payload_length >= 2 && frame.payload[1] == 0x01) {
#ifdef QUADREC_SELECTED_LINK
        if (s_stage != DJI_ACTION2_WAITING_APPROVAL || frame.sender != 7 ||
            frame.receiver != s_sender || frame.payload[0] ||
            s_expected_pair != (0x10000u | frame.sequence)) return;
        s_expected_pair = 0;
#endif
        ESP_LOGI(TAG, "Previously paired session accepted");
        pair_complete();
    } else if (camera_reply && cmd == 0x0202 && frame.payload_length &&
               s_record_pending && frame.sequence == s_record_command_sequence) {
        s_last_result = frame.payload[0];
        /* ACK confirms the command, not the recording state. 02/70 supplies that. */
        if (frame.payload[0] == 0x00) s_record_state_received = false;
        s_record_pending = false;
        ESP_LOGI(TAG, "Record command ACK: target=%s result=0x%02x; awaiting camera status",
                 s_record_target ? "ON" : "OFF", frame.payload[0]);
    }
}

void dji_action2_init(dji_action2_disconnect_callback_t disconnect_callback)
{
    if (!duml_self_test()) {
        ESP_LOGE(TAG, "DUML codec self-test failed");
        abort();
    }
    ESP_LOGI(TAG, "DUML codec self-test passed");
    uint8_t mac[6];
    memcpy(s_pair_request, pair_fixture, sizeof(s_pair_request));
    s_identity_ready = esp_efuse_mac_get_default(mac) == ESP_OK &&
                       action2_device_id(mac, s_pair_request + 1);
    if (!s_identity_ready) ESP_LOGE(TAG, "Factory identity unavailable; Action 2 pairing disabled");
    s_disconnect_callback = disconnect_callback;
    dji_action2_reset();
}

void dji_action2_load_profile(void)
{
    action2_profiles_t list = {0};
    nvs_handle_t h;
    size_t size = sizeof(list);
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &h);
    if (err == ESP_OK) {
        err = nvs_get_blob(h, "a2_list_v1", &list, &size);
        nvs_close(h);
    }
    bool legacy = err == ESP_ERR_NVS_NOT_FOUND;
    if (legacy) {
        list = (action2_profiles_t){0};
        if (camera_profile_load(NVS_NAMESPACE, "a2_target", "a2_mac", "a2_type",
                                list.peer[0], &list.peer[0][6])) list.count = 1;
    }
    bool valid = (legacy || (err == ESP_OK && size == sizeof(list))) && action2_profiles_valid(&list);
    portENTER_CRITICAL(&s_profiles_mux);
    s_profiles = valid ? list : (action2_profiles_t){0};
    s_migrate = valid && legacy;
    s_profile_save_error = !valid && !legacy;
    s_remembered = valid;
    if (valid) {
        memcpy(s_mac, list.peer[0], 6);
        s_address_type = list.peer[0][6];
    }
    portEXIT_CRITICAL(&s_profiles_mux);
    if (valid) {
        ble_set_reconnect_target(s_mac, s_address_type);
        ESP_LOGI(TAG, "Remembered %02X:%02X:%02X:%02X:%02X:%02X type=%u",
                 s_mac[0], s_mac[1], s_mac[2], s_mac[3], s_mac[4], s_mac[5], s_address_type);
    }
}

bool dji_action2_get_profile(uint8_t address[ESP_BD_ADDR_LEN], uint8_t *address_type)
{
    portENTER_CRITICAL(&s_profiles_mux);
    bool found = s_remembered;
    if (found && address) memcpy(address, s_mac, sizeof(s_mac));
    if (found && address_type) *address_type = s_address_type;
    portEXIT_CRITICAL(&s_profiles_mux);
    return found;
}

bool dji_action2_alternate(unsigned index, uint8_t address[6], uint8_t *address_type)
{
    portENTER_CRITICAL(&s_profiles_mux);
    bool found = index && index < s_profiles.count && !s_profile_save_error;
    if (found) {
        memcpy(address, s_profiles.peer[index], 6);
        *address_type = s_profiles.peer[index][6];
    }
    portEXIT_CRITICAL(&s_profiles_mux);
    return found;
}

bool dji_action2_approval_requested(void) { return s_approval_requested && s_stage == DJI_ACTION2_WAITING_APPROVAL; }
bool dji_action2_peer_protected(void) { return s_protect_peer; }

void dji_action2_reset(void)
{
    s_rx.used = 0;
    s_stage = DJI_ACTION2_IDLE;
    s_recording = false;
    s_record_pending = false;
    s_record_target = false;
    s_last_result = 0;
    clear_status();
    s_sender = 0x02;
    s_probe_count = 0;
    s_ready_ms = 0;
    s_identity_probe_waiting = false;
    s_identity_probe_received = false;
}

void dji_action2_detach(void)
{
    ble_set_notify_callback(NULL);
    ble_set_state_callback(NULL);
    s_stage = DJI_ACTION2_IDLE;
    s_record_pending = false;
}

esp_err_t dji_action2_trigger_pairing(void)
{
    if (!s_identity_ready) return ESP_ERR_INVALID_STATE;
    s_approval_requested = false;
    static const uint8_t trigger[] = {0x01, 0x00};
    static const uint8_t session_wake[] = {0x04, 0x00};

    if (connect_logic_get_state() != BLE_CONNECTED ||
        s_ble_profile.notify_char_handle == 0 || s_ble_profile.write_char_handle == 0) {
        s_last_result = -1;
        s_stage = DJI_ACTION2_REJECTED;
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t result = ble_write_with_response(s_ble_profile.conn_id,
                                                s_ble_profile.notify_char_handle,
                                                trigger, sizeof(trigger));
    vTaskDelay(pdMS_TO_TICKS(200));
    if (result == ESP_OK) {
        // Official capture starts with 02 -> 07, flags 40, 07/19, empty payload.
        // Unknown or missing replies retain sender 02.
        s_sender = 0x02;
        s_identity_probe_received = false;
        s_identity_probe_waiting = true;
        // Retry only the read-only identity query. A late valid response to
        // either request is useful until the pairing sender is committed.
        for (unsigned attempt = 1; attempt <= 2 && !s_identity_probe_received &&
             connect_logic_get_state() == BLE_CONNECTED; ++attempt) {
            s_probe_count = attempt;
            esp_err_t probe_result = send_duml(0x07, 0x40, 0x07, 0x19, NULL, 0);
            for (unsigned ms = 0; !s_identity_probe_received && ms < (probe_result == ESP_OK ? 2000U : 100U) &&
                 connect_logic_get_state() == BLE_CONNECTED; ms += 20)
                vTaskDelay(pdMS_TO_TICKS(20));
        }
        s_identity_probe_waiting = false;
        if (connect_logic_get_state() != BLE_CONNECTED) return ESP_ERR_INVALID_STATE;
        if (s_identity_probe_received) s_sender = 0x53;
        ESP_LOGI(TAG, "Pairing with sender=0x%02x (board ID ending %.4s)", s_sender, (char *)s_pair_request + 12);
    }
    if (result == ESP_OK) {
        result = send_duml(0xf0, 0x40, 0x00, 0x2b, session_wake, sizeof(session_wake));
    }
    vTaskDelay(pdMS_TO_TICKS(120));
    if (result == ESP_OK) {
#ifdef QUADREC_SELECTED_LINK
        uint16_t seq = (uint16_t)s_sequence++;
        s_expected_pair = 0x10000u | seq;
        s_stage = DJI_ACTION2_WAITING_APPROVAL;
        result = send_duml_with_sequence(0x07, seq, 0x40, 0x07, 0x45, s_pair_request, sizeof(s_pair_request));
#else
        s_stage = DJI_ACTION2_WAITING_APPROVAL;
        result = send_duml(0x07, 0x40, 0x07, 0x45, s_pair_request, sizeof(s_pair_request));
#endif
    }
    if (result != ESP_OK) s_stage = DJI_ACTION2_REJECTED;
    ESP_LOGI(TAG, "Session pairing request: %s", esp_err_to_name(result));
    return result;
}

static esp_err_t begin_session(bool selected)
{
#ifndef QUADREC_SELECTED_LINK
    s_idle_closing = false;
#endif
    s_ready_ms = 0;
    s_probe_count = 0;
    s_selected_session = selected;
    clear_status();
    s_official_heartbeat_replies = 0;
    s_polled_status_replies = 0;
    s_polled_status_raw = 0;
    s_stage = DJI_ACTION2_SESSION_SETUP;
    s_record_pending = false;
    ble_set_notify_callback(notification_handler);
    ble_set_state_callback(disconnect_handler);

    /* These reads only produce debug dumps. Keep all subscriptions and the
     * identity handshake, but don't queue debug reads on an automatic resume. */
#ifdef QUADREC_SELECTED_LINK
    const bool debug_reads = true;
#else
    ble_diagnostics_t remote;
    ble_get_diagnostics(&remote);
    portENTER_CRITICAL(&s_profiles_mux);
    const bool debug_reads = selected || !s_remembered || remote.address_type != s_address_type ||
                             memcmp(s_mac, s_ble_profile.remote_bda, sizeof(s_mac));
    portEXIT_CRITICAL(&s_profiles_mux);
#endif
    if (s_ble_profile.read_char_handle != 0) {
        ble_register_notify(s_ble_profile.conn_id, s_ble_profile.read_char_handle);
        if (debug_reads) ble_read(s_ble_profile.conn_id, s_ble_profile.read_char_handle);
    }
    if (debug_reads) ble_read(s_ble_profile.conn_id, s_ble_profile.notify_char_handle);
    ble_register_notify(s_ble_profile.conn_id, s_ble_profile.write_char_handle);
    if (debug_reads) ble_read(s_ble_profile.conn_id, s_ble_profile.write_char_handle);
    return dji_action2_trigger_pairing();
}

esp_err_t dji_action2_begin_session(void) { return begin_session(false); }
esp_err_t dji_action2_begin_selected(void) { return begin_session(true); }

bool dji_action2_confirm_selected(void)
{
    if (!s_selected_session || s_stage != DJI_ACTION2_READY || !recording_fresh()) return false;
    remember_profile();
    return true;
}

static bool refresh_mode(uint8_t *mode)
{
    if (!poll_info(A2_MODE, true)) return false;
    for (unsigned i = 0; i < 20 && s_stage == DJI_ACTION2_READY; ++i) {
        vTaskDelay(pdMS_TO_TICKS(25));
        action2_status_t info = read_status();
        if (!info.mode_query.pending) {
            if (!info.mode_query.answered) return false;
            *mode = info.mode;
            return true;
        }
    }
    return false;
}

static bool prepare_video(bool auto_video)
{
    uint8_t mode;
    if (!refresh_mode(&mode)) {
        /* Older firmware may only implement 02/70. Never override a previously
         * observed mode or attempt a mode write on an unconfirmed reply. */
        action2_status_t info = read_status();
        return !info.has_mode && info.mode_query.pending && !auto_video && standby();
    }
    if (mode == A2_VIDEO) return standby();
    if (mode != A2_PHOTO || !auto_video || !standby()) return false;
    const uint8_t video = A2_VIDEO;
    unsigned before = s_polled_status_replies;
    if (send_duml(1, 0x40, 2, 0xe1, &video, 1) != ESP_OK) return false;
    /* Write once. Only proceed after BOTH new video mode and idle status. */
    for (unsigned i = 0; i < 4 && s_stage == DJI_ACTION2_READY; ++i) {
        vTaskDelay(pdMS_TO_TICKS(250));
        if (refresh_mode(&mode) && mode == A2_VIDEO && before != s_polled_status_replies)
            return standby();
    }
    return false;
}

static bool storage_ok(void)
{
    action2_status_t info = read_status();
    camera_snapshot_t snapshot;
    action2_snapshot(&info, now_ms(), true, &snapshot);
    return !camera_start_blocked(CAMERA_PROTOCOL_DJI_ACTION2, &snapshot);
}

static bool check_start_storage(void)
{
    /* The mode readback may have invalidated 02/71. Check the active medium
     * after switching. A silent legacy camera may only implement 02/70. */
    if (!standby() || !poll_info(A2_SPACE, true)) return false;
    for (unsigned i = 0; i < 20 && standby(); ++i) {
        action2_status_t info = read_status();
        if (!info.space_query.pending) return info.space_query.answered && storage_ok();
        vTaskDelay(pdMS_TO_TICKS(25));
    }
    action2_status_t info = read_status();
    return standby() && (info.space_query.answered || (!info.space_supported && info.space_query.pending))
        && storage_ok();
}

esp_err_t dji_action2_set_recording(bool start, bool auto_video)
{
    if (s_record_pending || !recording_fresh() || s_saving || s_preparing) {
        s_last_result = -1;
        return ESP_ERR_INVALID_STATE;
    }
    if (s_recording == start) return ESP_OK;
    if (start) {
        s_preparing = true;
        bool ready = storage_ok() && prepare_video(auto_video) && check_start_storage();
        s_preparing = false;
        if (!ready || !standby()) {
            s_last_result = -1;
            return ESP_ERR_INVALID_STATE;
        }
    }
    uint8_t payload = start ? 0x01 : 0x00;
    s_record_target = start;
    s_record_command_sequence = (uint16_t)s_sequence++;
    s_record_command_tick = xTaskGetTickCount();
    s_record_pending = true;
#ifdef QUADREC_SELECTED_LINK
    s_expected_status = 0;
#endif
    s_record_state_received = false;
    s_last_result = 0;
    esp_err_t result = send_duml_with_sequence(0x01, s_record_command_sequence,
                                              0x40, 0x02, 0x02, &payload, sizeof(payload));
    if (result != ESP_OK) {
        s_record_pending = false;
        s_last_result = -2;
    }
    ESP_LOGI(TAG, "Record %s: %s", start ? "START" : "STOP", esp_err_to_name(result));
    return result;
}

bool dji_action2_is_ready(void)
{
    return s_stage == DJI_ACTION2_READY;
}

void dji_action2_get_state(dji_action2_state_t *state)
{
    if (!state) return;
    ble_diagnostics_t diagnostics;
    ble_get_diagnostics(&diagnostics);
    *state = (dji_action2_state_t) {
        .link = {.sender = s_stage == DJI_ACTION2_READY ? s_sender : 0, .probes = s_probe_count,
                 .ready_ms = s_ready_ms, .status_count = s_polled_status_replies},
        .stage = s_stage,
        .recording = s_recording,
        .recording_valid = recording_fresh(),
        .saving = s_saving,
        .command_pending = s_record_pending || s_preparing || s_profile_busy,
        .profile_save_error = s_profile_save_error,
        .last_command_result = s_last_result,
        .rssi = diagnostics.rssi,
    };
    if (state->stage == DJI_ACTION2_READY) {
        action2_status_t info = read_status();
        state->battery_valid = action2_snapshot(&info, now_ms(), storage_poll_allowed(), &state->snapshot);
        state->snapshot.starting = s_polled_status_raw == 0x41 &&
            (TickType_t)(xTaskGetTickCount() - s_record_state_tick) < pdMS_TO_TICKS(5000);
    }
    portENTER_CRITICAL(&s_profiles_mux);
    state->link.saved_count = s_profiles.count;
    for (unsigned i = 0; i < s_profiles.count; ++i) {
        const uint8_t *p = s_profiles.peer[i];
        state->link.saved_suffix[i] = ((uint32_t)p[3] << 16) | ((uint32_t)p[4] << 8) | p[5];
    }
    portEXIT_CRITICAL(&s_profiles_mux);
    if (s_identity_ready)
        for (unsigned i = 12; i <= 15; ++i)
            state->link.board_suffix = state->link.board_suffix * 10 + (s_pair_request[i] - '0');
}
