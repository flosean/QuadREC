#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#define RR_CONTROLLER_HOST_TEST
#define RR_ACTION2_HOST_TEST
#include "camera_controller_test_platform.h"
#include "camera/dji/dji_action2_status.h"
#include "camera/dji/action2_profiles.h"

#define ESP_ERR_INVALID_SIZE 0x104
#undef ESP_LOGI
static void ESP_LOGI(const char *tag, const char *format, ...) { (void)tag; (void)format; }
#define esp_err_to_name(err) "mock"
#define ESP_LOG_BUFFER_HEX_LEVEL(...) ((void)0)
controller_ble_profile_t s_ble_profile = {.conn_id = 4, .notify_char_handle = 10,
    .write_char_handle = 20, .remote_bda = {1,2,3,4,5,6}};
static void (*notify)(const uint8_t *, size_t);
static void (*disconnect_cb)(void), (*worker)(void *);
static uint32_t tick = UINT32_MAX - 1000;
static unsigned cycles, starts, stops, switches, sessions;
static uint16_t pair_seq, mode_seq, record_seq;
static uint8_t camera_mode, status, after_switch;
static bool reject_write, fail_commit;
static bool silent_link, heartbeat_only, fail_close;
static unsigned close_count;
static enum { SPACE_OK, SPACE_FULL, SPACE_FAILED, SPACE_SILENT, SPACE_INVALID } space_result;
static unsigned space_reads;
static bool simulate_boot;
static uint8_t staged[sizeof(action2_profiles_t)], persisted[sizeof(action2_profiles_t)];
static uint8_t factory[6] = {1,2,3,4,5,6};
static int esp_efuse_mac_get_default(uint8_t *mac) { memcpy(mac, factory, 6); return ESP_OK; }
static unsigned profile_writes;
static uint8_t switched_mode;
static enum { MODE_OK, MODE_WRITE_FAILED, MODE_REJECTED } mode_error;
static jmp_buf pause_worker;

TickType_t xTaskGetTickCount(void) { return tick; }
int64_t esp_timer_get_time(void) { return (int64_t)tick * 1000; }
connect_state_t connect_logic_get_state(void) { return BLE_CONNECTED; }
int connect_logic_ble_disconnect(void) {
    ++close_count;
    if (fail_close) return -1;
    disconnect_cb();
    return 0;
}
void ble_get_diagnostics(ble_diagnostics_t *d) { *d = (ble_diagnostics_t){.address_type=1, .rssi=-60}; }
void ble_set_reconnect_target(const uint8_t *p, uint8_t type) {
    assert((!memcmp(p, s_ble_profile.remote_bda, 6) && type == 1) ||
           (simulate_boot && p[0] == 99 && type == 0));
}
static void ble_set_notify_callback(void (*cb)(const uint8_t *, size_t)) { notify = cb; }
static void ble_set_state_callback(void (*cb)(void)) { disconnect_cb = cb; }
static unsigned debug_read_count;
static int ble_read(uint16_t conn, uint16_t h) { assert(conn == 4 && (h == 10 || h == 20)); ++debug_read_count; return ESP_OK; }
static int ble_register_notify(uint16_t conn, uint16_t h) { assert(conn == 4 && h == 20); return ESP_OK; }
static int ble_write_with_response(uint16_t conn, uint16_t h, const uint8_t *p, size_t n) {
    assert(conn == 4 && h == 10 && n == 2 && p[0] == 1 && p[1] == 0);
    return ESP_OK;
}
int nvs_open(const char *name, int access, nvs_handle_t *h) {
    assert(!strcmp(name, "camlink")); *h = 1;
    return access == NVS_READWRITE || simulate_boot ? ESP_OK : ESP_FAIL;
}
void nvs_close(nvs_handle_t h) { assert(h == 1); }
int nvs_commit(nvs_handle_t h) {
    assert(h == 1);
    if (fail_commit) return ESP_FAIL;
    memcpy(persisted, staged, sizeof(staged));
    return ESP_OK;
}
int nvs_set_blob(nvs_handle_t h, const char *key, const void *p, size_t n) {
    assert(h == 1 && !strcmp(key, "a2_list_v1") && n == sizeof(staged));
    assert(!memcmp((const uint8_t *)p + 1, s_ble_profile.remote_bda, 6) && ((const uint8_t *)p)[7] == 1);
    ++profile_writes;
    memcpy(staged, p, n);
    return ESP_OK;
}
int nvs_get_blob(nvs_handle_t h, const char *key, void *p, size_t *n) {
    assert(h == 1);
    if (!strcmp(key, "a2_list_v1") && persisted[0] && *n == sizeof(persisted)) {
        memcpy(p, persisted, *n);
        return ESP_OK;
    }
    if (!strcmp(key, "a2_mac") && *n == 6) {
        memset(p, 99, 6);
        return ESP_OK;
    }
    return ESP_ERR_NVS_NOT_FOUND;
}
static int nvs_get_u8(nvs_handle_t h, const char *key, uint8_t *p) {
    assert(h == 1 && !strcmp(key, "a2_type"));
    *p = 0;
    return ESP_OK;
}
BaseType_t xTaskCreate(void (*task)(void *), const char *name, unsigned stack, void *arg,
                       unsigned priority, TaskHandle_t *handle) {
    (void)stack; (void)priority;
    assert(!strcmp(name, "action2_keepalive") && !arg);
    *handle = &cycles;
    worker = task;
    return pdPASS;
}
void vTaskDelete(TaskHandle_t task) { assert(!task); }

