/* Exercise the firmware queue/ownership logic on the host. The radio,
 * Action 2 decoder and FreeRTOS primitives are replaced at their boundaries. */
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include "remote_ble.h"
#include "remote_scene.h"
#include "camera_picker.h"
#include "connect_logic.h"
#define RR_CONTROLLER_HOST_TEST
#define RR_REMOTE_TRANSPORT_TEST
#define ESP_BD_ADDR_LEN 6
#define ESP_OK 0
#define ESP_LOGI(...) ((void)0)
typedef int esp_err_t;
#include "dji/dji_action2.h"
#include "dji/dji_rs_sdk.h"

#define pdPASS 1
#define portMAX_DELAY UINT32_MAX
#define pdMS_TO_TICKS(n) (n)
static struct queue {
    uint8_t data[12][384];
    size_t size;
    unsigned length, count;
} buffers[2];
typedef struct queue *QueueHandle_t;
static unsigned constructed;
static QueueHandle_t xQueueCreate(unsigned length, size_t size)
{
    assert(constructed < 2 && length <= 12 && size <= sizeof(buffers[0].data[0]));
    QueueHandle_t q = &buffers[constructed++];
    q->length = length;
    q->size = size;
    return q;
}
static int xQueueSend(QueueHandle_t q, const void *value, uint32_t wait)
{
    if (q->count == q->length) {
        assert(!wait);
        return 0;
    }
    memcpy(q->data[q->count++], value, q->size);
    return pdPASS;
}
static jmp_buf paused;
static bool step;
static int xQueueReceive(QueueHandle_t q, void *value, uint32_t wait)
{
    if (wait) {
        if (step) longjmp(paused, 1);
        step = true;
    }
    if (!q->count) return 0;
    memcpy(value, q->data[0], q->size);
    memmove(q->data, q->data + 1, --q->count * sizeof(q->data[0]));
    return pdPASS;
}
static void (*task)(void *);
static int xTaskCreate(void (*fn)(void *), const char *name, int stack, void *arg, int prio, void *handle)
{
    assert(fn && name && stack && !arg && prio && !handle);
    task = fn;
    return pdPASS;
}
static void run_step(void)
{
    step = false;
    if (!setjmp(paused)) task(NULL);
}

