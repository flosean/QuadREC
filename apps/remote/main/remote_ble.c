#include "remote_ble.h"
#include "remote_gopro.h"
#ifndef RR_REMOTE_TRANSPORT_TEST
#include "board.h"
#include "ble.h"
#include "connect_logic.h"
#include "camera_picker.h"
#include "dji_action2.h"
#include "nano_session.h"
#include "dji_rs_sdk.h"
#include "data.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_heap_caps.h"
#include "esp_gap_ble_api.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#endif
#include <stdatomic.h>
#include <string.h>

#define TAG "remote_ble"
enum { EVENT_CAPACITY = 12 };
typedef enum { DISCOVERY, PAIR_CODE, SAMPLE, SENT, CLOSED } event_kind_t;
typedef struct {
    event_kind_t kind;
    remote_link_t link;
    uint32_t ms, scan_id, sequence;
    bool ok, requested, pair_rejected;
    union {
        remote_scan_t scan;
        camera_controller_state_t camera;
        remote_ticket_t ticket;
    };
} event_t;

static QueueHandle_t jobs, events;
static atomic_bool available, overflow, gopro_ready;
static atomic_bool rs_ready, rs_waiting;
static bool rs_rejected;
/* Written by the worker only between BLE sessions. It stays immutable until
 * DISCONNECT, the last callback and the keepalive worker have all drained. */
static remote_link_t active;
static uint16_t connection;
static uint32_t consumed;
static nano_session_t nano_link;
static uint32_t nano_step_ms;

static bool gopro(void) { return active.peer.protocol == CAMERA_PROTOCOL_GOPRO; }
static bool nano(void) { return active.peer.protocol == CAMERA_PROTOCOL_DJI_NANO; }
static bool rsdk(void) { return active.peer.protocol == CAMERA_PROTOCOL_DJI_RSDK; }

static bool same_device(void)
{
    if (!s_ble_profile.connection_status.is_connected || s_ble_profile.conn_id != connection ||
        memcmp(active.peer.address, s_ble_profile.remote_bda, ESP_BD_ADDR_LEN)) return false;
    ble_diagnostics_t d;
    ble_get_diagnostics(&d);
    return d.address_type == active.peer.type && (gopro() || d.target_service_found);
}

/* Bluetooth task: copy only. No NVS, display, retries or waits here. */
static void sample(uint32_t ms)
{
    static uint32_t sequence;
    if (active.peer.protocol != CAMERA_PROTOCOL_DJI_ACTION2 || !same_device()) return;
    dji_action2_state_t status;
    dji_action2_get_state(&status);
    if (status.stage != DJI_ACTION2_READY) return;
    event_t event = {.kind = SAMPLE, .link = active, .ms = ms, .sequence = ++sequence, .camera = {
        .protocol = CAMERA_PROTOCOL_DJI_ACTION2, .phase = CAMERA_PHASE_READY,
        .link_connected = true, .recording = status.recording, .recording_valid = status.recording_valid,
        .saving = status.saving, .command_pending = status.command_pending,
        .last_command_result = status.last_command_result, .battery_valid = status.battery_valid,
        .rssi = status.rssi, .snapshot = status.snapshot,
    }};
    if (xQueueSend(events, &event, 0) != pdPASS) overflow = true;
}

static void nano_sample(uint32_t ms)
{
    static uint32_t sequence;
    if (!nano() || !same_device()) return;
    event_t event = {.kind = SAMPLE, .link = active, .ms = ms, .sequence = ++sequence};
    dji_nano_get_state(&event.camera);
    if (xQueueSend(events, &event, 0) != pdPASS) overflow = true;
}