/* All input goes through the installed BLE callback, including fragmented frames. */
static void reply(uint8_t src, uint8_t dest, uint16_t seq, uint16_t cmd, const uint8_t *p, size_t n)
{
    uint8_t frame[64];
    size_t len = duml_build(frame, sizeof(frame), src, dest, seq, 0xc0, (uint8_t)(cmd >> 8), (uint8_t)cmd, p, n);
    assert(len && notify);
    notify(frame, 7); notify(frame + 7, len - 7);
}
static void push_status(uint8_t raw);
static uint16_t query_seq;
static bool delay_identity, identity_pending;
static unsigned skip_identity;
static uint8_t expected_sender = 0x53;
static uint16_t identity_seq;
static const uint8_t identity[] = {0, 0xff, 'T', 'W', 0};
void vTaskDelay(TickType_t ms)
{
    tick += ms;
    if (identity_pending) {
        identity_pending = false;
        reply(7, 2, identity_seq, 0x0719, identity, sizeof(identity));
    }
    if (ms == 250 && after_switch) push_status(after_switch);
    if (ms == 500 && --cycles == 0) longjmp(pause_worker, 1);
}
static int ble_write_without_response(uint16_t conn, uint16_t h, const uint8_t *p, size_t n)
{
    duml_frame_t f = {0};
    assert(conn == 4 && h == 20 && duml_parse(p, n, &f));
    unsigned cmd = ((unsigned)f.command_set << 8) | f.command_id;
    if (silent_link) {
        assert(cmd != 0x0202 && cmd != 0x0745);
        if (heartbeat_only && cmd == 0) {
            const uint8_t ok = 0;
            reply(0x28, 0x53, f.sequence, 0, &ok, 1);
        }
        return ESP_OK; /* No-response writes can queue even after power loss. */
    }
    if (cmd == 0x0719) {
        assert(p[4] == 2 && p[5] == 7);
        if (skip_identity) { --skip_identity; return ESP_OK; }
        if (delay_identity) {
            identity_pending = true;
            identity_seq = f.sequence;
        } else reply(7, 2, f.sequence, 0x0719, identity, sizeof(identity));
        return ESP_OK;
    }
    assert(p[4] == expected_sender);
    if (f.command_set == 2) assert(p[5] == 1);
    switch (cmd) {
    case 0x0745: {
        uint8_t expected[15];
        assert(action2_device_id(factory, expected));
        assert(f.payload_length == 21 && f.payload[0] == 15 && !memcmp(f.payload + 1, expected, 15));
        assert(f.payload[16] == 4 && !memcmp(f.payload + 17, "5160", 4));
        ++sessions; pair_seq = f.sequence; break;
    }
#ifdef QUADREC_SELECTED_LINK
    case 0x0746:
        assert(f.flags == 0xc0 && f.payload_length == 1 && f.payload[0] == 1 && f.receiver == 7);
        return reject_write ? ESP_FAIL : ESP_OK;
#endif
    case 0x002b: case 0: break;
    case 0x0270:
        assert(f.flags == 0x20 && f.payload_length == 1 && *f.payload == 1);
        query_seq = f.sequence;
        if (status) {
            const uint8_t data[6] = {0, status};
            reply(1, 0x53, query_seq, 0x0270, data, sizeof(data));
        }
        break;
    case 0x02eb: {
        assert(f.flags == 0x20 && f.payload_length == 13 && f.payload[0] == 6);
        mode_seq = f.sequence;
        if (mode_error == MODE_WRITE_FAILED) return ESP_FAIL;
        if (mode_error == MODE_REJECTED) {
            const uint8_t error = 0xe0;
            reply(1, 0x53, f.sequence, 0x02eb, &error, 1);
            break;
        }
        const uint8_t data[10] = {[9] = camera_mode};
        if (camera_mode) reply(1, 0x53, f.sequence, 0x02eb, data, sizeof(data));
        break;
    }
    case 0x0219: {
        const uint8_t data[] = {0, 0x41, 6};
        assert(f.flags == 0x20 && f.payload_length == 1 && *f.payload == 1);
        reply(1, 0x53, f.sequence, 0x0219, data, sizeof(data));
        break;
    }
    case 0x0271: {
        uint8_t data[18] = {[3]=0xfa, [6]=0xe0, [7]=0x2e, [14]=0xd2, [15]=4};
        assert(f.flags == 0x20 && !f.payload_length);
        ++space_reads;
        if (space_result == SPACE_FULL) data[6] = data[7] = 0;
        if (space_result == SPACE_FAILED) return ESP_FAIL;
        if (space_result == SPACE_SILENT) break;
        if (space_result == SPACE_INVALID) data[7] = 0xff;
        reply(1, 0x53, f.sequence, 0x0271, data, sizeof(data));
        break;
    }
    case 0x0d02: {
        const uint8_t data[22] = {[2]=0x1b, [3]=0x10, [6]=0x99, 0xfd, 0xff, 0xff, [18]=0xfb, 0xff, [21]=87};
        assert(p[5] == 5 && f.payload_length == 4);
        reply(5, 0x53, f.sequence, 0x0d02, data, sizeof(data));
        break;
    }
    case 0x02e1:
        assert(f.flags == 0x40 && f.payload_length == 1 && *f.payload == A2_VIDEO);
        ++switches;
        if (reject_write) return ESP_FAIL;
        camera_mode = switched_mode;
        break;
    case 0x0202:
        assert(f.flags == 0x40 && f.payload_length == 1 && *f.payload <= 1);
        record_seq = f.sequence;
        if (*f.payload) ++starts; else ++stops;
        break;
    default: assert(0);
    }
    return ESP_OK;
}