static struct {
    struct { bool is_connected; } connection_status;
    uint16_t conn_id;
    uint8_t remote_bda[6];
} s_ble_profile;
typedef struct { uint8_t address_type; bool target_service_found; int8_t rssi; } ble_diagnostics_t;
static ble_diagnostics_t diag = {.target_service_found=true};
static remote_peer_t peers[5] = {
    {CAMERA_PROTOCOL_DJI_ACTION2, {1,2,3,4,5,6}, 0},
    {CAMERA_PROTOCOL_DJI_ACTION2, {1,2,3,4,5,7}, 1},
    {CAMERA_PROTOCOL_GOPRO, {1,2,3,4,5,8}, 1},
    {CAMERA_PROTOCOL_DJI_NANO, {1,2,3,4,5,9}, 0},
    {CAMERA_PROTOCOL_DJI_RSDK, {1,2,3,4,5,10}, 1},
};
static uint32_t clock_ms = 100;
static unsigned started, stopped, opened, retired, waiting;
static bool cancelled, claimed, late, scanning, fail;
static void (*observe)(uint32_t);
static dji_action2_state_t latest;
static uint32_t board_millis(void) { return clock_ms; }
static void vTaskDelay(uint32_t delay) { clock_ms += delay; if (waiting) --waiting; }
bool picker_begin(uint32_t now) { assert(now && !claimed); scanning = true; return true; }
void picker_snapshot(picker_snapshot_t *s, uint32_t now)
{
    assert(scanning && now == clock_ms);
    *s = (picker_snapshot_t){.phase=PICK_READY, .count=5};
    for (int i = 0; i < 5; ++i) {
        s->peers[i].kind = i == 2 ? PICK_GOPRO : i == 3 ? PICK_NANO : PICK_DJI;
        memcpy(s->peers[i].key, peers[i].address, 6);
        s->peers[i].key[6] = peers[i].type;
        s->peers[i].rssi = -45;
    }
}
void picker_cancel(void) { scanning = false; }
picker_link_t picker_link_begin(bool pair, uint8_t peer[7])
{
    assert(!claimed && !scanning && !pair && !peer);
    claimed = true;
    return PICK_NORMAL;
}
void picker_link_end(void)
{
    assert(claimed && !waiting && !s_ble_profile.connection_status.is_connected);
    claimed = false;
    ++retired;
}
static bool ble_client_registered(void) { return true; }
static bool ble_selected_idle(void) { return !s_ble_profile.connection_status.is_connected; }
static bool ble_selected_cancelled(void) { return cancelled; }
static void ble_selected_cancel(bool value) { cancelled = value; }
static void ble_cancel_pending_connect(void) {}
static void ble_get_diagnostics(ble_diagnostics_t *d) { *d = diag; }
static void ble_set_reconnect_target(const uint8_t mac[6], uint8_t type)
{
    assert(!waiting && claimed && ble_selected_idle());
    memcpy(s_ble_profile.remote_bda, mac, 6);
    diag.address_type = type;
}
int connect_logic_ble_init(void) { return 0; }
int connect_logic_ble_connect(bool reconnect)
{
    assert(reconnect && !cancelled && !waiting && claimed && ble_selected_idle());
    if (fail) return -1;
    ++opened;
    s_ble_profile.conn_id = 4; /* Deliberately reused on every connection. */
    s_ble_profile.connection_status.is_connected = true;
    return 0;
}
static bool selected_rs, protocol, rs_reject, rs_timeout, rs_cancel;
static unsigned rs_actions, rs_pairings, rs_reopens, rs_drops;
static camera_snapshot_t rs_camera;
static void (*rs_observe)(const camera_snapshot_t *);
static void rs_notify(void) { rs_observe(&rs_camera); }
static uint32_t esp_random(void) { return 420; }
static void receive_camera_notify_handler(const uint8_t *data, size_t len) { (void)data; (void)len; }
static void data_disconnected(void) { ++rs_drops; }
static void ble_select_rs(bool yes) { assert(ble_selected_idle()); selected_rs = yes; }
connect_state_t connect_logic_get_state(void)
{
    return ble_selected_idle() ? BLE_INIT_COMPLETE : protocol ? PROTOCOL_CONNECTED : BLE_CONNECTED;
}
esp_err_t dji_rs_sdk_init(void) { return ESP_OK; }
void dji_rs_sdk_reset(void) { if (!protocol) rs_camera = (camera_snapshot_t){0}; }
void dji_rs_sdk_observe(void (*observer)(const camera_snapshot_t *)) { rs_observe = observer; }
void dji_rs_sdk_get_snapshot(camera_snapshot_t *snapshot) { *snapshot = rs_camera; }
int dji_rs_sdk_submit(bool on)
{
    assert(selected_rs && protocol && !cancelled && rs_camera.recording != on);
    rs_camera.recording = on;
    ++rs_actions;
    return rs_timeout ? -2 : 0;
}
int connect_logic_ble_disconnect(void)
{
    if (selected_rs && protocol) {
        protocol = false;
        if (late) rs_camera.recording = true;
        rs_notify();
    }
    else if (late) { latest.recording = true; observe(++clock_ms); }
    s_ble_profile.connection_status.is_connected = false;
    waiting = 3;
    return 0;
}
void receive_camera_disconnect_handler(void) {}
void dji_action2_init(dji_action2_disconnect_callback_t cb) { assert(cb); }
void dji_action2_get_state(dji_action2_state_t *s) { *s = latest; }
void dji_action2_observe(void (*fn)(uint32_t)) { observe = fn; }
bool dji_action2_idle(void) { return !waiting; }
void dji_action2_reset(void) { latest = (dji_action2_state_t){0}; }
void dji_action2_detach(void) { assert(!waiting && ble_selected_idle()); }
esp_err_t dji_action2_begin_selected(void)
{
    assert(!cancelled && !ble_selected_idle());
    latest.stage = DJI_ACTION2_READY;
    latest.recording_valid = true;
    return ESP_OK;
}
esp_err_t dji_action2_set_recording(bool on, bool auto_video)
{
    assert(!auto_video && !cancelled && !ble_selected_idle() && on != latest.recording);
    if (on) ++started;
    else ++stopped;
    return ESP_OK;
}

