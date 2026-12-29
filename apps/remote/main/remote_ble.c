#include "remote_ble.h"
#include "remote_gopro.h"
#ifndef RR_REMOTE_TRANSPORT_TEST
#include "board.h"
#include "ble.h"
#include "connect_logic.h"
#include "camera_picker.h"
#include "dji_action2.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#endif
#include <stdatomic.h>
#include <string.h>

#define TAG "remote_ble"
enum { EVENT_CAPACITY = 12 };
typedef enum { DISCOVERY, SAMPLE, SENT, CLOSED } event_kind_t;
typedef struct {
    event_kind_t kind;
    remote_link_t link;
    uint32_t ms, scan_id, sequence;
    bool ok, requested;
    union {
        remote_scan_t scan;
        camera_controller_state_t camera;
        remote_ticket_t ticket;
    };
} event_t;

static QueueHandle_t jobs, events;
static atomic_bool available, overflow, gopro_ready;
/* Written by the worker only between BLE sessions. It stays immutable until
 * DISCONNECT, the last callback and the keepalive worker have all drained. */
static remote_link_t active;
static uint16_t connection;
static uint32_t consumed;

static bool gopro(void) { return active.peer.protocol == CAMERA_PROTOCOL_GOPRO; }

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
    if (gopro() || !same_device()) return;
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
            /* DJI manufacturer data alone does not identify an Action 2.
             * The list says DJI. Approval + a fresh 02/70 is required. */
            event.ok = true;
            event.scan.dji_candidates = true;
            for (unsigned i = 0; i < snapshot.count && i < 8; ++i) {
                const picker_peer_t *p = &snapshot.peers[i];
                remote_peer_t *peer = &event.scan.peers[event.scan.count++];
                peer->protocol = p->kind == PICK_GOPRO ? CAMERA_PROTOCOL_GOPRO : CAMERA_PROTOCOL_DJI_ACTION2;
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
    else {
        dji_action2_detach();
        dji_action2_reset();
    }
    picker_link_end();
    event_t evt = {.kind = CLOSED, .link = active, .requested = requested,
                   .ok = !atomic_exchange(&overflow, false)};
    active = (remote_link_t){0};
    xQueueSend(events, &evt, portMAX_DELAY);
    ESP_LOGI(TAG, "Closed generation %lu, stack remaining %u B", (unsigned long)evt.link.generation,
             (unsigned)uxTaskGetStackHighWaterMark(NULL));
}

static void open_camera(remote_link_t link)
{
    if ((link.peer.protocol != CAMERA_PROTOCOL_DJI_ACTION2 && link.peer.protocol != CAMERA_PROTOCOL_GOPRO) ||
        !ble_selected_idle() ||
        picker_link_begin(false, NULL) != PICK_NORMAL) {
        event_t evt = {.kind = CLOSED, .link = link, .ok = true};
        xQueueSend(events, &evt, portMAX_DELAY);
        return;
    }
    active = link;
    consumed = 0;
    dji_action2_reset();
    ble_set_reconnect_target(link.peer.address, link.peer.type);
    ESP_LOGI(TAG, "Opening selected device, generation %lu", (unsigned long)link.generation);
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
        if (same_device() && !ble_selected_cancelled() && dji_action2_begin_selected() == ESP_OK) return;
    }
    close_camera(false);
}

static void record(const remote_job_t *job)
{
    event_t event = {.kind = SENT, .link = job->link, .ticket = job->ticket};
    if (!overflow && !ble_selected_cancelled() && remote_same_link(active, job->link) &&
        same_device() && (gopro() ? gopro_ready : connect_logic_get_state() == BLE_CONNECTED) &&
        remote_take_ticket(active, job->ticket, &consumed, board_millis())) {
        if (gopro()) {
            int result = remote_gopro_record(job->ticket);
            event.ok = result > 0;
            if (result < 0) overflow = true; /* Uncertain. Retire, never repeat. */
        } else {
            event.ok = dji_action2_set_recording(job->ticket.start, job->auto_video) == ESP_OK;
        }
    }
    event.ms = board_millis();
    ESP_LOGI(TAG, "Request %lu submitted=%d after %lu ms", (unsigned long)job->ticket.id, event.ok,
             (unsigned long)(event.ms - job->ticket.created_ms));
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
            case JOB_CONNECT: if (!active.generation) open_camera(job.link); break;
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
        if (active.generation && (overflow || !same_device() ||
            (gopro() ? !poll_gopro(false) : connect_logic_get_state() != BLE_CONNECTED)))
            close_camera(false);
    }
}

bool remote_ble_init(void)
{
    jobs = xQueueCreate(5, sizeof(remote_job_t));
    events = xQueueCreate(EVENT_CAPACITY, sizeof(event_t));
    if (!jobs || !events || connect_logic_ble_init() != 0) return false;
    uint32_t start = board_millis();
    while (!ble_client_registered() && board_millis() - start < 3000) vTaskDelay(pdMS_TO_TICKS(10));
    if (!ble_client_registered() || !remote_gopro_init()) return false;
    dji_action2_init(receive_camera_disconnect_handler);
    dji_action2_observe(sample);
    available = xTaskCreate(worker, "remote_ble", 8192, NULL, 4, NULL) == pdPASS;
    return available;
}

bool remote_ble_submit(const remote_job_t *job)
{
    if (!available || job->type == JOB_SET) return false;
    if (job->type == JOB_CONNECT) ble_selected_cancel(false);
    if (xQueueSend(jobs, job, 0) != pdPASS) return false;
    if (job->type == JOB_CLOSE && !gopro_ready) ble_selected_cancel(true);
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
        case SAMPLE:
            remote_camera(app, event.link, &event.camera, (remote_stamp_t){event.ms, event.sequence}, now);
            break;
        case SENT:
            remote_accepted(app, event.ticket, event.ok, event.ms);
            break;
        case CLOSED:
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
