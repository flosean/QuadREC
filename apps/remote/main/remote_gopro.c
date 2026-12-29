#include "remote_gopro.h"
#include "gopro_session.h"
#ifndef RR_GOPRO_RADIO_TEST
#include "board.h"
#include "ble.h"
#include "gopro_gatt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#endif
#include <stdatomic.h>
#include <string.h>

/* No second controller, client registration or scan here. The link owner
 * filters the selected address/type and drains its callbacks before reuse. */
typedef enum { OPEN, AUTH, SERVICE, SEARCHED, SUBSCRIBED, DESCRIPTOR, WRITE_DONE, DATA } kind_t;
typedef struct {
    kind_t kind;
    int status;
    uint16_t handle, end, length;
    uint8_t data[244];
} reply_t;

static QueueHandle_t replies;
static atomic_bool failed, authenticating;
static remote_peer_t target;
static remote_peer_t fallback_peer;
static const gopro_requests_t *fallback_requests;
static gopro_handles_t handles;
static gopro_session_t session;
static uint32_t status_ms, keepalive_ms, format_ms;
static bool due, read_format, format_valid;
static char format[21];

static bool candidate(const uint8_t *data, size_t size)
{
    return gopro_advertisement(data, size, false, false);
}

static void deliver(const reply_t *event)
{
    if (xQueueSend(replies, event, 0) != pdPASS) failed = true;
}

static bool matches_address(const uint8_t *address)
{
    return !memcmp(address, target.address, sizeof(target.address));
}

static void on_gap(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *p)
{
    if (event == ESP_GAP_BLE_SEC_REQ_EVT) {
        uint8_t *address = p->ble_security.ble_req.bd_addr;
        esp_ble_gap_security_rsp(address, matches_address(address) &&
            !ble_selected_cancelled() && s_ble_profile.connection_status.is_connected);
    } else if (event == ESP_GAP_BLE_AUTH_CMPL_EVT && s_ble_profile.connection_status.is_connected &&
               matches_address(p->ble_security.auth_cmpl.bd_addr)) {
        /* Authentication loss must survive queue resets and unrelated waits. */
        if (!p->ble_security.auth_cmpl.success || p->ble_security.auth_cmpl.addr_type != target.type)
            failed = true;
        else if (authenticating) deliver(&(reply_t){.kind = AUTH});
    }
}

static void on_gatt(esp_gattc_cb_event_t event, esp_ble_gattc_cb_param_t *p)
{
    /* OPEN and DISCONNECT have already passed the owner's address check. */
    if (event == ESP_GATTC_DISCONNECT_EVT) { failed = true; return; }
    if (event == ESP_GATTC_OPEN_EVT && p->open.status != ESP_GATT_OK) { failed = true; return; }
    if (!s_ble_profile.connection_status.is_connected || !matches_address(s_ble_profile.remote_bda)) return;
    uint16_t conn = s_ble_profile.conn_id;
    reply_t r = {0};
    switch (event) {
    case ESP_GATTC_OPEN_EVT:
        if (p->open.conn_id != conn || !matches_address(p->open.remote_bda)) return;
        r.kind = OPEN;
        break;
    case ESP_GATTC_SEARCH_RES_EVT:
        if (p->search_res.conn_id != conn) return;
        r.status = gopro_service_index(&p->search_res.srvc_id.uuid);
        if (r.status < 0 || r.status > 1) return;
        r.kind = SERVICE;
        r.handle = p->search_res.start_handle;
        r.end = p->search_res.end_handle;
        break;
    case ESP_GATTC_SEARCH_CMPL_EVT:
        if (p->search_cmpl.conn_id != conn) return;
        r.kind = SEARCHED;
        r.status = p->search_cmpl.status;
        break;
    case ESP_GATTC_REG_FOR_NOTIFY_EVT:
        r.kind = SUBSCRIBED;
        r.status = p->reg_for_notify.status;
        r.handle = p->reg_for_notify.handle;
        break;
    case ESP_GATTC_WRITE_DESCR_EVT:
    case ESP_GATTC_WRITE_CHAR_EVT:
        if (p->write.conn_id != conn) return;
        r.kind = event == ESP_GATTC_WRITE_CHAR_EVT ? WRITE_DONE : DESCRIPTOR;
        r.status = p->write.status;
        r.handle = p->write.handle;
        break;
    case ESP_GATTC_NOTIFY_EVT:
        if (p->notify.conn_id != conn || !matches_address(p->notify.remote_bda)) return;
        if (!p->notify.value_len || p->notify.value_len > sizeof(r.data)) { failed = true; return; }
        r.kind = DATA;
        r.handle = p->notify.handle;
        r.length = p->notify.value_len;
        memcpy(r.data, p->notify.value, r.length);
        break;
    default: return;
    }
    deliver(&r);
}