static void rs_sample(const camera_snapshot_t *fresh)
{
    static uint32_t sequence;
    if (!rs_ready || !rsdk() || !same_device()) return;
    if (connect_logic_get_state() != PROTOCOL_CONNECTED) {
        /* The SDK enters BLE_DISCONNECTING before the last notification.
         * Do not hand off if the shutter changed or the report is ambiguous. */
        if (!fresh->valid || fresh->recording || (!fresh->recording_valid && !fresh->photo_mode))
            overflow = true;
        return;
    }
    event_t event = {.kind = SAMPLE, .link = active, .ms = board_millis(), .sequence = ++sequence};
    camera_controller_state_t *c = &event.camera;
    c->snapshot = *fresh;
    if (!c->snapshot.valid) return;
    c->protocol = CAMERA_PROTOCOL_DJI_RSDK;
    c->link_connected = true;
    c->phase = CAMERA_PHASE_READY;
    c->recording_valid = c->snapshot.recording_valid;
    c->recording = c->recording_valid && c->snapshot.recording;
    c->battery_valid = c->snapshot.battery <= 100;
    if (xQueueSend(events, &event, 0) != pdPASS) overflow = true;
}

static bool begin_rs(bool remembered)
{
    dji_rs_sdk_reset();
    ble_set_notify_callback(receive_camera_notify_handler);
    uint16_t code = remembered ? 0 : (uint16_t)(1000 + esp_random() % 9000);
    if (!remembered) {
        event_t e = {.kind = PAIR_CODE, .link = active, .camera = {.pairing_code = code}};
        if (xQueueSend(events, &e, 0) != pdPASS) return false;
    }
    rs_waiting = true;
    dji_rs_sdk_connect_result_t result = ble_selected_cancelled()
        ? DJI_RSDK_CONNECT_FAILED : dji_rs_sdk_connect(code, remembered);
    rs_rejected = result == DJI_RSDK_CONNECT_REJECTED;
    bool ok = result == DJI_RSDK_CONNECT_READY;
    rs_waiting = false;
    /* Never admit status received before approval, version check and
     * subscription have succeeded. A new periodic push must follow. */
    if (ok) dji_rs_sdk_reset(); /* Drop pre-approval 360 text as well. */
    rs_ready = ok && !ble_selected_cancelled() && same_device();
    return rs_ready;
}

#ifndef RR_REMOTE_TRANSPORT_TEST
/* Pairing identity belongs to this controller. Never read or overwrite
 * Flight's target. Preserve a malformed or unreadable ID for recovery. */
static bool nano_identity(uint8_t id[16])
{
    nvs_handle_t ns;
    if (nvs_open("remote_nano", NVS_READWRITE, &ns) != ESP_OK) return false;
    size_t size = 16;
    esp_err_t result = nvs_get_blob(ns, "id", id, &size);
    if (result == ESP_ERR_NVS_NOT_FOUND) {
        esp_fill_random(id, 16);
        result = nvs_set_blob(ns, "id", id, 16);
        if (result == ESP_OK) result = nvs_commit(ns);
    } else if (result == ESP_OK && size != 16) result = ESP_ERR_INVALID_SIZE;
    nvs_close(ns);
    return result == ESP_OK;
}
#endif

static bool begin_nano(void)
{
    uint8_t id[16];
    if (!nano_identity(id)) return false;
    nano_session_reset(CAMERA_PHASE_INITIALIZING, false);
    if (!nano_session_begin(&nano_link, id, false)) return false;
    nano_step_ms = board_millis();
    event_t event = {.kind = PAIR_CODE, .link = active};
    dji_nano_get_state(&event.camera);
    return xQueueSend(events, &event, 0) == pdPASS;
}

static bool service_nano(void)
{
    uint32_t now = board_millis();
    if (ble_selected_cancelled() || now - nano_step_ms < 120) return true;
    nano_step_ms = now;
    camera_phase_t phase = nano_session_check(&nano_link);
    return phase != CAMERA_PHASE_RECONNECTING && phase != CAMERA_PHASE_PAIR_REJECTED &&
           phase != CAMERA_PHASE_SUBSCRIBE_FAILED && nano_session_service(&nano_link);
}

