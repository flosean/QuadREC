#include "simulation.h"
#include "remote_display.h"
#include "lvgl.h"
#include <stdio.h>

static remote_app_t app;
static remote_scene_t scene;
static uint32_t now;
static bool key, pulse;
static uint32_t pressed;
static uint32_t millis(void) { return now; }

static const remote_peer_t sample[] = {
    {CAMERA_PROTOCOL_DJI_ACTION2, {0x02, 0, 0, 1, 0x7a, 0x21}, 0},
    {CAMERA_PROTOCOL_GOPRO,       {0x02, 0, 0, 2, 0x4d, 0x13}, 0},
    {CAMERA_PROTOCOL_DJI_RSDK,    {0x02, 0, 0, 3, 0x03, 0x54}, 1},
    {CAMERA_PROTOCOL_DJI_ACTION2, {0x02, 0, 0, 4, 0x2f, 0x49}, 0},
    {CAMERA_PROTOCOL_DJI_NANO,    {0x02, 0, 0, 5, 0x55, 0x82}, 1},
};
static struct {
    bool recording, saving, full, photo;
    uint32_t changed;
    uint32_t preset, fps, stabilizer;
} device[5];
static remote_job_t job;
static bool busy, acked, connected, dirty;
static remote_link_t active;
static unsigned camera;
static uint32_t began, reported, drawn;

static bool save_book(const uint8_t data[REMOTE_BOOK_SIZE])
{
    /* No system files or previous simulator runs affect a demo. */
    remote_book_t check;
    return remote_restore(&check, data, REMOTE_BOOK_SIZE);
}

static bool post(const remote_job_t *j)
{
    if (busy && j->type != JOB_CLOSE && job.type != JOB_SCAN) return false;
    job = *j;
    began = now;
    busy = true;
    acked = false;
    return true;
}

/* Synthetic IDs and combinations exist only in this test transport. */
static remote_options_t choices(void)
{
    if (camera == 1) {
        remote_options_t menu = {.count = 3, .items = {
            {.key = OPTION_PRESET, .writable = true, .current = device[camera].preset, .count = 3,
             .values = {{41, "FPV"}, {82, "Cinema"}, {123, "Slow Motion"}}},
            {.key = OPTION_FPS, .writable = true, .current = device[camera].fps, .count = 3,
             .values = {{24, "24 FPS"}, {30, "30 FPS"}, {60, "60 FPS"}}},
            {.key = OPTION_STABILIZATION, .writable = true, .current = device[camera].stabilizer, .count = 2,
             .values = {{0, "OFF"}, {1, "ON"}}}
        }};
        if (device[camera].preset == 123) {
            menu.items[1].count = 2;
            menu.items[1].values[0] = (remote_value_t){60, "60 FPS"};
            menu.items[1].values[1] = (remote_value_t){120, "120 FPS"};
        }
        return menu;
    }
    if (camera == 2)
        return (remote_options_t){.count = 1, .items = {{
            .key = OPTION_MODE, .writable = true, .current = device[camera].preset, .count = 2,
            .values = {{1,"Video"}, {2,"Slow Motion"}}
        }}};
    return (remote_options_t){0};
}

static void report(void)
{
    camera_controller_state_t c = {
        .phase = CAMERA_PHASE_READY, .protocol = active.peer.protocol, .link_connected = true,
        .recording_valid = true, .recording = device[camera].recording,
        .saving = device[camera].saving, .battery_valid = true,
    };
    camera_snapshot_t *v = &c.snapshot;
    v->valid = v->mode_valid = v->video_mode = v->parameters_valid = true;
    if (device[camera].photo) {
        v->photo_mode = true;
        v->video_mode = v->parameters_valid = false;
        c.recording_valid = active.peer.protocol == CAMERA_PROTOCOL_DJI_ACTION2;
    }
    v->battery = (uint8_t)(86 - camera * 5);
    v->remain_capacity_valid = v->remain_time_valid = true;
    v->remain_capacity = device[camera].full ? 0 : 18420;
    v->remain_time = device[camera].full ? 0 : 2568;
    v->storage_valid = true;
    v->storage = device[camera].full ? 1 : 0;
    c.warnings = camera_storage_warnings(c.protocol, v);
    if (v->storage == 1) c.warnings |= CAMERA_WARN_STORAGE_FULL;
    const char *size = camera == 1 && device[camera].preset == 41 ? "5.3K" : "4K";
    if (v->parameters_valid)
        snprintf(v->parameters, sizeof(v->parameters), "%s %u  16:9", size, (unsigned)device[camera].fps);
    v->record_time = (now - device[camera].changed) / 1000;
    v->record_time_valid = c.recording;
    bool first = !app.verified;
    static uint32_t sequence;
    remote_camera(&app, active, &c, (remote_stamp_t){now, ++sequence}, now);
    if (first) {
        remote_options_t menu = choices();
        remote_options(&app, active, &menu);
    }
    reported = now;
    dirty = false;
}

