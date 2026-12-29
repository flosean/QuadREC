/* The S3 transport, packet decoder and shared session run unchanged. A
 * deterministic queue simulates IDF callbacks, including out-of-order data. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "remote_gopro.h"
#include "gopro_session.h"

#define RR_GOPRO_RADIO_TEST
#define pdPASS 1
#define pdMS_TO_TICKS(x) (x)
#define ESP_OK 0
#define ESP_GATT_OK 0
#define ESP_BLE_SEC_ENCRYPT 1
#define ESP_GATT_WRITE_TYPE_RSP 1
#define ESP_GATT_AUTH_REQ_NONE 0

typedef int esp_gatt_if_t;
typedef enum { ESP_GAP_BLE_SEC_REQ_EVT, ESP_GAP_BLE_AUTH_CMPL_EVT } esp_gap_ble_cb_event_t;
typedef struct {
    struct {
        struct { uint8_t bd_addr[6]; } ble_req;
        struct { uint8_t bd_addr[6], addr_type; bool success; } auth_cmpl;
    } ble_security;
} esp_ble_gap_cb_param_t;
typedef enum {
    ESP_GATTC_OPEN_EVT, ESP_GATTC_DISCONNECT_EVT, ESP_GATTC_SEARCH_RES_EVT, ESP_GATTC_SEARCH_CMPL_EVT,
    ESP_GATTC_REG_FOR_NOTIFY_EVT, ESP_GATTC_WRITE_CHAR_EVT, ESP_GATTC_WRITE_DESCR_EVT, ESP_GATTC_NOTIFY_EVT
} esp_gattc_cb_event_t;
typedef struct {
    struct { uint16_t conn_id; int status; uint8_t remote_bda[6]; } open;
    struct { uint16_t conn_id, start_handle, end_handle; struct { int uuid; } srvc_id; } search_res;
    struct { uint16_t conn_id; int status; } search_cmpl;
    struct { int status; uint16_t handle; } reg_for_notify;
    struct { uint16_t conn_id, handle; int status; } write;
    struct { uint16_t conn_id, handle, value_len; uint8_t remote_bda[6], *value; } notify;
} esp_ble_gattc_cb_param_t;
typedef struct {
    bool (*candidate)(const uint8_t *, size_t);
    void (*gap)(esp_gap_ble_cb_event_t, esp_ble_gap_cb_param_t *);
    void (*gatt)(esp_gattc_cb_event_t, esp_ble_gattc_cb_param_t *);
} ble_delegate_t;
typedef struct { uint16_t start[2], end[2], write[4], notify[4]; } gopro_handles_t;

static uint32_t ticks = UINT32_MAX - 100;
static bool enabled, cancelled, wrong_auth, bad_fragment, late_status, silent, camera_rec, photo, refuse;
static unsigned shutters, unsubscribed;
static unsigned full_queries, basic_queries;
static bool wrong_type, suppress_full;
static struct {
    struct { bool is_connected; } connection_status;
    uint8_t remote_bda[6];
    uint16_t conn_id;
    esp_gatt_if_t gattc_if;
} s_ble_profile = {{0}, {1,2,3,4,5,6}, 7, 3};
static const ble_delegate_t *delegate;
static void ble_delegate_init(const ble_delegate_t *d) { delegate = d; }
static void ble_delegate_enable(bool enable) { enabled = enable; }
static bool ble_selected_cancelled(void) { return cancelled; }
static uint32_t board_millis(void) { return ticks; }
static void vTaskDelay(unsigned ms) { ticks += ms; }
static int gopro_security(void) { return ESP_OK; }
static int gopro_service_index(int *id) { return *id; }

typedef struct queue {
    uint8_t data[24][300];
    size_t size;
    unsigned count;
} *QueueHandle_t;
static QueueHandle_t xQueueCreate(unsigned length, size_t size)
{
    static struct queue q;
    assert(length == 24 && size <= sizeof(q.data[0]));
    q.size = size;
    return &q;
}
static void xQueueReset(QueueHandle_t q) { q->count = 0; }
static int xQueueSend(QueueHandle_t q, const void *item, unsigned delay)
{
    assert(!delay);
    if (q->count == 24) return 0;
    memcpy(q->data[q->count++], item, q->size);
    return pdPASS;
}
static int xQueueReceive(QueueHandle_t q, void *item, unsigned delay)
{
    if (!q->count) { ticks += delay; return 0; }
    memcpy(item, q->data[0], q->size);
    memmove(q->data, q->data+1, --q->count * sizeof(q->data[0]));
    return pdPASS;
}

static int ble_start_scanning_and_connect(bool selected)
{
    assert(selected && enabled && !s_ble_profile.connection_status.is_connected);
    s_ble_profile.connection_status.is_connected = true;
    esp_ble_gap_cb_param_t early = {.ble_security.auth_cmpl={{1,2,3,4,5,6},1,true}};
    delegate->gap(ESP_GAP_BLE_AUTH_CMPL_EVT, &early);
    esp_ble_gattc_cb_param_t p = {.open={7,0,{1,2,3,4,5,6}}};
    memcpy(p.open.remote_bda, s_ble_profile.remote_bda, 6);
    delegate->gatt(ESP_GATTC_OPEN_EVT, &p);
    return ESP_OK;
}
static void esp_ble_gap_security_rsp(uint8_t *address, bool ok)
{
    assert(ok == !memcmp(address, s_ble_profile.remote_bda, 6));
}
static int esp_ble_set_encryption(uint8_t *address, int mode)
{
    assert(mode == ESP_BLE_SEC_ENCRYPT && !memcmp(address, s_ble_profile.remote_bda, 6));
    esp_ble_gap_cb_param_t p = {0};
    delegate->gap(ESP_GAP_BLE_SEC_REQ_EVT, &p);
    memcpy(p.ble_security.ble_req.bd_addr, address, 6);
    delegate->gap(ESP_GAP_BLE_SEC_REQ_EVT, &p);
    p.ble_security.auth_cmpl.success = true;
    p.ble_security.auth_cmpl.addr_type = wrong_type ? 0 : 1;
    if (!wrong_auth) memcpy(p.ble_security.auth_cmpl.bd_addr, address, 6);
    delegate->gap(ESP_GAP_BLE_AUTH_CMPL_EVT, &p);
    return ESP_OK;
}
static int esp_ble_gattc_search_service(int client, uint16_t conn, void *uuid)
{
    assert(client == 3 && conn == 7 && !uuid);
    esp_ble_gattc_cb_param_t p = {.search_res={6,1,20,{0}}, .search_cmpl={7,0}};
    delegate->gatt(ESP_GATTC_SEARCH_RES_EVT, &p);
    p.search_res.conn_id = 7;
    delegate->gatt(ESP_GATTC_SEARCH_RES_EVT, &p);
    p.search_res.start_handle = 21;
    p.search_res.end_handle = 30;
    p.search_res.srvc_id.uuid = 1;
    delegate->gatt(ESP_GATTC_SEARCH_RES_EVT, &p);
    delegate->gatt(ESP_GATTC_SEARCH_CMPL_EVT, &p);
    return ESP_OK;
}
static camera_phase_t gopro_subscribe(int client, uint16_t conn, uint8_t *addr,
                                      gopro_handles_t *h, bool (*wait)(bool, uint16_t))
{
    assert(client == 3 && conn == 7 && !memcmp(addr, s_ble_profile.remote_bda, 6));
    assert(h->start[0] == 1 && h->start[1] == 21);
    for (uint16_t i = 0; i < 4; ++i) {
        h->write[i] = 10+i;
        h->notify[i] = 20+i;
        esp_ble_gattc_cb_param_t p = {.reg_for_notify={0,20+i}, .write={7,30+i,0}};
        delegate->gatt(ESP_GATTC_REG_FOR_NOTIFY_EVT, &p);
        assert(wait(false, 20+i));
        delegate->gatt(ESP_GATTC_WRITE_DESCR_EVT, &p);
        assert(wait(true, 30+i));
    }
    return CAMERA_PHASE_READY;
}
static void esp_ble_gattc_unregister_for_notify(int client, uint8_t *addr, uint16_t h)
{
    assert(!enabled && client == 3 && !memcmp(addr, s_ble_profile.remote_bda, 6) && h >= 20 && h <= 23);
    ++unsubscribed;
}

static void notify(uint16_t handle, uint8_t *packet, uint16_t length)
{
    esp_ble_gattc_cb_param_t p = {.notify={7, handle, length, {1,2,3,4,5,6}, packet}};
    memcpy(p.notify.remote_bda, s_ble_profile.remote_bda, 6);
    delegate->gatt(ESP_GATTC_NOTIFY_EVT, &p);
}
static int esp_ble_gattc_write_char(int client, uint16_t conn, uint16_t h, int size,
                                    uint8_t *request, int type, int auth)
{
    assert(enabled && client == 3 && conn == 7 && size == request[0]+1 && type == 1 && !auth);
    uint8_t cmd = request[1];
    uint8_t reply[] = {2,cmd,0};
    uint16_t channel = h + 10;
    esp_ble_gattc_cb_param_t p = {.write={7,h,0}, .notify={7,channel,3,{0},reply}};
    /* A valid-looking packet on the wrong MAC or reused handle cannot satisfy the request. */
    delegate->gatt(ESP_GATTC_NOTIFY_EVT, &p);
    memcpy(p.notify.remote_bda, s_ble_profile.remote_bda, 6);
    p.notify.conn_id = 8;
    delegate->gatt(ESP_GATTC_NOTIFY_EVT, &p);
    if (cmd == GOPRO_CMD_HARDWARE_INFO) notify(channel, (uint8_t[]){4,cmd,0,1,60}, 5);
    else if (cmd == GOPRO_CMD_API_VERSION) notify(channel, (uint8_t[]){6,cmd,0,1,2,1,0}, 7);
    else if (cmd == 3) notify(channel, (uint8_t[]){4,3,0x81,8,1}, 5);
    else if (cmd == GOPRO_QUERY_STATUS) {
        if (request[0] == 1) ++full_queries;
        else ++basic_queries;
        if (suppress_full && request[0] == 1) {
            delegate->gatt(ESP_GATTC_WRITE_CHAR_EVT, &p);
            return ESP_OK;
        }
        uint8_t status[] = {23,cmd,0, 8,1,0, 10,1,camera_rec, 70,1,90, 82,1,1, 96,4,0,0,3,232,1,1,1};
        if (photo) status[20] = 233;
        if (late_status) ticks += 1100;
        notify(channel, status, 12);
        status[11] = bad_fragment ? 0x82 : 0x80;
        notify(channel, status+11, sizeof(status)-11);
    } else if (cmd == GOPRO_QUERY_SETTINGS) notify(channel, (uint8_t[]){8,cmd,0,2,1,100,3,1,5}, 9);
    else if (cmd == GOPRO_CMD_SHUTTER) {
        ++shutters;
        reply[2] = refuse;
        if (!refuse) camera_rec = request[3] != 0;
        if (!silent) notify(channel, reply, sizeof(reply));
    } else notify(channel, reply, sizeof(reply));
    /* In this trace the notification arrives before the write response. */
    delegate->gatt(ESP_GATTC_WRITE_CHAR_EVT, &p);
    return ESP_OK;
}