static void scan(uint32_t id)
{
    event_t event = {.kind = DISCOVERY, .scan_id = id};
    if (picker_begin(board_millis())) {
        picker_snapshot_t snapshot;
        do {
            picker_snapshot(&snapshot, board_millis());
            if (snapshot.phase != PICK_SCANNING && snapshot.phase != PICK_WAITING) break;
            vTaskDelay(pdMS_TO_TICKS(40));
        } while (true);
        if (snapshot.phase == PICK_READY) {
            /* Generic DJI results need an explicit family selection.
             * Only the selected decoder may admit a fresh status. */
            event.ok = true;
            event.scan.dji_candidates = true;
            for (unsigned i = 0; i < snapshot.count && i < 8; ++i) {
                const picker_peer_t *p = &snapshot.peers[i];
                remote_peer_t *peer = &event.scan.peers[event.scan.count++];
                peer->protocol = p->kind == PICK_GOPRO ? CAMERA_PROTOCOL_GOPRO :
                                 p->kind == PICK_NANO ? CAMERA_PROTOCOL_DJI_NANO : CAMERA_PROTOCOL_DJI_ACTION2;
                memcpy(peer->address, p->key, 6);
                peer->type = p->key[6];
                event.scan.rssi[i] = (int8_t)p->rssi;
            }
        }
        picker_cancel();
    }
    xQueueSend(events, &event, portMAX_DELAY);
}

static bool poll_gopro(bool final)
{
    static uint32_t sequence;
    event_t event = {.kind = SAMPLE, .link = active};
    int result = remote_gopro_poll(&event.camera, final);
    if (result <= 0) return !final && !result;
    event.ms = board_millis();
    event.sequence = ++sequence;
    if (xQueueSend(events, &event, 0) != pdPASS) overflow = true;
    return !overflow;
}