static void process(void)
{
    uint32_t elapsed = now - began;
    if (busy && job.type == JOB_CONNECT && job.link.peer.protocol == CAMERA_PROTOCOL_DJI_NANO && elapsed >= 120)
        app.session.state.pairing_code = 4321;
    if (busy && job.type == JOB_CONNECT && job.link.peer.protocol == CAMERA_PROTOCOL_DJI_RSDK &&
        !job.remembered && elapsed >= 120) app.session.state.pairing_code = 7305;
    if (busy && job.type == JOB_SCAN && elapsed >= 900) {
        remote_scan_t list = {.dji_candidates = true};
        for (unsigned i = 0; i < 5; ++i) {
            if (remote_find(&app.book, sample[i]) != REMOTE_NONE) continue;
            remote_peer_t peer = sample[i];
            if (peer.protocol == CAMERA_PROTOCOL_DJI_RSDK) peer.protocol = CAMERA_PROTOCOL_DJI_ACTION2;
            list.peers[list.count++] = peer;
        }
        busy = false;
        remote_discovered(&app, job.scan_id, &list, now);
    } else if (busy && job.type == JOB_CONNECT && elapsed >= 900) {
        busy = false;
        active = job.link;
        for (camera = 0; camera < 5; ++camera) if (remote_same_peer(active.peer, sample[camera])) break;
        connected = camera < 5;
        if (!connected) remote_lost(&app, active, now);
        dirty = true;
    } else if (busy && job.type == JOB_RECORD) {
        if (!acked && elapsed >= 100) {
            acked = true;
            remote_accepted(&app, job.ticket, true, now);
        }
        if (elapsed >= 600) {
            busy = false;
            if (job.ticket.start && job.auto_video) device[camera].photo = false;
            device[camera].recording = job.ticket.start;
            device[camera].saving = !job.ticket.start;
            device[camera].changed = now;
            dirty = true;
        }
    } else if (busy && job.type == JOB_SET && elapsed >= 550) {
        if (job.option == OPTION_PRESET || job.option == OPTION_MODE) {
            device[camera].preset = job.value;
            device[camera].fps = job.value == 82 ? 24 : job.value == 123 || job.value == 2 ? 120 : 60;
        } else if (job.option == OPTION_FPS) device[camera].fps = job.value;
        else if (job.option == OPTION_STABILIZATION) device[camera].stabilizer = job.value;
        remote_options_t readback = choices();
        remote_applied(&app, active, job.id, &readback, now);
        busy = false;
        dirty = true;
    } else if (busy && job.type == JOB_CLOSE && elapsed >= 250) {
        if (connected && dirty) report();
        busy = connected = false;
        remote_lost(&app, job.link, now);
    }
    if (!connected) return;
    if (device[camera].saving && now - device[camera].changed >= 950) {
        device[camera].saving = false;
        dirty = true;
    }
    if (dirty || now - reported >= 250) report();
}

static void boot(remote_book_t book)
{
    busy = connected = dirty = key = pulse = false;
    remote_app_init(&app, book, save_book, post, now);
    drawn = now - 50;
    sim_tick(now);
}

void sim_init(void)
{
    lv_tick_set_cb(millis);
    for (unsigned i = 0; i < 5; ++i) device[i].fps = 60;
    device[1].preset = 41;
    device[1].stabilizer = 1;
    device[2].preset = 1;
    remote_book_t book = remote_defaults();
    for (unsigned i = 0; i < 3; ++i) remote_remember(&book, sample[i]);
    book.entries[1].alias = 1;
    book.entries[2].alias = 2;
    remote_remember(&book, sample[0]);
    boot(book);
}

void sim_tick(uint32_t ms)
{
    now = ms;
    process();
    remote_button(&app, key || pulse, now);
    if (pulse && now - pressed >= 40) pulse = false;
    remote_tick(&app, now);
    if (!now || now - drawn >= 40 || scene.revision != app.revision || scene.asleep != app.screen.asleep) {
        remote_scene(&scene, &app, now, 78);
        remote_display_render(&scene);
        drawn = now;
    }
    lv_timer_handler();
}