bool remote_gopro_init(void)
{
    static const ble_delegate_t adapter = {.candidate = candidate, .gap = on_gap, .gatt = on_gatt};
    replies = xQueueCreate(24, sizeof(reply_t));
    if (!replies || gopro_security() != ESP_OK) return false;
    ble_delegate_init(&adapter);
    return true;
}

static bool live(void)
{
    return !failed && !ble_selected_cancelled() && s_ble_profile.connection_status.is_connected &&
           matches_address(s_ble_profile.remote_bda);
}

static bool next(reply_t *r, uint32_t start, uint32_t timeout)
{
    while (!failed && !ble_selected_cancelled() && board_millis() - start < timeout) {
        if (xQueueReceive(replies, r, pdMS_TO_TICKS(20)) == pdPASS) return live();
    }
    return false;
}

static bool wait_for(kind_t kind, uint16_t handle, uint32_t timeout)
{
    reply_t r;
    uint32_t start = board_millis();
    while (next(&r, start, timeout)) {
        if (r.kind == kind && (!handle || handle == r.handle)) return !r.status;
        if (kind == SEARCHED && r.kind == SERVICE) {
            if (handles.start[r.status] || !r.handle || r.handle > r.end) return false;
            handles.start[r.status] = r.handle;
            handles.end[r.status] = r.end;
        }
    }
    return false;
}

static bool subscription(bool descriptor, uint16_t handle)
{
    return wait_for(descriptor ? DESCRIPTOR : SUBSCRIBED, handle, 3000);
}

static gopro_exchange_result_t exchange(gopro_rx_t *rx, unsigned channel,
                                         const uint8_t *packet, uint32_t timeout)
{
    rx->expected = rx->used = rx->sequence = 0;
    if (!live() || channel >= 4 || !handles.write[channel] || !handles.notify[channel])
        return EXCHANGE_FAILED;
    /* Discard unsolicited notifications before issuing the only outstanding
     * request. Never retry the same opcode on a silent/partial reply. */
    xQueueReset(replies);
    if (esp_ble_gattc_write_char(s_ble_profile.gattc_if, s_ble_profile.conn_id, handles.write[channel],
            packet[0] + 1, (uint8_t *)packet, ESP_GATT_WRITE_TYPE_RSP, ESP_GATT_AUTH_REQ_NONE) != ESP_OK)
        return EXCHANGE_FAILED;
    reply_t r;
    bool ack = false, received = false;
    uint32_t start = board_millis();
    while (next(&r, start, timeout)) {
        if (r.kind == WRITE_DONE && r.handle == handles.write[channel]) {
            if (r.status != ESP_GATT_OK) return EXCHANGE_FAILED;
            ack = true;
        } else if (!received && r.kind == DATA && r.handle == handles.notify[channel]) {
            int result = gopro_rx_feed(rx, r.data, r.length);
            if (result < 0) return EXCHANGE_FAILED;
            if (result == 1 && gopro_reply_matches(packet[1], rx->data, rx->used)) received = true;
        }
        if (ack && received) return EXCHANGE_REPLIED;
    }
    return ack && !received && !rx->used && live() ? EXCHANGE_NO_REPLY : EXCHANGE_FAILED;
}