static void close_camera(bool requested)
{
    /* Keep the observer installed through the final incoming notification.
     * Never release this target just because a timeout expired. */
    gopro_ready = false;
    ble_selected_cancel(true);
    uint32_t retry = board_millis() - 2000;
    while (!ble_selected_idle() || !dji_action2_idle()) {
        if (board_millis() - retry >= 2000) {
            retry = board_millis();
            if (gopro() && s_ble_profile.connection_status.is_connected) ble_disconnect();
            else if (s_ble_profile.connection_status.is_connected) connect_logic_ble_disconnect();
            else ble_cancel_pending_connect();
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (gopro()) remote_gopro_retire();
    else if (rsdk()) {
        rs_ready = false;
        ble_set_notify_callback(NULL);
        ble_set_state_callback(NULL);
        data_disconnected();
        dji_rs_sdk_reset();
        ble_select_rs(false);
    }
    else if (nano()) {
        ble_set_notify_callback(NULL);
        ble_set_state_callback(NULL);
        nano_session_reset(CAMERA_PHASE_RECONNECTING, false);
        ble_select_nano(false);
    }
    else {
        dji_action2_detach();
        dji_action2_reset();
    }
    picker_link_end();
    event_t evt = {.kind = CLOSED, .link = active, .requested = requested, .pair_rejected = rs_rejected,
                   .ok = !atomic_exchange(&overflow, false)};
    active = (remote_link_t){0};
    xQueueSend(events, &evt, portMAX_DELAY);
#ifndef RR_REMOTE_TRANSPORT_TEST
    nvs_stats_t stats;
    int free_entries = nvs_get_stats(NULL, &stats) == ESP_OK ? (int)stats.available_entries : -1;
    ESP_LOGI(TAG, "LINK_CLOSED g=%lu ms=%lu clean=%u tasks=%u heap=%u low=%u stack=%u nvs=%d bonds=%d",
             (unsigned long)evt.link.generation, (unsigned long)board_millis(), (unsigned)evt.ok,
             (unsigned)uxTaskGetNumberOfTasks(), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)uxTaskGetStackHighWaterMark(NULL), free_entries, esp_ble_get_bond_device_num());
#endif
}

static void open_camera(remote_link_t link, bool remembered)
{
    if ((link.peer.protocol != CAMERA_PROTOCOL_DJI_ACTION2 && link.peer.protocol != CAMERA_PROTOCOL_GOPRO &&
         link.peer.protocol != CAMERA_PROTOCOL_DJI_NANO && link.peer.protocol != CAMERA_PROTOCOL_DJI_RSDK) ||
        !ble_selected_idle() ||
        picker_link_begin(false, NULL) != PICK_NORMAL) {
        event_t evt = {.kind = CLOSED, .link = link, .ok = true};
        xQueueSend(events, &evt, portMAX_DELAY);
        return;
    }
    active = link;
    rs_rejected = false;
    consumed = 0;
    dji_action2_reset();
    ble_select_nano(nano());
    ble_select_rs(rsdk());
    ble_set_reconnect_target(link.peer.address, link.peer.type);
    ESP_LOGI(TAG, "LINK_OPEN g=%lu ms=%lu protocol=%u", (unsigned long)link.generation,
             (unsigned long)board_millis(), (unsigned)link.peer.protocol);
    if (gopro()) {
        if (remote_gopro_open(link.peer)) {
            connection = s_ble_profile.conn_id;
            if (same_device() && !ble_selected_cancelled()) {
                gopro_ready = true;
                return;
            }
        }
    } else if (!ble_selected_cancelled() && connect_logic_ble_connect(true) == 0) {
        connection = s_ble_profile.conn_id;
        if (same_device() && !ble_selected_cancelled() &&
            (rsdk() ? begin_rs(remembered) : nano() ? begin_nano() : dji_action2_begin_selected() == ESP_OK))
            return;
    }
    close_camera(false);
}

static bool link_ready(void)
{
    if (gopro()) return gopro_ready;
    if (rsdk()) return rs_ready && connect_logic_get_state() == PROTOCOL_CONNECTED;
    return connect_logic_get_state() == BLE_CONNECTED;
}

static void record(const remote_job_t *job)
{
    uint32_t dispatch = board_millis();
    event_t event = {.kind = SENT, .link = job->link, .ticket = job->ticket};
    if (!overflow && !ble_selected_cancelled() && remote_same_link(active, job->link) &&
        same_device() && link_ready() &&
        remote_take_ticket(active, job->ticket, &consumed, dispatch)) {
        if (gopro()) {
            int result = remote_gopro_record(job->ticket);
            event.ok = result > 0;
            if (result < 0) overflow = true; /* Uncertain. Retire, never repeat. */
        } else if (rsdk()) {
            int result = dji_rs_sdk_submit(job->ticket.start);
            event.ok = result == 0;
            if (result == -2) overflow = true;
        } else if (nano()) {
            event.ok = nano_session_shutter(job->ticket.start, job->ticket.created_ms) == ESP_OK;
        } else {
            event.ok = dji_action2_set_recording(job->ticket.start, job->auto_video) == ESP_OK;
        }
    }
    event.ms = board_millis();
    ESP_LOGI(TAG, "REC_JOB g=%lu id=%lu dispatch=%lu returned=%lu ok=%u",
             (unsigned long)job->link.generation, (unsigned long)job->ticket.id,
             (unsigned long)dispatch, (unsigned long)event.ms, (unsigned)event.ok);
    xQueueSend(events, &event, portMAX_DELAY);
}

static void worker(void *arg)
{
    (void)arg;
    for (;;) {
        remote_job_t job;
        if (xQueueReceive(jobs, &job, pdMS_TO_TICKS(25)) == pdPASS) {
            switch (job.type) {
            case JOB_SCAN: if (!active.generation) scan(job.scan_id); break;
            case JOB_CONNECT: if (!active.generation) open_camera(job.link, job.remembered); break;
            case JOB_CLOSE:
                if (remote_same_link(active, job.link)) {
                    /* Recheck the camera shutter immediately before a manual
                     * switch. A lost final query blocks automatic handover. */
                    if (gopro_ready && !poll_gopro(true)) overflow = true;
                    close_camera(true);
                }
                break;
            case JOB_RECORD: record(&job); break;
            default: break;
            }
        }
        if (!active.generation) continue;
        bool live = !overflow && same_device();
        if (live && gopro()) live = poll_gopro(false);
        else if (live) live = link_ready() && (!nano() || service_nano());
        if (!live) close_camera(false);
    }
}

bool remote_ble_init(void)
{
    jobs = xQueueCreate(5, sizeof(remote_job_t));
    events = xQueueCreate(EVENT_CAPACITY, sizeof(event_t));
    if (!jobs || !events || connect_logic_ble_init() != 0) return false;
    uint32_t start = board_millis();
    while (!ble_client_registered() && board_millis() - start < 3000) vTaskDelay(pdMS_TO_TICKS(10));
    if (!ble_client_registered() || !remote_gopro_init() || dji_rs_sdk_init() != ESP_OK) return false;
    dji_rs_sdk_observe(rs_sample);
    dji_action2_init(receive_camera_disconnect_handler);
    dji_action2_observe(sample);
    nano_session_observe(nano_sample);
    available = xTaskCreate(worker, "remote_ble", 8192, NULL, 4, NULL) == pdPASS;
    return available;
}

bool remote_ble_submit(const remote_job_t *job)
{
    if (!available || job->type == JOB_SET) return false;
    if (job->type == JOB_CONNECT) ble_selected_cancel(false);
    if (xQueueSend(jobs, job, 0) != pdPASS) return false;
    if (job->type == JOB_CLOSE && !gopro_ready) {
        ble_selected_cancel(true);
        if (rs_waiting) data_disconnected();
    }
    return true;
}

void remote_ble_poll(remote_app_t *app)
{
    if (!available) return;
    event_t event;
    for (unsigned i = 0; i < EVENT_CAPACITY && xQueueReceive(events, &event, 0) == pdPASS; ++i) {
        uint32_t now = board_millis();
        switch (event.kind) {
        case DISCOVERY:
            remote_discovered(app, event.scan_id, event.ok ? &event.scan : NULL, now);
            break;
        case PAIR_CODE:
            if (app->page == PAGE_PAIR && remote_same_link(app->session.link, event.link))
                app->session.state.pairing_code = event.camera.pairing_code;
            break;
        case SAMPLE: {
            bool verifying = !app->verified, pending = app->session.feedback.pending;
            remote_camera(app, event.link, &event.camera, (remote_stamp_t){event.ms, event.sequence}, now);
            if (!remote_same_link(app->session.link, event.link)) break;
            if (verifying && app->verified)
                ESP_LOGI(TAG, "LINK_READY g=%lu ms=%lu", (unsigned long)event.link.generation, (unsigned long)now);
            if (pending && !app->session.feedback.pending && app->session.feedback.result == CAMERA_RECORD_OK)
                ESP_LOGI(TAG, "REC_STATE g=%lu id=%lu confirmed=%lu", (unsigned long)event.link.generation,
                         (unsigned long)app->session.request, (unsigned long)event.ms);
            break;
        }
        case SENT:
            remote_accepted(app, event.ticket, event.ok, event.ms);
            break;
        case CLOSED:
            if (remote_same_link(app->session.link, event.link) && app->session.connected)
                app->pair_rejected = event.pair_rejected;
            /* A poll can fail before the worker reads JOB_CLOSE while the UI
             * is already draining. Do not mistake that drop for a handover. */
            if (remote_same_link(app->session.link, event.link) &&
                (!event.ok || (app->verified && app->session.draining && !event.requested)))
                app->session.uncertain = true;
            remote_lost(app, event.link, now);
            break;
        }
    }
}