void sim_key(bool down)
{
    /* A quick click can fit between two Windows timer messages. Keep it
     * for one debounce window, without changing the physical key driver. */
    if (down && !key) {
        pulse = true;
        pressed = now;
        remote_button(&app, true, now);
    }
    key = down;
}
void sim_pointer(bool down, int x, int y) { remote_pointer(&app, &scene, down, x, y, now); }
const remote_scene_t *sim_scene(void) { return &scene; }

void sim_event(int event)
{
    if (event == 'N') boot(remote_defaults());
    else if (event == 'R') boot(app.book);
    else if (event == 'S') {
        if (app.screen.asleep) remote_screen_wake(&app.screen, now);
        else app.screen.asleep = true;
    } else if (event == 'D' && connected) {
        connected = busy = false;
        remote_lost(&app, active, now);
    } else if (event == 'P' && connected && !busy && !device[camera].recording && !device[camera].saving) {
        device[camera].photo = !device[camera].photo;
        dirty = true;
    } else if (event == 'C' && connected && !device[camera].saving && !device[camera].photo &&
               (!device[camera].full || device[camera].recording)) {
        device[camera].recording = !device[camera].recording;
        device[camera].saving = !device[camera].recording;
        device[camera].changed = now;
        dirty = true;
    } else if (event == 'F' && connected) {
        device[camera].full = !device[camera].full;
        dirty = true;
    }
}

static void advance(uint32_t duration)
{
    for (uint32_t i = 0; i < duration; i += 5) sim_tick(now + 5);
}

static void tap(int x, int y)
{
    sim_pointer(true, x, y);
    advance(85);
    sim_pointer(false, x, y);
    advance(70);
}