static bool gp_open, gp_recording, gp_silent, gp_drop;
static unsigned gp_actions;
bool remote_gopro_init(void) { return true; }
bool remote_gopro_open(remote_peer_t p)
{
    assert(!gp_open && remote_same_peer(p, peers[2]));
    if (cancelled || connect_logic_ble_connect(true)) return false;
    gp_open = true;
    diag.target_service_found = false;
    return true;
}
static void ble_disconnect(void)
{
    assert(gp_open);
    s_ble_profile.connection_status.is_connected = false;
}
void remote_gopro_retire(void)
{
    assert(ble_selected_idle());
    diag.target_service_found = true;
    gp_open = false;
}
int remote_gopro_record(remote_ticket_t t)
{
    assert(gp_open && remote_same_peer(t.link.peer, peers[2]) && !cancelled);
    assert(gp_recording != t.start);
    ++gp_actions;
    gp_recording = t.start;
    return gp_silent ? -1 : 1;
}
int remote_gopro_poll(camera_controller_state_t *s, bool final)
{
    assert(gp_open && !cancelled);
    if (gp_drop) return -1;
    if (final && late) gp_recording = true;
    *s = (camera_controller_state_t){.protocol=CAMERA_PROTOCOL_GOPRO, .link_connected=true,
        .phase=CAMERA_PHASE_READY, .recording_valid=true, .recording=gp_recording};
    ++clock_ms;
    return 1;
}

typedef struct { uint32_t start; } nano_session_t;
static bool selected_nano;
static void (*notify_nano)(uint32_t);
static unsigned nano_actions;
static camera_controller_state_t nano_camera;
static void ble_select_nano(bool yes) { assert(ble_selected_idle()); selected_nano = yes; }
static void ble_set_notify_callback(void (*callback)(const uint8_t *, size_t))
{
    assert(!callback || (selected_rs && callback == receive_camera_notify_handler));
}
static void ble_set_state_callback(void *callback) { assert(!callback); }
static void nano_session_observe(void (*observer)(uint32_t)) { notify_nano = observer; }
static void nano_session_reset(camera_phase_t phase, bool error)
{
    assert(!error && selected_nano);
    nano_camera = (camera_controller_state_t){.protocol=CAMERA_PROTOCOL_DJI_NANO, .phase=phase};
}
static bool nano_identity(uint8_t id[16]) { memset(id, 42, 16); return true; }
static bool nano_session_begin(nano_session_t *link, uint8_t id[16], bool save)
{
    assert(!save && id[0] == 42 && selected_nano && !cancelled);
    link->start = clock_ms;
    nano_camera.phase = CAMERA_PHASE_VERIFYING;
    nano_camera.pairing_code = 4321;
    return true;
}
static camera_phase_t nano_session_check(nano_session_t *link)
{
    assert(link->start && selected_nano);
    return nano_camera.phase;
}
static bool nano_session_service(nano_session_t *link) { return link->start && selected_nano; }
static void dji_nano_get_state(camera_controller_state_t *state) { *state = nano_camera; }
static int nano_session_shutter(bool start, uint32_t created)
{
    assert(selected_nano && created && nano_camera.recording != start);
    ++nano_actions;
    nano_camera.recording = start;
    return ESP_OK;
}

#include "../apps/remote/main/remote_ble.c"