#include "../apps/remote/main/remote_gopro.c"

static void disconnect(void)
{
    s_ble_profile.connection_status.is_connected = false;
    delegate->gatt(ESP_GATTC_DISCONNECT_EVT, NULL);
    remote_gopro_retire();
}

int main(void)
{
    remote_peer_t peer = {CAMERA_PROTOCOL_GOPRO,{1,2,3,4,5,6},1};
    camera_controller_state_t state;
    assert(remote_gopro_init());
    wrong_auth = true;
    assert(!remote_gopro_open(peer) && !shutters);
    disconnect();
    wrong_auth = false;
    wrong_type = true;
    assert(!remote_gopro_open(peer) && !shutters);
    disconnect();
    wrong_type = false;
    assert(remote_gopro_open(peer));
    assert(remote_gopro_poll(&state, false) == 1 && !state.recording && state.recording_valid);
    assert(!remote_gopro_poll(&state, false));
    ticks += 600;
    assert(remote_gopro_poll(&state, false) == 1 && state.snapshot.parameters_valid);
    assert(!strcmp(state.snapshot.parameters, "5.3K 60"));
    remote_ticket_t ticket = {{peer, 1}, 1, true, ticks};
    late_status = true;
    assert(!remote_gopro_record(ticket) && !shutters);
    late_status = false;
    ticket.created_ms = ticks;
    photo = true;
    assert(!remote_gopro_record(ticket) && !shutters);
    assert(remote_gopro_poll(&state, true) == 1 && state.snapshot.photo_mode && !state.recording_valid);
    photo = false;
    refuse = true;
    assert(!remote_gopro_record(ticket) && shutters == 1);
    refuse = false;
    assert(remote_gopro_record(ticket) == 1 && shutters == 2);
    assert(remote_gopro_poll(&state, false) == 1 && state.recording);
    ticket.start = false;
    photo = true;
    assert(!remote_gopro_record(ticket) && shutters == 2);
    photo = camera_rec = false;
    assert(!remote_gopro_record(ticket) && shutters == 2);
    camera_rec = silent = true;
    assert(remote_gopro_record(ticket) == -1 && shutters == 3 && !camera_rec);
    disconnect();
    assert(unsubscribed == 4);
    silent = false;
    assert(remote_gopro_open(peer));
    bad_fragment = true;
    assert(remote_gopro_poll(&state, false) == -1);
    disconnect();
    bad_fragment = false;
    assert(remote_gopro_open(peer));
    for (unsigned i = 0; i < 25; ++i) notify(20, (uint8_t[]){2,1,0}, 3);
    assert(remote_gopro_poll(&state, false) == -1);
    disconnect();
    assert(remote_gopro_open(peer));
    cancelled = true;
    assert(remote_gopro_poll(&state, true) == -1);
    disconnect();
    assert(unsubscribed == 16 && shutters == 3);
    cancelled = false;
    assert(remote_gopro_open(peer));
    esp_ble_gap_cb_param_t lost = {.ble_security.auth_cmpl={{1,2,3,4,5,6},1,false}};
    delegate->gap(ESP_GAP_BLE_AUTH_CMPL_EVT, &lost);
    assert(remote_gopro_poll(&state, true) == -1);
    disconnect();
    /* A full query timeout must be remembered across a new connection
     * to the same device. A new target starts with its own capabilities. */
    s_ble_profile.remote_bda[5] = peer.address[5] = 7;
    full_queries = basic_queries = 0;
    suppress_full = true;
    assert(remote_gopro_open(peer));
    assert(remote_gopro_poll(&state, true) == -1 && full_queries == 1 && !basic_queries);
    disconnect();
    assert(remote_gopro_open(peer));
    assert(remote_gopro_poll(&state, true) == 1 && full_queries == 1 && basic_queries == 1);
    disconnect();
    suppress_full = false;
    s_ble_profile.remote_bda[5] = peer.address[5] = 8;
    assert(remote_gopro_open(peer));
    assert(remote_gopro_poll(&state, true) == 1 && full_queries == 2 && basic_queries == 1);
    disconnect();
    puts("Remote GoPro transport: address, auth, fragments, ACK order, photo, timeout, overflow and cancellation passed.");
    return 0;
}