static void press(void)
{
    sim_key(true);
    advance(85);
    sim_key(false);
    advance(65);
}

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)
int sim_check(void)
{
    sim_init();
    advance(880);
    press(); /* The down edge precedes actual connection by 20 ms. */
    advance(370);
    CHECK(app.verified && app.page == PAGE_HOME && !busy && !device[0].recording);
    CHECK(sim_capture("standby.bmp"));
    CHECK(sim_preview("preview.bmp"));
    tap(300, 408);
    CHECK(app.page == PAGE_SETTINGS);
    CHECK(sim_capture("settings.bmp"));
    tap(200, 400);
    CHECK(app.page == PAGE_HOME);
    press();
    CHECK(!remote_confirmed(&app.session, now));
    advance(12600);
    CHECK(remote_confirmed(&app.session, now));
    CHECK(sim_capture("recording.bmp"));
    CHECK(sim_preview("preview-recording.bmp"));
    press();
    advance(750);
    CHECK(app.session.state.saving);
    advance(1200);
    CHECK(!app.session.state.recording && !app.session.state.saving);
    tap(85, 410);
    CHECK(app.page == PAGE_CAMERAS);
    CHECK(sim_capture("cameras.bmp"));
    tap(135, 200);
    advance(1700);
    CHECK(app.verified && app.book.last == 1);
    CHECK(sim_capture("gopro.bmp"));
    tap(200, 310);
    CHECK(app.page == PAGE_CHOICES);
    CHECK(sim_capture("presets.bmp"));
    tap(230, 205);
    CHECK(app.applying);
    advance(650);
    CHECK(!app.applying && app.options.items[0].current == 82 && device[1].fps == 24);
    tap(310, 400);
    CHECK(app.page == PAGE_SETTINGS);
    CHECK(sim_capture("parameters.bmp"));
    tap(205, 196);
    CHECK(app.page == PAGE_CHOICES);
    tap(215, 312);
    advance(900);
    CHECK(app.options.items[1].current == 60);
    sim_event('D');
    advance(150);
    CHECK(app.page == PAGE_OFFLINE);
    CHECK(sim_capture("offline.bmp"));
    tap(240, 300);
    advance(1500);
    CHECK(app.verified && app.book.last == 1);
    sim_event('P');
    advance(150);
    press();
    CHECK(!busy && !device[1].recording && app.session.state.snapshot.photo_mode);
    sim_event('P');
    advance(2300);
    tap(82, 402);
    tap(334, 310);
    CHECK(app.page == PAGE_LOCAL);
    CHECK(sim_capture("local.bmp"));
    tap(232, 115);
    CHECK(app.book.brightness == 100);
    tap(232, 115);
    CHECK(app.book.brightness == 15 && sim_preview("dimmed.bmp"));
    tap(232, 115);
    tap(232, 115);
    CHECK(app.book.brightness == 70);
    tap(330, 310);
    CHECK(app.page == PAGE_TEST);
    for (int i = 0; i < 9; ++i) tap(72 + (i%3)*166, 65 + (i/3)*120);
    press();
    CHECK(app.test_keys == 1 && app.test_points == 511 && !busy);
    CHECK(sim_capture("diagnostics.bmp"));
    tap(210, 410);
    tap(95, 310);
    CHECK(app.locked && app.page == PAGE_HOME);
    sim_event('S');
    advance(90);
    CHECK(scene.asleep);
    tap(315, 405);
    CHECK(!scene.asleep && app.page == PAGE_HOME && app.locked);
    sim_event('S');
    advance(90);
    sim_key(true);
    sim_key(false);
    advance(850);
    CHECK(app.locked && !scene.asleep && remote_confirmed(&app.session, now));
    CHECK(sim_capture("locked.bmp"));
    press();
    advance(1850);
    sim_pointer(true, 260, 403);
    advance(1500);
    sim_pointer(false, 260, 403);
    advance(90);
    CHECK(!app.locked && !device[1].recording);
    sim_event('F');
    advance(200);
    CHECK(sim_capture("storage.bmp"));
    press();
    CHECK(!busy && !device[1].recording);
    sim_event('F');
    advance(2300);
    tap(325, 405);
    CHECK(app.page == PAGE_SETTINGS);
    sim_event('C');
    advance(250);
    CHECK(app.page == PAGE_HOME && remote_confirmed(&app.session, now));
    sim_event('D');
    advance(90);
    CHECK(app.page == PAGE_OFFLINE && app.session.uncertain);
    CHECK(sim_capture("uncertain.bmp"));
    tap(224, 310);
    advance(1200);
    CHECK(remote_confirmed(&app.session, now));
    press();
    advance(1800);
    CHECK(!device[1].recording);
    sim_event('N');
    advance(140);
    CHECK(!app.book.count && !app.verified);
    CHECK(sim_capture("first.bmp"));
    tap(207, 310);
    advance(1100);
    CHECK(app.page == PAGE_SCAN && app.found.count == 5);
    CHECK(sim_capture("scan.bmp"));
    tap(218, 105);
    CHECK(app.page == PAGE_DJI && !busy && !app.book.count);
    CHECK(sim_capture("dji.bmp"));
    tap(231, 407);
    CHECK(app.page == PAGE_SCAN && !app.offset);
    tap(218, 105);
    tap(222, 242); /* Deliberately select R SDK for an Action 2. */
    advance(350);
    CHECK(app.page == PAGE_PAIR && app.session.state.pairing_code == 7305);
    advance(850);
    CHECK(app.page == PAGE_OFFLINE && !app.verified && !app.book.count);
    tap(218, 408);
    tap(112, 305);
    advance(1100);
    CHECK(app.page == PAGE_SCAN && app.found.count == 5);
    tap(340, 310);
    tap(340, 310);
    tap(219, 110);
    advance(200);
    CHECK(app.page == PAGE_PAIR && app.session.state.pairing_code == 4321);
    CHECK(sim_capture("pair.bmp"));
    press();
    CHECK(!app.verified && !app.book.count);
    advance(900);
    CHECK(app.verified && app.book.count == 1 && camera == 4 && !device[4].recording);
    sim_event('R');
    advance(1100);
    CHECK(app.verified && camera == 4 && app.book.count == 1);
    tap(92, 403);
    tap(106, 310);
    advance(1400);
    tap(162, 112);
    CHECK(app.page == PAGE_DJI);
    tap(162, 127);
    advance(1200);
    CHECK(camera == 0 && app.book.count == 2);
    sim_event('P');
    advance(200);
    CHECK(sim_capture("photo.bmp"));
    press();
    CHECK(!busy && device[0].photo);
    advance(2250);
    tap(310, 410);
    tap(215, 215);
    tap(215, 405);
    advance(300);
    press();
    advance(800);
    CHECK(!device[0].photo && remote_confirmed(&app.session, now));
    press();
    advance(1900);
    CHECK(!device[0].recording && !device[0].saving);
    sim_event('N');
    advance(200);
    tap(210, 310);
    advance(1100);
    tap(330, 310);
    tap(220, 112);
    CHECK(app.page == PAGE_DJI && app.selected == 2);
    tap(210, 248);
    advance(1200);
    CHECK(app.verified && camera == 2 && app.book.count == 1);
    tap(98, 405);
    tap(399, 112);
    CHECK(app.page == PAGE_MANAGE && sim_capture("manage.bmp"));
    tap(110, 210);
    tap(110, 310);
    advance(510);
    CHECK(app.page == PAGE_PAIR && app.session.state.pairing_code == 7305 && app.book.entries[0].alias == 1);
    advance(1100);
    CHECK(app.verified && camera == 2 && app.book.entries[0].alias == 1 && app.book.count == 1);
    return 0;
}