static remote_app_t app;
dji_rs_sdk_connect_result_t dji_rs_sdk_connect(uint16_t code, bool remembered)
{
    assert(selected_rs && !selected_nano && !gp_open && !cancelled && !ble_selected_idle());
    assert(remembered ? code == 0 : code == 1420);
    if (remembered) ++rs_reopens;
    else ++rs_pairings;
    protocol = true;
    rs_camera = (camera_snapshot_t){.valid=true, .recording_valid=true, .battery=85,
                                    .mode_valid=true, .video_mode=true, .power_on=true};
    rs_notify(); /* Early push before the subscription succeeds. */
    if (rs_cancel) {
        unsigned before = rs_drops;
        remote_action(&app, UI_BACK, 0, clock_ms);
        assert(cancelled && rs_drops == before + 1);
    }
    return rs_reject ? DJI_RSDK_CONNECT_REJECTED : DJI_RSDK_CONNECT_READY;
}
static bool write_book(const uint8_t data[REMOTE_BOOK_SIZE])
{
    remote_book_t loaded;
    return remote_restore(&loaded, data, REMOTE_BOOK_SIZE);
}
static void schedule(void)
{
    clock_ms += 10;
    run_step();
    remote_ble_poll(&app);
}
static void report(bool recording, bool saving)
{
    latest.recording = recording;
    latest.saving = saving;
    observe(++clock_ms);
    remote_ble_poll(&app);
}
static void match(unsigned index)
{
    assert(app.verified && remote_same_peer(app.session.link.peer, peers[index]));
    assert(!memcmp(s_ble_profile.remote_bda, peers[index].address, 6) && diag.address_type == peers[index].type);
}