#include "camera/dji/dji_action2.c"

static void push_status(uint8_t raw)
{
#ifdef QUADREC_SELECTED_LINK
    uint8_t previous = status;
    status = raw;
    query_status();
    status = previous;
#else
    const uint8_t data[6] = {0, raw};
    reply(1, 0x53, 9, 0x0270, data, sizeof(data));
#endif
}

#ifdef QUADREC_SELECTED_LINK
static unsigned samples;
static uint32_t sample_ms;
static void observed(uint32_t when)
{
    assert(dji_action2_is_ready());
    sample_ms = when;
    ++samples;
}
#endif

static dji_action2_state_t state(void) {
    dji_action2_state_t c;
    dji_action2_get_state(&c);
    return c;
}
static void run_worker(unsigned count)
{
    cycles = count;
    if (!setjmp(pause_worker)) worker(NULL);
    assert(cycles == 0);
}

#ifndef QUADREC_SELECTED_LINK
static bool allow_ground, veto_final, late_reply;
static bool idle_policy(bool confirm)
{
    if (confirm && late_reply) push_status(1);
    return allow_ground && !(confirm && veto_final);
}

static void test_idle_recovery(void)
{
    const uint8_t paired[] = {0,1};
    dji_action2_reset();
    expected_sender = 0x53;
    skip_identity = 0;
    assert(dji_action2_begin_selected() == ESP_OK);
    reply(7, 0x53, pair_seq, 0x0745, paired, sizeof(paired));
    dji_action2_set_idle_policy(idle_policy);
    unsigned before = close_count;
    silent_link = allow_ground = true;
    run_worker(9); /* No confirmed initial standby yet. */
    const uint8_t protected_states[] = {0x41,0x81,0xc1,0xff};
    for (size_t i = 0; i < sizeof(protected_states); ++i) {
        push_status(protected_states[i]);
        run_worker(10);
    }
    push_status(1);
    allow_ground = false; run_worker(10); allow_ground = true;
    heartbeat_only = true; run_worker(12); heartbeat_only = false;
    veto_final = true; run_worker(8); veto_final = false;
    late_reply = true; run_worker(8); late_reply = false;
    assert(close_count == before && dji_action2_is_ready());
    fail_close = true; run_worker(8); fail_close = false;
    assert(close_count == before + 1 && !s_idle_closing && dji_action2_is_ready());
    tick = UINT32_MAX - 1400;
    push_status(1);
    uint32_t start = tick;
    cycles = 9;
    if (!setjmp(pause_worker)) worker(NULL);
    assert(tick - start == 3000 && close_count == before + 2 && !dji_action2_is_ready());
    silent_link = false;
    assert(dji_action2_begin_selected() == ESP_OK);
    reply(7, 0x53, pair_seq, 0x0745, paired, sizeof(paired));
    push_status(1);
    assert(state().recording_valid);
    disconnect_cb();
    worker(NULL);
    puts("Action 2 idle recovery: 3 s silence, live heartbeat, busy states, close failure and wrap passed.");
}
#endif