static void pause_ms(unsigned ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

bool remote_gopro_open(remote_peer_t peer)
{
    target = peer;
    failed = false;
    xQueueReset(replies);
    memset(&handles, 0, sizeof(handles));
    memset(&session, 0, sizeof(session));
    session.exchange = exchange;
    session.requests = remote_same_peer(peer, fallback_peer) ? fallback_requests : NULL;
    session.all_status = !session.requests;
    ble_delegate_enable(true);
    if (ble_start_scanning_and_connect(true) != ESP_OK || !wait_for(OPEN, 0, 15000)) return false;
    authenticating = true;
    bool authenticated = esp_ble_set_encryption(target.address, ESP_BLE_SEC_ENCRYPT) == ESP_OK &&
                         wait_for(AUTH, 0, 20000);
    authenticating = false;
    if (!authenticated) return false;
    esp_gatt_if_t client = s_ble_profile.gattc_if;
    uint16_t conn = s_ble_profile.conn_id;
    if (esp_ble_gattc_search_service(client, conn, NULL) != ESP_OK || !wait_for(SEARCHED, 0, 10000) ||
        gopro_subscribe(client, conn, target.address, &handles, subscription) != CAMERA_PHASE_READY ||
        !gopro_session_setup(&session, pause_ms)) return false;
    keepalive_ms = board_millis();
    format_ms = keepalive_ms - 3500;
    due = read_format = true;
    format_valid = false;
    return live();
}

void remote_gopro_retire(void)
{
    /* Called after DISCONNECT, before the owner admits another target. */
    ble_delegate_enable(false);
    /* A silent full-status query may have a late response. Retry with a
     * bounded query only on a new link to this peer with the same ID width. */
    if (!session.all_status && session.requests) {
        fallback_peer = target;
        fallback_requests = session.requests;
    }
    for (unsigned i = 0; i < 4; ++i) {
        if (handles.notify[i]) esp_ble_gattc_unregister_for_notify(
            s_ble_profile.gattc_if, target.address, handles.notify[i]);
    }
}

int remote_gopro_poll(camera_controller_state_t *state, bool final)
{
    if (!live()) return -1;
    uint32_t now = board_millis();
    if (!final && !due) {
        if (now - keepalive_ms >= 2500) {
            if (!gopro_session_keepalive(&session)) return -1;
            keepalive_ms = board_millis();
        } else if (now - status_ms < 600) {
            if (read_format && now - format_ms >= 3500) {
                gopro_exchange_result_t result = exchange(&session.rx, 2, session.requests->format, 1000);
                read_format = result == EXCHANGE_REPLIED;
                format_valid = read_format && gopro_parse_format(session.rx.data, session.rx.used, format);
                format_ms = board_millis();
                if (result == EXCHANGE_FAILED) return -1;
            }
            return 0;
        }
    }
    gopro_status_t s;
    if (!gopro_session_status(&session, &s)) return -1;
    status_ms = board_millis();
    due = false;
    *state = (camera_controller_state_t){
        .protocol = CAMERA_PROTOCOL_GOPRO, .phase = CAMERA_PHASE_READY, .link_connected = true,
        .recording = s.encoding, .recording_valid = s.telemetry.recording_valid,
        .saving = !s.encoding && (s.busy || !s.ready), .battery_valid = s.battery_valid,
        .snapshot = s.telemetry
    };
    state->snapshot.photo_mode = !strcmp(s.telemetry.mode, "PHOTO");
    state->snapshot.parameters_valid = s.telemetry.video_mode && format_valid && status_ms - format_ms < 5000;
    if (state->snapshot.parameters_valid) memcpy(state->snapshot.parameters, format, sizeof(format));
    return 1;
}

int remote_gopro_record(remote_ticket_t ticket)
{
    if (!live() || !remote_same_peer(target, ticket.link.peer)) return 0;
    due = true;
    /* Shutter OFF is also mode-dependent. Check video/encoding again even
     * on STOP, but let a running video stop with a full card or low battery. */
    gopro_status_t status;
    if (!gopro_session_status(&session, &status)) { failed = true; return 0; }
    if (!status.telemetry.recording_valid || status.encoding == ticket.start) return 0;
    if (ticket.start && (!status.ready || status.busy ||
        camera_start_blocked(CAMERA_PROTOCOL_GOPRO, &status.telemetry))) return 0;
    /* Recheck after the pre-shutter query, not just on dequeue. */
    if (!live() || board_millis() - ticket.created_ms >= 1000) return 0;
    int result = gopro_session_shutter(&session, ticket.start);
    if (result < 0) return -1;
    return result == 0 ? 1 : 0;
}