int main(void)
{
    assert(remote_ble_init());
    remote_app_init(&app, remote_defaults(), write_book, remote_ble_submit, clock_ms);
    remote_action(&app, UI_ADD, 0, clock_ms);
    schedule();
    assert(app.found.count == 5 && app.found.dji_candidates);
    assert(remote_same_peer(app.found.peers[2], peers[2]));
    remote_action(&app, UI_PICK, 0, clock_ms);
    assert(app.page == PAGE_DJI && !claimed);
    remote_action(&app, UI_DJI, 0, clock_ms);
    schedule();
    assert(!app.verified && !app.book.count);
    ++s_ble_profile.conn_id;
    report(false, false);
    --s_ble_profile.conn_id;
    s_ble_profile.remote_bda[5] = 7;
    report(false, false);
    s_ble_profile.remote_bda[5] = 6;
    diag.address_type = 1;
    report(false, false);
    assert(!app.verified && !app.book.count);
    diag.address_type = 0;
    report(false, false);
    match(0);
    remote_action(&app, UI_ADD, 0, ++clock_ms);
    schedule();
    schedule();
    assert(app.page == PAGE_SCAN && !app.scanning);
    remote_action(&app, UI_PICK, 1, ++clock_ms);
    remote_action(&app, UI_DJI, 0, ++clock_ms);
    schedule();
    report(false, false);
    match(1);
    for (unsigned i = 0; i < 20; ++i) {
        remote_record(&app, ++clock_ms);
        schedule();
        assert(started == i + 1 && !remote_confirmed(&app.session, clock_ms));
        report(true, false);
        assert(remote_confirmed(&app.session, clock_ms));
        remote_action(&app, UI_SWITCH, i % 2, clock_ms);
        assert(!app.session.draining);
        remote_record(&app, ++clock_ms);
        schedule();
        assert(stopped == i + 1);
        report(false, true);
        remote_action(&app, UI_SWITCH, i % 2, clock_ms);
        assert(!app.session.draining);
        report(false, false);
        remote_action(&app, UI_SWITCH, i % 2, clock_ms);
        assert(app.session.draining);
        schedule();
        assert(!app.verified && !waiting && !claimed);
        schedule();
        assert(!app.verified);
        report(false, false);
        match(i % 2);
    }
    assert(opened == 22 && retired == 21 && started == 20 && stopped == 20);
    late = true;
    remote_action(&app, UI_SWITCH, 0, ++clock_ms);
    schedule();
    assert(app.page == PAGE_OFFLINE && app.session.uncertain && opened == 22 && retired == 22);
    late = false;
    remote_action(&app, UI_RETRY, 0, ++clock_ms);
    remote_action(&app, UI_BACK, 0, ++clock_ms);
    schedule();
    schedule();
    assert(!claimed && opened == 22 && started == 20 && app.session.uncertain);
    fail = true;
    remote_action(&app, UI_RETRY, 0, ++clock_ms);
    schedule();
    assert(!app.verified && !claimed && opened == 22);
    fail = false;
    remote_action(&app, UI_RETRY, 0, ++clock_ms);
    schedule();
    report(false, false);
    match(1);
    for (unsigned i = 0; i < EVENT_CAPACITY + 1; ++i) observe(++clock_ms);
    remote_ble_poll(&app);
    remote_record(&app, clock_ms);
    schedule();
    assert(!app.verified && app.session.uncertain && !claimed && started == 20);
    puts("Remote transport (mock radio): 20 REC/STOP cycles, 10 A/B round trips, cancellation, overflow and late REC passed.");
    remote_action(&app, UI_RETRY, 0, ++clock_ms);
    schedule();
    report(false, false);
    match(1);
    remote_action(&app, UI_ADD, 0, ++clock_ms);
    schedule();
    schedule();
    remote_action(&app, UI_PICK, 2, ++clock_ms);
    schedule();
    match(2);
    for (unsigned i = 0; i < 10; ++i) {
        remote_link_t old = app.session.link;
        report(true, false); /* A retired DJI callback is not GoPro telemetry. */
        assert(!remote_confirmed(&app.session, clock_ms));
        remote_record(&app, ++clock_ms);
        schedule();
        assert(remote_confirmed(&app.session, clock_ms));
        remote_record(&app, ++clock_ms);
        schedule();
        assert(gp_actions == (i+1)*2 && !gp_recording && !remote_confirmed(&app.session, clock_ms));
        remote_action(&app, UI_SWITCH, i%2, ++clock_ms);
        schedule();
        schedule();
        assert(!app.verified && !gp_open);
        report(false, false);
        match(i%2);
        /* Stale ticket with a still-fresh timestamp and reused conn_id. */
        remote_job_t stale = {.type=JOB_RECORD, .link=old,
            .ticket={.link=old, .id=100, .start=true, .created_ms=clock_ms}};
        assert(remote_ble_submit(&stale));
        schedule();
        assert(started == 20 && gp_actions == (i+1)*2);
        remote_action(&app, UI_SWITCH, 2, ++clock_ms);
        schedule();
        schedule();
        match(2);
    }
    /* Poll failed on the worker. UI requested a switch before learning
     * about that failure. The pending close can never confirm handover. */
    gp_drop = true;
    run_step();
    remote_action(&app, UI_SWITCH, 0, ++clock_ms);
    remote_ble_poll(&app);
    schedule();
    assert(!claimed && !gp_open && app.page == PAGE_OFFLINE && app.session.uncertain);
    gp_drop = false;
    remote_action(&app, UI_RETRY, 0, ++clock_ms);
    schedule();
    match(2);
    late = true;
    remote_action(&app, UI_SWITCH, 0, ++clock_ms);
    schedule();
    assert(!claimed && !gp_open && app.page == PAGE_OFFLINE && app.session.uncertain);
    late = gp_recording = false;
    remote_action(&app, UI_RETRY, 0, ++clock_ms);
    schedule();
    match(2);
    gp_silent = true;
    remote_record(&app, ++clock_ms);
    schedule();
    assert(!claimed && !gp_open && app.page == PAGE_OFFLINE && app.session.uncertain);
    remote_action(&app, UI_RETRY, 0, ++clock_ms);
    schedule();
    match(2);
    assert(remote_confirmed(&app.session, clock_ms) && gp_actions == 21);
    puts("Remote transport (mock radio): 10 DJI/GoPro round trips, final shutter race and missing ACK without replay passed.");
    gp_silent = false;
    remote_record(&app, ++clock_ms);
    schedule();
    assert(!gp_recording);
    remote_action(&app, UI_ADD, 0, ++clock_ms);
    schedule();
    schedule();
    assert(remote_same_peer(app.found.peers[3], peers[3]));
    remote_action(&app, UI_PICK, 3, ++clock_ms);
    schedule();
    for (unsigned i = 0; i < 10; ++i) {
        assert(selected_nano && !app.verified && app.session.state.pairing_code == 4321);
        remote_record(&app, ++clock_ms);
        clock_ms += 125;
        schedule();
        assert(nano_actions == i*2 && !app.verified);
        nano_camera.phase = CAMERA_PHASE_READY;
        nano_camera.recording_valid = nano_camera.link_connected = true;
        notify_nano(++clock_ms);
        remote_ble_poll(&app);
        match(3);
        for (int key = 0; key < 2; ++key) {
            remote_record(&app, ++clock_ms);
            schedule();
            notify_nano(++clock_ms);
            remote_ble_poll(&app);
            assert(remote_confirmed(&app.session, clock_ms) == (key == 0));
        }
        remote_action(&app, UI_SWITCH, 0, ++clock_ms);
        schedule();
        schedule();
        assert(!selected_nano && !app.verified);
        nano_camera.recording = true;
        notify_nano(++clock_ms);
        remote_ble_poll(&app);
        assert(!app.verified);
        report(false, false);
        match(0);
        remote_action(&app, UI_SWITCH, 3, ++clock_ms);
        schedule();
        schedule();
    }
    assert(nano_actions == 20 && started == 20 && gp_actions == 22);
    puts("Remote transport (mock radio): 10 Action 2/Nano round trips, pairing guard and stale pushes passed.");
    remote_action(&app, UI_BACK, 0, ++clock_ms);
    schedule();
    for (unsigned trial = 0; trial < 3; ++trial) {
        rs_reject = trial == 0;
        rs_cancel = trial == 1;
        remote_action(&app, UI_ADD, 0, ++clock_ms);
        schedule();
        assert(app.page == PAGE_SCAN && app.found.count == 5);
        remote_action(&app, UI_PICK, 4, ++clock_ms);
        remote_action(&app, UI_DJI, 2, ++clock_ms);
        assert(app.page == PAGE_DJI && !claimed);
        remote_action(&app, UI_DJI, 1, ++clock_ms);
        schedule();
        if (rs_cancel) schedule(); /* Drain the retired generation's queued close. */
        if (rs_reject) {
            remote_scene_t scene;
            remote_scene(&scene, &app, clock_ms, -1);
            bool rejected = false;
            for (unsigned j = 0; j < scene.count; ++j)
                rejected |= !strcmp(scene.elements[j].text, "相機已拒絕配對");
            assert(rejected);
        }
        assert(!app.verified && app.book.count == 4 && !rs_actions);
        if (trial < 2) assert(!selected_rs && !claimed && !protocol);
    }
    assert(app.session.state.pairing_code == 1420 && selected_rs && rs_pairings == 3);
    for (unsigned i = 0; i < 10; ++i) {
        assert(!app.verified && protocol && !selected_nano && !gp_open);
        if (i) assert(!app.session.state.pairing_code);
        remote_record(&app, ++clock_ms);
        schedule();
        assert(rs_actions == i * 2);
        rs_notify();
        remote_ble_poll(&app);
        match(4);
        assert(app.book.count == 5 && app.session.state.battery_valid);
        for (unsigned key = 0; key < 2; ++key) {
            remote_record(&app, ++clock_ms);
            schedule();
            assert(app.session.feedback.pending);
            ++clock_ms;
            rs_notify();
            remote_ble_poll(&app);
            assert(remote_confirmed(&app.session, clock_ms) == (key == 0));
        }
        remote_action(&app, UI_SWITCH, 2, ++clock_ms);
        schedule();
        schedule();
        match(2);
        assert(!protocol && !selected_rs);
        rs_notify();
        remote_ble_poll(&app);
        match(2);
        remote_action(&app, UI_SWITCH, 4, ++clock_ms);
        schedule();
        schedule();
    }
    assert(rs_actions == 20 && rs_pairings == 3 && rs_reopens == 10);
    rs_notify();
    remote_ble_poll(&app);
    late = true;
    remote_action(&app, UI_SWITCH, 2, ++clock_ms);
    schedule();
    assert(app.session.uncertain && !claimed && !gp_open && app.page == PAGE_OFFLINE);
    late = false;
    remote_action(&app, UI_RETRY, 0, ++clock_ms);
    schedule();
    rs_notify();
    remote_ble_poll(&app);
    match(4);
    rs_timeout = true;
    remote_record(&app, ++clock_ms);
    schedule();
    assert(app.session.uncertain && !claimed && !protocol && rs_actions == 21);
    puts("Remote transport (mock radio): 10 R SDK/GoPro round trips, rejection, cancel and lost ACK passed.");
    return 0;
}