static void storage_limits(void)
{
    action2_status_t info = {.has_mode = true, .mode = A2_VIDEO};
    camera_snapshot_t v;
    /* Independent 02/71 example from FPVShutter, see docs/action2.md. */
    uint8_t data[] = {0, 1, 0x21, 0x59, 0, 0, 0xa8, 0x2b, 0, 0, 0, 0, 0, 0, 0xe4, 2, 0, 0};
    duml_frame_t f = {.command_id = A2_SPACE, .payload = data, .payload_length = sizeof(data)};
    info.space_query.pending = true;
    assert(action2_read_reply(&info, &f, 0));
    action2_snapshot(&info, 0, true, &v);
    assert(v.remain_time_valid && v.remain_time == 740 && v.remain_capacity == 11176 && v.total_capacity == 22817);
    action2_snapshot(&info, 0, false, &v);
    assert(!v.remain_time_valid && !v.remain_capacity_valid && !v.total_capacity_valid);
    data[7] = 0xff; /* free > total */
    info.space_query.pending = true;
    assert(!action2_read_reply(&info, &f, 1));
    data[6] = data[7] = 0;
    memset(data + 14, 0xff, 4);
    info.space_query.pending = true;
    assert(action2_read_reply(&info, &f, 2));
    action2_snapshot(&info, 2, true, &v);
    assert(v.storage_valid && v.storage == 1 && !v.remain_time_valid && v.remain_capacity_valid && !v.remain_capacity);
}

int main(void)
{
    uint8_t probe[] = {0, 0xff, 'U', 'S', 0};
    for (uint8_t a = 'A'; a <= 'Z'; ++a) {
        for (uint8_t b = 'A'; b <= 'Z'; ++b) {
            probe[2] = a; probe[3] = b;
            assert(action2_remote_reply(probe, sizeof(probe)));
        }
    }
    assert(!action2_remote_reply(probe, 4));
    probe[2] = 0;
    assert(!action2_remote_reply(probe, 5));
    probe[2] = 'j'; probe[3] = 'p';
    assert(action2_remote_reply(probe, 5));
    probe[0] = 1;
    assert(!action2_remote_reply(probe, 5));
    probe[0] = 0; probe[4] = 1;
    assert(!action2_remote_reply(probe, 5));
    storage_limits();
    uint8_t id[15], other[15];
    assert(action2_device_id(factory, id));
    factory[0]++;
    assert(action2_device_id(factory, other) && memcmp(id, other, 15));
    factory[0]--;
    assert(action2_device_id(factory, other) && !memcmp(id, other, 15));
    assert(!action2_device_id((uint8_t[6]){0}, other));
    dji_action2_init(NULL);
    delay_identity = true;
    TickType_t before_probe = tick;
    assert(dji_action2_begin_session() == ESP_OK && state().stage == DJI_ACTION2_WAITING_APPROVAL);
    assert(debug_read_count == 2);
    assert(tick - before_probe == 200 + 20 + 120 && !identity_pending);
    delay_identity = false;
    const uint8_t paired[] = {0,1}, ok = 0;
    fail_commit = true;
    reply(7, 0x53, pair_seq, 0x0745, paired, sizeof(paired));
    assert(state().profile_save_error);
    fail_commit = false;
    remember_profile();
    assert(!state().profile_save_error);
    assert(dji_action2_is_ready() && worker && !state().recording_valid);
    assert(dji_action2_set_recording(true, false) != ESP_OK);
    const uint8_t photo[10] = {[9]=A2_PHOTO};
    assert(poll_info(A2_MODE, false));
    reply(1, 0x53, (uint16_t)(mode_seq - 1), 0x02eb, photo, sizeof(photo));
    reply(5, 0x53, mode_seq, 0x02eb, photo, sizeof(photo));
    reply(1, 2, mode_seq, 0x02eb, photo, sizeof(photo));
    assert(!state().snapshot.mode_valid);
    tick += 1500;
    reply(1, 0x53, mode_seq, 0x02eb, photo, sizeof(photo));
    assert(!state().snapshot.mode_valid);
    camera_mode = A2_VIDEO; status = 1;
    run_worker(4);
    dji_action2_state_t c = state();
    camera_snapshot_t v = c.snapshot;
    assert(c.recording_valid && !c.recording && !c.saving && v.mode_valid && v.video_mode);
    assert(v.parameters_valid && !strcmp(v.parameters, "4K60 4:3"));
    assert(v.total_capacity_valid && v.total_capacity == 64000 && v.remain_capacity_valid && v.remain_capacity == 12000);
    assert(v.remain_time_valid && v.remain_time == 1234 && v.storage_valid && !v.storage);
    assert(c.battery_valid && v.battery == 87 && v.battery_mv_valid && v.battery_mv == 4123);
    assert(v.battery_temp_valid && v.battery_temp_c10 == -5 && v.battery_ma_valid && v.battery_ma == -615);
    tick += 4000; push_status(1);
    assert(!state().snapshot.mode_valid && !state().snapshot.parameters_valid && state().snapshot.total_capacity_valid);
    tick += 2000;
    assert(!state().snapshot.total_capacity_valid && state().battery_valid);
    tick += 3500;
    assert(!state().recording_valid && !state().battery_valid && !state().snapshot.battery_mv_valid);
    push_status(0x41);
    assert(state().snapshot.starting && !state().recording_valid && dji_action2_set_recording(true, true) != ESP_OK);
    tick += 5000;
    assert(!state().snapshot.starting);
    push_status(1);
    /* A rejected query in the same millisecond must not reuse a prior video reply. */
    assert(poll_info(A2_MODE, false) && state().snapshot.video_mode);
    space_result = SPACE_FAILED;
    assert(dji_action2_set_recording(true, false) != ESP_OK && !starts);
    space_result = SPACE_INVALID;
    assert(dji_action2_set_recording(true, false) != ESP_OK && !starts);
    space_result = SPACE_FULL;
    assert(dji_action2_set_recording(true, false) != ESP_OK && !starts && state().snapshot.storage == 1);
    space_result = SPACE_OK;
    assert(poll_info(A2_SPACE, false));
    camera_mode = 0xff;
    assert(dji_action2_set_recording(true, false) != ESP_OK && !starts);
    camera_mode = 0; /* Known mode must not silently fall back when the read times out. */
    assert(dji_action2_set_recording(true, false) != ESP_OK && !starts);
    camera_mode = A2_PHOTO;
    assert(dji_action2_set_recording(true, false) != ESP_OK && !switches && !starts);
    assert(state().snapshot.photo_mode && !state().snapshot.parameters_valid);
    reject_write = true;
    assert(dji_action2_set_recording(true, true) != ESP_OK && switches == 1 && !starts);
    reject_write = false; switched_mode = A2_PHOTO; after_switch = 1;
    assert(dji_action2_set_recording(true, true) != ESP_OK && switches == 2 && !starts);
    switched_mode = 0; /* Fresh idle status, but no mode readback. */
    assert(dji_action2_set_recording(true, true) != ESP_OK && switches == 3 && !starts);
    camera_mode = A2_PHOTO; switched_mode = A2_VIDEO; after_switch = 0; /* Video, but no fresh idle. */
    assert(dji_action2_set_recording(true, true) != ESP_OK && switches == 4 && !starts);
    camera_mode = A2_PHOTO; after_switch = 1;
    space_result = SPACE_SILENT;
    assert(dji_action2_set_recording(true, true) != ESP_OK && switches == 5 && !starts);
    camera_mode = A2_PHOTO;
    space_result = SPACE_FULL;
    assert(dji_action2_set_recording(true, true) != ESP_OK && switches == 6 && !starts);
    assert(state().snapshot.video_mode && state().snapshot.storage == 1);
    space_result = SPACE_OK;
    assert(poll_info(A2_SPACE, false) && dji_action2_set_recording(true, true) == ESP_OK && starts == 1);
    assert(state().command_pending && !state().recording_valid);
    reply(1, 0x53, (uint16_t)(record_seq - 1), 0x0202, &ok, 1);
    reply(5, 0x53, record_seq, 0x0202, &ok, 1);
    assert(state().command_pending);
    reply(1, 0x53, record_seq, 0x0202, &ok, 1);
    assert(!state().command_pending && !state().recording_valid);
    push_status(0x41);
    assert(state().snapshot.starting && !state().recording_valid && !state().recording);
    push_status(0x81);
    assert(state().recording && state().recording_valid && !state().snapshot.starting);
    assert(!state().snapshot.remain_capacity_valid && !state().snapshot.remain_time_valid);
    status = 0x81;
    unsigned recording_reads = space_reads;
    run_worker(4);
    assert(space_reads > recording_reads && state().snapshot.remain_capacity == 12000);
    assert(state().snapshot.remain_capacity_valid && state().snapshot.remain_time_valid);
    space_result = SPACE_SILENT;
    run_worker(16);
    assert(state().recording_valid && !state().snapshot.remain_capacity_valid && !state().snapshot.remain_time_valid);
    space_result = SPACE_OK;
    run_worker(4);
    assert(state().snapshot.remain_capacity_valid && state().snapshot.remain_time_valid);
    push_status(1);
    assert(!state().snapshot.remain_capacity_valid && !state().snapshot.remain_time_valid);
    push_status(0x81);
    camera_mode = A2_PHOTO;
    assert(poll_info(A2_MODE, false));
    unsigned prior_reads = space_reads;
    space_result = SPACE_FAILED;
    assert(dji_action2_set_recording(false, true) == ESP_OK && stops == 1 && switches == 6);
    assert(space_reads == prior_reads);
    space_result = SPACE_OK;
    assert(dji_action2_set_recording(false, true) != ESP_OK && stops == 1);
    status = 0;
    run_worker(7);
    assert(!state().command_pending && state().last_command_result == -3 && stops == 1);
    push_status(0xc1);
    assert(state().saving && dji_action2_set_recording(true, true) != ESP_OK);
    disconnect_cb();
    assert(!state().recording_valid && !state().snapshot.mode_valid && !state().battery_valid);
    /* Only silence after a successfully submitted query permits the legacy
     * 02/70 fallback, and only with automatic mode switching disabled. */
    dji_action2_reset();
    debug_read_count = 0;
    assert(dji_action2_begin_session() == ESP_OK);
#ifdef QUADREC_SELECTED_LINK
    assert(debug_read_count == 2);
#else
    assert(debug_read_count == 0);
#endif
    reply(7, 0x53, pair_seq, 0x0745, paired, sizeof(paired));
    push_status(1);
    mode_error = MODE_WRITE_FAILED;
    assert(dji_action2_set_recording(true, false) != ESP_OK && starts == 1 && !state().command_pending);
    mode_error = MODE_REJECTED;
    assert(dji_action2_set_recording(true, false) != ESP_OK && starts == 1 && !state().command_pending);
    mode_error = MODE_OK;
    camera_mode = 0xff;
    assert(dji_action2_set_recording(true, false) != ESP_OK);
    camera_mode = 0;
    assert(dji_action2_set_recording(true, true) != ESP_OK && starts == 1);
    space_result = SPACE_SILENT;
    assert(dji_action2_set_recording(true, false) == ESP_OK && starts == 2 && switches == 6);
    space_result = SPACE_OK;
    /* A silent DUML session gets one recovery attempt, then a BLE reconnect.
     * Neither operation retries the unacknowledged start. */
    unsigned previous = sessions;
    cycles = 42;
    if (!setjmp(pause_worker)) worker(NULL);
    assert(cycles == 2 && sessions == previous + 1 && !dji_action2_is_ready());
    assert(starts == 2 && stops == 1 && !state().command_pending);
    simulate_boot = true;
    memset(persisted, 0, sizeof(persisted));
    dji_action2_load_profile();
    assert(s_mac[0] == 99 && !s_address_type);
    unsigned baseline = profile_writes;
#ifdef QUADREC_SELECTED_LINK
    assert(dji_action2_idle());
    dji_action2_observe(observed);
#endif
    for (int i = 0; i < 3; ++i) {
        dji_action2_reset();
        assert(dji_action2_begin_selected() == ESP_OK);
        push_status(1);
#ifdef QUADREC_SELECTED_LINK
        reply(1, 0x53, pair_seq, 0x0745, paired, sizeof(paired));
        reply(7, 2, pair_seq, 0x0745, paired, sizeof(paired));
        reply(7, 0x53, (uint16_t)(pair_seq - 1), 0x0745, paired, sizeof(paired));
        assert(!dji_action2_is_ready());
        if (i) {
            uint8_t bytes[32], yes = 1;
            size_t n = duml_build(bytes, sizeof(bytes), 7, 0x53, 42, 0x40, 7, 0x46, &yes, 1);
            assert(n);
            reject_write = true;
            notify(bytes, n);
            assert(!dji_action2_is_ready());
            reject_write = false;
            notify(bytes, n);
        } else
#endif
        reply(7, 0x53, pair_seq, 0x0745, paired, sizeof(paired));
#ifdef QUADREC_SELECTED_LINK
        assert(!samples && !dji_action2_idle());
        tick += 50;
        push_status(0x41);
        assert(samples == 1 && sample_ms == tick && !state().recording_valid);
        uint16_t older = query_seq;
        tick += 20;
        push_status(0x81);
        assert(samples == 2 && sample_ms == tick && state().recording);
        const uint8_t standby_reply[] = {0, 1, 0, 0, 0, 0};
        reply(1, 0x53, older, 0x0270, standby_reply, sizeof(standby_reply));
        reply(1, 0x53, query_seq, 0x0270, standby_reply, sizeof(standby_reply));
        assert(state().recording && samples == 2);
        uint32_t received = sample_ms;
        tick += 150;
        assert(state().recording_valid && samples == 2 && sample_ms == received);
        assert(profile_writes == baseline);
        disconnect_cb();
        assert(!dji_action2_idle());
        worker(NULL);
        assert(dji_action2_idle());
        samples = 0;
        continue;
#else
        assert(!dji_action2_confirm_selected() && profile_writes == baseline);
        if (i) {
            fail_commit = i == 1;
            push_status(1);
            assert(dji_action2_confirm_selected());
            ++baseline;
            assert(profile_writes == baseline && state().profile_save_error == fail_commit);
        }
        disconnect_cb();
        dji_action2_load_profile();
        assert(s_mac[0] == (i == 2 ? 1 : 99) && s_address_type == (i == 2));
#endif
    }
    unsigned initial_starts = starts, initial_stops = stops;
    for (unsigned round = 0; round < 1000; ++round) {
        dji_action2_reset();
        skip_identity = round % 3;
        expected_sender = skip_identity == 2 ? 2 : 0x53;
        unsigned prior_sessions = sessions;
        assert(dji_action2_begin_selected() == ESP_OK && sessions == prior_sessions + 1);
        assert(state().link.probes == (round % 3 ? 2U : 1U));
        reply(7, 2, 0, 0x0719, identity, sizeof(identity)); /* too late to change sender */
        reply(7, expected_sender, pair_seq, 0x0745, paired, sizeof(paired));
        assert(dji_action2_is_ready() && state().link.sender == expected_sender);
        disconnect_cb();
        worker(NULL);
        assert(!dji_action2_is_ready() && !state().link.sender);
    }
#ifndef QUADREC_SELECTED_LINK
    test_idle_recovery();
#endif
    assert(starts == initial_starts && stops == initial_stops);
    /* Persist, reorder, power cycle, and only then evict the least recent. */
    for (unsigned i = 1; i <= 5; ++i) {
        s_ble_profile.remote_bda[0] = (uint8_t)i;
        remember_profile();
    }
    assert(state().link.saved_count == 5 && action2_profiles_valid(&s_profiles));
    unsigned writes = profile_writes;
    remember_profile();
    assert(profile_writes == writes);
    s_ble_profile.remote_bda[0] = 1;
    remember_profile();
    s_ble_profile.remote_bda[0] = 6;
    fail_commit = true;
    remember_profile();
    assert(state().profile_save_error && s_profiles.peer[0][0] == 1 && s_profiles.peer[4][0] == 2);
    fail_commit = false;
    remember_profile();
    dji_action2_load_profile();
    uint8_t address[6], type;
    assert(dji_action2_get_profile(address, &type) && address[0] == 6 && type == 1);
    assert(dji_action2_alternate(1, address, &type) && address[0] == 1);
    assert(dji_action2_alternate(4, address, &type) && address[0] == 3);
    assert(!dji_action2_alternate(5, address, &type));
    assert(s_profiles.count == 5 && action2_profiles_valid(&s_profiles));
    persisted[0] = 6;
    dji_action2_load_profile();
    assert(!s_remembered && state().profile_save_error);
    puts("1000 simulated Action 2 reconnects, identity retry and fallback passed.");
    puts("Action 2 session, DUML telemetry, expiry, mode readback, REC confirmation and STOP guards passed.");
    return 0;
}
