#include <assert.h>
#include <stdio.h>
#include "remote_input.h"
#include "remote_session.h"
#include "remote_book.h"
#include "remote_app.h"
#include "remote_scene.h"
#include <string.h>

static void physical_rec(void)
{
    remote_key_t key = {0};
    /* A button held through power-up is not a shutter request. */
    assert(!remote_key_sample(&key, true, 0));
    assert(!remote_key_sample(&key, true, 1000));
    assert(!remote_key_sample(&key, false, 1100));
    assert(!remote_key_sample(&key, true, 1110));
    assert(!remote_key_sample(&key, true, 1200));
    assert(!remote_key_sample(&key, false, 1300));
    assert(!remote_key_sample(&key, false, 1350));
    assert(!remote_key_sample(&key, true, 1400));
    assert(!remote_key_sample(&key, false, 1410));
    assert(!remote_key_sample(&key, true, 1420));
    assert(!remote_key_sample(&key, true, 1449));
    assert(remote_key_sample(&key, true, 1450));
    assert(!remote_key_sample(&key, true, 12000));
    assert(!remote_key_sample(&key, false, 12100));
    assert(!remote_key_sample(&key, false, 12150));
    assert(!remote_key_sample(&key, true, UINT32_MAX - 20));
    assert(remote_key_sample(&key, true, 9));
}

static void touch_wake(void)
{
    remote_screen_t screen = {0};
    assert(!remote_screen_idle(&screen, 14999, 15000));
    assert(remote_screen_idle(&screen, 15000, 15000));
    assert(!remote_screen_touch(&screen, true, 16000));
    assert(!screen.asleep);
    assert(!remote_screen_touch(&screen, true, 16100));
    assert(!remote_screen_touch(&screen, false, 16200));
    assert(remote_screen_touch(&screen, true, 16300));
    assert(!remote_screen_idle(&screen, 36300, 15000));
    assert(!remote_screen_touch(&screen, false, 37000));
    assert(remote_screen_idle(&screen, 52000, 15000));
    remote_screen_wake(&screen, UINT32_MAX - 10000);
    assert(!screen.asleep);
    assert(!remote_screen_idle(&screen, 4000, 15000));
    assert(remote_screen_idle(&screen, 5000, 15000));
}

static const remote_peer_t front = {CAMERA_PROTOCOL_DJI_ACTION2, {1,2,3,4,5,6}, 0};

static remote_stamp_t at(uint32_t ms) { return (remote_stamp_t){ms, ms}; }

static void confirmed_recording(void)
{
    remote_session_t s = {0};
    remote_ticket_t request;
    assert(remote_begin(&s, front));
    assert(!remote_shutter(&s, 100, &request));
    camera_controller_state_t status = {
        .protocol = CAMERA_PROTOCOL_DJI_ACTION2,
        .phase = CAMERA_PHASE_READY, .link_connected = true, .recording_valid = true
    };
    assert(remote_report(&s, s.link, &status, at(200)));
    assert(remote_shutter(&s, 210, &request) && request.start);
    assert(!remote_shutter(&s, 220, &request));
    assert(!remote_confirmed(&s, 230));
    assert(remote_sent(&s, request, true, 240));
    assert(!remote_sent(&s, request, true, 245));
    assert(!remote_confirmed(&s, 250));
    assert(!remote_shutter(&s, 260, &request));
    status.recording = true;
    assert(remote_report(&s, s.link, &status, at(300)));
    assert(remote_confirmed(&s, 300));
    assert(remote_shutter(&s, 310, &request) && !request.start);
    assert(remote_sent(&s, request, true, 320));
    status.recording = false;
    status.saving = true;
    assert(remote_report(&s, s.link, &status, at(500)));
    assert(!remote_confirmed(&s, 500));
    assert(!remote_shutter(&s, 510, &request));
    status.saving = false;
    assert(remote_report(&s, s.link, &status, at(600)));
    assert(remote_shutter(&s, 620, &request) && request.start);
}

static void switch_safety(void)
{
    remote_session_t s = {0};
    remote_peer_t other = front;
    other.address[5] = 7;
    remote_ticket_t old, current;
    camera_controller_state_t status = {
        .protocol = CAMERA_PROTOCOL_DJI_ACTION2, .phase = CAMERA_PHASE_READY,
        .link_connected = true, .recording_valid = true
    };
    assert(remote_begin(&s, front));
    remote_link_t first = s.link;
    assert(remote_report(&s, first, &status, at(50)));
    assert(remote_shutter(&s, 55, &old));
    assert(!remote_drain(&s, 60));
    assert(!remote_begin(&s, other));
    assert(remote_closed(&s, first));
    assert(s.uncertain && !remote_begin(&s, other));
    assert(remote_begin(&s, front));
    assert(!remote_sent(&s, old, true, 65));
    assert(!remote_report(&s, first, &status, at(70)));
    assert(!remote_shutter(&s, 71, &current));
    assert(remote_report(&s, s.link, &status, at(80)));
    assert(!s.uncertain);
    status.recording = true;
    assert(remote_report(&s, s.link, &status, at(90)));
    assert(!remote_drain(&s, 100));
    assert(!remote_confirmed(&s, 5090));
    assert(!remote_shutter(&s, 5100, &current));
    assert(!remote_drain(&s, 5200));
    status.recording = false;
    status.saving = true;
    assert(remote_report(&s, s.link, &status, at(5300)));
    assert(!remote_drain(&s, 5300));
    status.saving = false;
    assert(remote_report(&s, s.link, &status, at(5500)));
    assert(remote_drain(&s, 5510));
    assert(!remote_begin(&s, other));
    assert(!remote_shutter(&s, 5520, &current));
    assert(!remote_closed(&s, first));
    assert(remote_closed(&s, s.link));
    assert(remote_begin(&s, other));
    remote_link_t wrong = s.link;
    wrong.peer.type = 1;
    assert(!remote_report(&s, wrong, &status, at(5600)));
    assert(!remote_report(&s, first, &status, at(5700)));
    assert(remote_report(&s, s.link, &status, at(5800)));
    assert(remote_shutter(&s, 5801, &current));
    assert(!remote_sent(&s, old, false, 5802));
    assert(remote_sent(&s, current, true, 5803));
    assert(remote_closed(&s, s.link));
    assert(!remote_begin(&s, front));
    remote_leave_unconfirmed(&s);
    assert(remote_begin(&s, front));
    assert(!remote_shutter(&s, 5900, &current));
}

static void transport_ticket(void)
{
    remote_session_t s = {0};
    remote_ticket_t ticket;
    camera_controller_state_t c = {
        .protocol = front.protocol, .phase = CAMERA_PHASE_READY, .link_connected = true, .recording_valid = true
    };
    assert(remote_begin(&s, front));
    assert(remote_report(&s, s.link, &c, at(UINT32_MAX - 100)));
    assert(remote_shutter(&s, UINT32_MAX - 90, &ticket));
    uint32_t consumed = 0;
    remote_link_t wrong = s.link;
    ++wrong.generation;
    assert(!remote_take_ticket(wrong, ticket, &consumed, 100));
    wrong = s.link;
    wrong.peer.type = 1;
    assert(!remote_take_ticket(wrong, ticket, &consumed, 100));
    assert(!remote_take_ticket(s.link, ticket, &consumed, 1000));
    assert(!consumed);
    assert(remote_take_ticket(s.link, ticket, &consumed, 100));
    assert(!remote_take_ticket(s.link, ticket, &consumed, 101));
}

static void late_recording(void)
{
    remote_session_t s = {0};
    remote_ticket_t request;
    camera_controller_state_t status = {
        .protocol = CAMERA_PROTOCOL_DJI_ACTION2, .phase = CAMERA_PHASE_READY, .recording_valid = true
    };
    assert(remote_begin(&s, front));
    assert(remote_report(&s, s.link, &status, at(10)));
    assert(!remote_shutter(&s, 15, &request));
    status.link_connected = true;
    assert(remote_report(&s, s.link, &status, at(20)));
    assert(remote_drain(&s, 25));
    status.recording = true;
    assert(remote_report(&s, s.link, &status, (remote_stamp_t){20, 21}));
    status.recording = false;
    assert(!remote_report(&s, s.link, &status, (remote_stamp_t){20, 20}));
    assert(!remote_report(&s, s.link, &status, (remote_stamp_t){19, 22}));
    assert(!remote_report(&s, s.link, &status, (remote_stamp_t){29, 21}));
    assert(!remote_shutter(&s, 32, &request));
    assert(remote_closed(&s, s.link));
    assert(s.uncertain);
    assert(remote_begin(&s, front));
    assert(remote_report(&s, s.link, &status, at(UINT32_MAX - 100)));
    status.recording = true;
    assert(remote_report(&s, s.link, &status, at(99)));
    assert(!remote_report(&s, s.link, &status, at(99)));
    assert(remote_confirmed(&s, 120));
    assert(!remote_confirmed(&s, 5099));
}

static uint8_t store[REMOTE_BOOK_SIZE];
static bool fail_write;
static bool write_book(const uint8_t data[REMOTE_BOOK_SIZE])
{
    if (fail_write) return false;
    memcpy(store, data, sizeof(store));
    return true;
}

static void saved_cameras(void)
{
    remote_book_t saved = remote_defaults(), after = saved;
    assert(saved.count == 0 && saved.last == REMOTE_NONE);
    assert(remote_remember(&after, front));
    after.entries[0].alias = 1;
    assert(remote_save(&saved, &after, write_book));
    remote_peer_t second = front;
    second.type = 1;
    assert(remote_remember(&after, second));
    fail_write = true;
    assert(!remote_save(&saved, &after, write_book));
    assert(saved.count == 1 && remote_find(&saved, second) == REMOTE_NONE);
    fail_write = false;
    assert(remote_save(&saved, &after, write_book));
    remote_book_t reboot = remote_defaults();
    assert(remote_restore(&reboot, store, sizeof(store)));
    assert(reboot.last == 1 && reboot.entries[0].alias == 1 && reboot.count == 2);
    assert(remote_remember(&reboot, front));
    assert(reboot.last == 0 && reboot.count == 2 && reboot.entries[0].alias == 1);
    assert(remote_forget(&reboot, 0) && reboot.last == REMOTE_NONE);
    assert(remote_find(&reboot, second) == 0);
    assert(remote_forget(&reboot, 0) && !reboot.count);
    for (unsigned i = 0; i < 5; ++i) {
        remote_peer_t candidate = front;
        candidate.address[0] = (uint8_t)(10 + i);
        assert(remote_remember(&reboot, candidate));
    }
    assert(!remote_remember(&reboot, second) && reboot.count == 5);
    assert(!remote_restore(&reboot, store, sizeof(store) - 1));
    store[0] = 0xff;
    assert(!remote_restore(&reboot, store, sizeof(store)) && reboot.count == 5);
}

static remote_job_t job;
static unsigned jobs;
static bool submit(const remote_job_t *j)
{
    job = *j;
    ++jobs;
    return true;
}

static void from_blank_to_recording(void)
{
    remote_app_t app;
    remote_app_init(&app, remote_defaults(), write_book, submit, 0);
    remote_record(&app, 10);
    assert(!jobs && !app.book.count);
    remote_action(&app, UI_ADD, 0, 20);
    assert(jobs == 1 && job.type == JOB_SCAN);
    remote_scan_t found = {.count = 1, .peers = {front}};
    remote_discovered(&app, job.scan_id, &found, 30);
    remote_action(&app, UI_PICK, 0, 40);
    assert(jobs == 2 && job.type == JOB_CONNECT && !app.book.count);
    remote_link_t link = job.link;
    camera_controller_state_t status = {
        .protocol = CAMERA_PROTOCOL_DJI_ACTION2, .phase = CAMERA_PHASE_READY, .link_connected = true,
    };
    remote_camera(&app, link, &status, at(50), 50);
    assert(!app.book.count);
    status.snapshot = (camera_snapshot_t){.mode_valid = true, .photo_mode = true, .starting = true};
    remote_camera(&app, link, &status, at(53), 53);
    assert(!app.verified && !app.book.count);
    status.snapshot = (camera_snapshot_t){0};
    status.recording_valid = true;
    remote_camera(&app, link, &status, at(60), 60);
    assert(app.book.count == 1 && app.page == PAGE_HOME);
    remote_action(&app, UI_LOCK, 0, 70);
    remote_tick(&app, 30100);
    assert(app.screen.asleep && app.locked);
    status.recording_valid = true;
    remote_camera(&app, link, &status, at(30120), 30120);
    remote_record(&app, 30130);
    assert(!app.screen.asleep && app.locked && jobs == 3);
    assert(job.type == JOB_RECORD && job.ticket.start);
    remote_record(&app, 30140);
    assert(jobs == 3);
    remote_accepted(&app, job.ticket, true, 30150);
    assert(!remote_confirmed(&app.session, 30155));
    status.recording = true;
    remote_camera(&app, link, &status, at(30200), 30200);
    assert(remote_confirmed(&app.session, 30200));
    remote_lost(&app, link, 30210);
    assert(!remote_confirmed(&app.session, 30210));
    remote_record(&app, 30211);
    assert(jobs == 3);
}

static void app_switch(void)
{
    remote_app_t app;
    remote_peer_t rear = front;
    rear.address[3] = 8;
    remote_book_t book = remote_defaults();
    assert(remote_remember(&book, front) && remote_remember(&book, rear));
    remote_app_init(&app, book, write_book, submit, 0);
    remote_link_t initial = job.link;
    camera_controller_state_t status = {
        .protocol = CAMERA_PROTOCOL_DJI_ACTION2, .phase = CAMERA_PHASE_READY,
        .link_connected = true, .recording_valid = true
    };
    remote_camera(&app, initial, &status, at(10), 10);
    remote_action(&app, UI_SWITCH, 0, 20);
    assert(job.type == JOB_CLOSE && app.session.draining);
    status.recording = true;
    remote_camera(&app, initial, &status, at(21), 21);
    remote_lost(&app, initial, 30);
    assert(app.session.uncertain && job.type == JOB_CLOSE);
    remote_action(&app, UI_LEAVE, 0, 40);
    remote_action(&app, UI_SWITCH, 0, 50);
    assert(job.type == JOB_CONNECT && remote_same_peer(job.link.peer, front));
    remote_link_t next = job.link;
    remote_camera(&app, initial, &status, at(60), 60);
    assert(!app.verified && app.book.last == 1);
    status.recording = false;
    remote_camera(&app, next, &status, at(100), 100);
    assert(app.verified && app.book.last == 0);
    remote_record(&app, 110);
    remote_accepted(&app, job.ticket, true, 115);
    remote_tick(&app, 12116);
    assert(!app.session.feedback.pending && app.session.uncertain);
    assert(!remote_confirmed(&app.session, 12116));
    remote_lost(&app, next, 12120);
    assert(app.session.uncertain);
    remote_action(&app, UI_RETRY, 0, 12150);
    assert(job.type == JOB_CONNECT && remote_same_peer(job.link.peer, front));
    assert(!app.verified && app.book.last == 0);
}

static void preferences(void)
{
    remote_app_t app;
    remote_book_t book = remote_defaults();
    assert(remote_remember(&book, front));
    remote_app_init(&app, book, write_book, submit, 0);
    remote_link_t link = job.link;
    camera_controller_state_t status = {
        .protocol = CAMERA_PROTOCOL_DJI_ACTION2, .phase = CAMERA_PHASE_READY,
        .link_connected = true, .recording_valid = true
    };
    remote_camera(&app, link, &status, at(15), 15);
    remote_action(&app, UI_CAMERAS, 0, 20);
    remote_action(&app, UI_LOCAL, 0, 25);
    remote_action(&app, UI_LIGHT, 0, 26);
    assert(app.book.brightness == 100);
    remote_action(&app, UI_SLEEP, 0, 30);
    assert(app.book.sleep_seconds == 60);
    remote_action(&app, UI_BACK, 0, 36);
    assert(app.page == PAGE_CAMERAS);
    remote_action(&app, UI_MANAGE, 0, 40);
    remote_action(&app, UI_ALIAS, 0, 41);
    assert(app.book.entries[0].alias == 1);
    remote_action(&app, UI_FORGET, 0, 42);
    assert(app.book.count == 1 && app.page == PAGE_FORGET);
    remote_action(&app, UI_REMOVE, 0, 43);
    assert(job.type == JOB_CLOSE && app.book.count == 1);
    remote_lost(&app, link, 44);
    assert(!app.book.count && app.book.last == REMOTE_NONE);
    assert(app.page == PAGE_CAMERAS);
    remote_action(&app, UI_ADD, 0, 45);
    remote_scan_t list = {.count = 1, .peers = {front}};
    remote_action(&app, UI_BACK, 0, 46);
    remote_discovered(&app, job.scan_id, &list, 47);
    assert(!app.found.count && !app.book.count);
}

static void tap(remote_app_t *app, int x, int y, uint32_t ms, uint32_t hold)
{
    remote_scene_t scene;
    remote_scene(&scene, app, ms, 66);
    remote_pointer(app, &scene, true, x, y, ms);
    remote_pointer(app, &scene, false, x, y, ms + hold);
}

static void touchscreen(void)
{
    remote_app_t app;
    remote_app_init(&app, remote_defaults(), write_book, submit, 0);
    remote_tick(&app, 30100);
    assert(app.screen.asleep);
    tap(&app, 240, 290, 31000, 100);
    assert(app.page == PAGE_HOME);
    tap(&app, 240, 290, 32000, 100);
    assert(app.page == PAGE_SCAN);
    tap(&app, 240, 405, 33000, 100);
    assert(app.page == PAGE_CAMERAS);
    tap(&app, 315, 315, 34000, 100);
    assert(app.page == PAGE_LOCAL);
    tap(&app, 132, 308, 35000, 100);
    assert(app.locked);
    tap(&app, 240, 405, 36000, 100);
    assert(app.locked);
    tap(&app, 240, 405, 37000, 1200);
    assert(!app.locked);
}

static void menu_safety(void)
{
    remote_app_t app;
    remote_peer_t rear = front;
    rear.address[5] = 9;
    remote_book_t book = remote_defaults();
    assert(remote_remember(&book, rear) && remote_remember(&book, front));
    remote_app_init(&app, book, write_book, submit, 0);
    remote_link_t link = job.link;
    camera_controller_state_t c = {
        .protocol = front.protocol, .phase = CAMERA_PHASE_READY,
        .link_connected = true, .recording_valid = true
    };
    remote_camera(&app, link, &c, at(10), 10);
    unsigned before = jobs;
    remote_action(&app, UI_CAMERAS, 0, 11);
    remote_action(&app, UI_MANAGE, 0, 12);
    remote_record(&app, 15);
    assert(jobs == before);
    remote_action(&app, UI_LOCAL, 0, 20);
    remote_action(&app, UI_TEST, 0, 25);
    remote_record(&app, 30);
    assert(app.page == PAGE_TEST && jobs == before);
    remote_action(&app, UI_BACK, 0, 35);
    remote_action(&app, UI_BACK, 0, 40);
    remote_action(&app, UI_MANAGE, 0, 45);
    tap(&app, 240, 310, 50, 40);
    tap(&app, 240, 310, 110, 40);
    assert(app.page == PAGE_FORGET && app.book.count == 2);
    tap(&app, 240, 310, 200, 1000);
    assert(app.book.count == 1 && app.page == PAGE_CAMERAS);
    c.recording = true;
    remote_camera(&app, link, &c, at(1300), 1300);
    assert(app.page == PAGE_HOME && remote_confirmed(&app.session, 1300));
    assert(app.session.state.snapshot.record_time_estimated);
    remote_camera(&app, link, &c, at(2600), 2600);
    assert(app.session.state.snapshot.record_time == 1);
    c.recording = false;
    remote_camera(&app, link, &c, at(2700), 2700);
    remote_scene_t scene;
    remote_scene(&scene, &app, 2710, 80);
    remote_pointer(&app, &scene, true, 100, 400, 2720);
    c.recording = true;
    remote_camera(&app, link, &c, at(2740), 2740);
    remote_pointer(&app, &scene, false, 100, 400, 2790);
    assert(app.page == PAGE_HOME && jobs == before);
    remote_scene(&scene, &app, 2800, 80);
    assert(scene.elements[scene.count-1].border == 7);
    remote_lost(&app, link, 2850);
    remote_action(&app, UI_RETRY, 0, 2860);
    remote_camera(&app, job.link, &c, at(2900), 2900);
    assert(remote_confirmed(&app.session, 2900) && !app.session.state.snapshot.record_time_valid);
}

static bool has_element(remote_app_t *app, uint32_t now, const char *label, remote_action_t action)
{
    remote_scene_t scene;
    remote_scene(&scene, app, now, 80);
    for (unsigned i = 0; i < scene.count; ++i)
        if (label ? !strcmp(scene.elements[i].text, label) : scene.elements[i].action == action) return true;
    return false;
}

static void manage_book(void)
{
    remote_app_t app;
    remote_book_t book = remote_defaults();
    remote_peer_t second = front, third = front;
    second.address[3]++;
    third.type = 1;
    assert(remote_remember(&book, front) && remote_remember(&book, second) && remote_remember(&book, third));
    book.entries[2].auto_video = true;
    remote_app_init(&app, book, write_book, submit, 0);
    camera_controller_state_t ready = {.phase=CAMERA_PHASE_READY, .protocol=front.protocol,
                                      .link_connected=true, .recording_valid=true};
    remote_camera(&app, job.link, &ready, at(10), 10);
    assert(has_element(&app, 11, "Action 2  0506-B", UI_NONE));
    remote_action(&app, UI_CAMERAS, 0, 15);
    assert(has_element(&app, 16, "Action 2  0506-A", UI_NONE));
    assert(has_element(&app, 16, "Action 2  0506-C", UI_NONE));
    remote_action(&app, UI_SETTINGS, 0, 17);
    remote_action(&app, UI_MANAGE, 2, 18);
    assert(has_element(&app, 19, "Action 2  0506-B", UI_NONE));
    remote_action(&app, UI_FORGET, 0, 20);
    assert(has_element(&app, 21, "Action 2  0506-B", UI_NONE));
    fail_write = true;
    remote_action(&app, UI_REMOVE, 0, 22);
    remote_lost(&app, job.link, 23);
    assert(app.page == PAGE_CAMERAS && !app.verified && app.book.last == 2 && app.book.count == 3);
    assert(app.book.entries[2].auto_video && has_element(&app, 24, "儲存失敗", UI_NONE));
    fail_write = false;
    remote_action(&app, UI_MANAGE, 2, 25);
    remote_action(&app, UI_FORGET, 0, 26);
    remote_action(&app, UI_REMOVE, 0, 27);
    unsigned before = jobs;
    remote_action(&app, UI_LOCAL, 0, 28);
    remote_action(&app, UI_LOCK, 0, 29);
    remote_action(&app, UI_UNLOCK, 0, 30);
    remote_action(&app, UI_RETRY, 0, 31);
    assert(!app.locked && app.page == PAGE_HOME && jobs == before && app.book.count == 2);
    remote_action(&app, UI_ADD, 0, 32);
    remote_scan_t list = {.count=3, .peers={third, front, second}, .dji_candidates=true};
    remote_discovered(&app, app.scan_id, &list, 33);
    assert(has_element(&app, 34, "DJI  0506-B", UI_NONE) && has_element(&app, 34, "DJI  0506-A", UI_NONE));
    remote_action(&app, UI_PICK, 0, 35);
    remote_action(&app, UI_DJI, 0, 36);
    assert(has_element(&app, 37, "Action 2  0506-B", UI_NONE));

    remote_peer_t rs = {CAMERA_PROTOCOL_DJI_RSDK, {7,6,5,4,3,2}, 1};
    book = app.book;
    assert(remote_remember(&book, third) && remote_remember(&book, rs));
    book.entries[3].alias = 2;
    rs.address[0]++;
    assert(remote_remember(&book, rs) && book.count == REMOTE_MAX);
    remote_app_init(&app, book, write_book, submit, 100);
    ready.protocol = rs.protocol;
    remote_camera(&app, job.link, &ready, at(110), 110);
    remote_action(&app, UI_CAMERAS, 0, 115);
    remote_action(&app, UI_MANAGE, 3, 120);
    assert(has_element(&app, 121, NULL, UI_REPAIR));
    remote_action(&app, UI_REPAIR, 3, 122);
    assert(job.type == JOB_CLOSE);
    remote_lost(&app, job.link, 125);
    assert(job.type == JOB_CONNECT && !job.remembered && remote_same_peer(job.link.peer, book.entries[3].peer));
    remote_lost(&app, job.link, 130);
    assert(has_element(&app, 131, "配對未完成，請確認機身", UI_NONE));
    assert(app.book.last == 4 && app.book.entries[3].alias == 2 && app.book.count == 5);
    remote_action(&app, UI_RETRY, 0, 140);
    assert(job.type == JOB_CONNECT && !job.remembered);
    remote_camera(&app, job.link, &ready, at(150), 150);
    assert(app.verified && app.book.entries[3].alias == 2 && app.book.last == 3 && app.book.count == 5);
    remote_lost(&app, job.link, 160);
    remote_action(&app, UI_RETRY, 0, 170);
    assert(job.type == JOB_CONNECT && job.remembered);
}

static void transitions(void)
{
    remote_app_t app;
    remote_book_t book = remote_defaults();
    assert(remote_remember(&book, front));
    remote_app_init(&app, book, write_book, submit, 0);
    remote_link_t link = job.link;
    camera_controller_state_t c = {.protocol = front.protocol, .phase = CAMERA_PHASE_READY,
        .link_connected = true, .recording_valid = true};
    remote_camera(&app, link, &c, at(1), 1);
    c.snapshot.starting = true;
    c.recording_valid = false;
    remote_camera(&app, link, &c, at(2), 2);
    assert(has_element(&app, 3, "啟錄中", UI_NONE) && !has_element(&app, 3, NULL, UI_RECOVER));
    assert(!remote_confirmed(&app.session, 3));
    c.snapshot.starting = false;
    c.saving = true;
    remote_camera(&app, link, &c, at(400), 400);
    assert(has_element(&app, 410, "儲存中", UI_NONE) && !has_element(&app, 410, NULL, UI_RECOVER));
    remote_camera(&app, link, &c, at(12100), 12100);
    assert(has_element(&app, 12105, NULL, UI_RECOVER));
    c.saving = false;
    c.recording = c.recording_valid = true;
    remote_camera(&app, link, &c, at(12200), 12200);
    c.recording = false;
    remote_camera(&app, link, &c, at(12300), 12300);
    assert(has_element(&app, 12400, "錄影已停止", UI_NONE));
    remote_camera(&app, link, &c, at(14500), 14500);
    assert(!has_element(&app, 14500, "錄影已停止", UI_NONE));
}

static void photo_and_timeout(void)
{
    remote_app_t app;
    remote_peer_t nano = front;
    nano.protocol = CAMERA_PROTOCOL_DJI_NANO;
    remote_book_t book = remote_defaults();
    assert(remote_remember(&book, front) && remote_remember(&book, nano));
    remote_app_init(&app, book, write_book, submit, 0);
    remote_link_t link = job.link;
    camera_controller_state_t c = {
        .protocol = nano.protocol, .phase = CAMERA_PHASE_READY, .link_connected = true,
        .snapshot = {.valid = true, .mode_valid = true, .photo_mode = true}
    };
    remote_camera(&app, link, &c, at(10), 10);
    unsigned before = jobs;
    assert(app.verified);
    remote_record(&app, 15);
    assert(jobs == before);
    remote_action(&app, UI_SWITCH, 0, 25);
    assert(job.type == JOB_CLOSE);
    remote_lost(&app, link, 30);
    assert(job.type == JOB_CONNECT && remote_same_peer(job.link.peer, front));
    link = job.link;
    c.protocol = front.protocol;
    c.snapshot.photo_mode = false;
    c.snapshot.video_mode = c.recording_valid = true;
    remote_camera(&app, link, &c, at(40), 40);
    remote_record(&app, 50);
    remote_ticket_t late = job.ticket;
    remote_tick(&app, 12051);
    assert(!app.session.queued && app.session.uncertain && job.type == JOB_CLOSE);
    remote_accepted(&app, late, true, 12060);
    assert(!app.session.feedback.pending);
    remote_tick(&app, 21000);
    remote_action(&app, UI_BACK, 0, 21001);
    assert(app.page == PAGE_CAMERAS && app.session.draining);
    remote_action(&app, UI_SWITCH, 1, 21002);
    assert(job.type == JOB_CLOSE);
    remote_lost(&app, link, 21100);
    assert(app.session.uncertain && app.page == PAGE_OFFLINE);
}

static void preset_readback(void)
{
    remote_app_t app;
    remote_peer_t gp = front;
    gp.protocol = CAMERA_PROTOCOL_GOPRO;
    remote_book_t book = remote_defaults();
    assert(remote_remember(&book, front) && remote_remember(&book, gp));
    remote_app_init(&app, book, write_book, submit, 0);
    remote_link_t link = job.link;
    camera_controller_state_t status = {
        .protocol = CAMERA_PROTOCOL_GOPRO, .phase = CAMERA_PHASE_READY,
        .link_connected = true, .recording_valid = true
    };
    remote_camera(&app, link, &status, at(10), 10);
    remote_options_t list = {.count = 1, .items = {{
        .key = OPTION_PRESET, .writable = true, .current = 25, .count = 2,
        .values = {{25, "Sport"}, {4099, "Fly"}}
    }}};
    remote_options(&app, link, &list);
    remote_action(&app, UI_GROUP, 0, 20);
    assert(app.page == PAGE_CHOICES);
    remote_action(&app, UI_BACK, 0, 21);
    assert(app.page == PAGE_HOME);
    remote_action(&app, UI_SETTINGS, 0, 22);
    remote_action(&app, UI_GROUP, 0, 23);
    remote_action(&app, UI_BACK, 0, 24);
    assert(app.page == PAGE_SETTINGS);
    remote_action(&app, UI_GROUP, 0, 24);
    remote_action(&app, UI_VALUE, 1, 25);
    assert(job.type == JOB_SET && job.value == 4099 && app.applying);
    unsigned before = jobs;
    remote_record(&app, 26);
    remote_action(&app, UI_SWITCH, 0, 27);
    assert(jobs == before && app.options.items[0].current == 25);
    remote_applied(&app, link, job.id + 1, &list, 30);
    assert(app.applying);
    list.items[0].current = 4099;
    remote_applied(&app, link, job.id, &list, 50);
    assert(!app.applying && app.options.items[0].current == 4099);
    list.items[0].writable = false;
    remote_options(&app, link, &list);
    remote_action(&app, UI_GROUP, 0, 100);
    assert(app.page != PAGE_CHOICES);
    list.items[0].count = 99;
    remote_options(&app, link, &list);
    assert(!app.options.count);
    remote_lost(&app, link, 210);
    assert(!app.options.count);
}

static void stuck_close(void)
{
    remote_book_t book = remote_defaults();
    remote_peer_t other = front;
    other.address[5] = 12;
    assert(remote_remember(&book, front) && remote_remember(&book, other));
    remote_app_t app;
    remote_app_init(&app, book, write_book, submit, 0);
    remote_link_t old = job.link;
    camera_controller_state_t c = {
        .protocol = front.protocol, .phase = CAMERA_PHASE_READY, .link_connected = true, .recording_valid = true
    };
    remote_camera(&app, old, &c, at(10), 10);
    remote_action(&app, UI_SWITCH, 0, 50);
    unsigned before = jobs;
    app.locked = true; /* A stalled close can also follow locked REC recovery. */
    remote_tick(&app, 16000);
    assert(app.page == PAGE_FAULT && !app.locked && app.session.draining && !app.restart_requested);
    tap(&app, 220, 400, 16100, 100);
    assert(!app.restart_requested);
    remote_record(&app, 16400);
    assert(jobs == before && app.book.last == 1);
    tap(&app, 220, 400, 16500, 1200);
    assert(app.restart_requested);
    remote_lost(&app, old, 17800);
    assert(jobs == before && app.page == PAGE_OFFLINE && !app.restart_requested);
}

static void key_context(void)
{
    remote_app_t app;
    remote_book_t book = remote_defaults();
    remote_peer_t other = front;
    other.address[5] = 12;
    assert(remote_remember(&book, other) && remote_remember(&book, front));
    remote_app_init(&app, book, write_book, submit, 0);
    remote_link_t link = job.link;
    camera_controller_state_t c = {.protocol = front.protocol, .phase = CAMERA_PHASE_READY,
        .link_connected = true, .recording_valid = true};
    unsigned before = jobs;
    remote_button(&app, false, 1);
    remote_button(&app, false, 35);
    remote_button(&app, true, 80);
    remote_camera(&app, link, &c, at(100), 100);
    remote_button(&app, true, 120);
    assert(app.verified && jobs == before);
    remote_button(&app, false, 125);
    remote_button(&app, false, 160);
    remote_button(&app, true, 170);
    c.recording = true;
    remote_camera(&app, link, &c, at(180), 180);
    remote_button(&app, true, 220);
    assert(jobs == before && remote_confirmed(&app.session, 220));
    remote_button(&app, false, 225);
    remote_button(&app, false, 260);
    c.recording = false;
    remote_camera(&app, link, &c, at(270), 270);
    remote_action(&app, UI_CAMERAS, 0, 290);
    remote_action(&app, UI_MANAGE, 0, 295);
    app.screen.asleep = true;
    remote_tick(&app, 300);
    remote_button(&app, true, 320);
    remote_button(&app, true, 355);
    assert(app.page == PAGE_HOME && !app.screen.asleep && jobs == before);
    remote_button(&app, false, 360);
    remote_button(&app, false, 395);
    app.screen.asleep = true;
    remote_button(&app, true, 400);
    remote_button(&app, true, 440);
    assert(jobs == before + 1 && job.type == JOB_RECORD && job.ticket.start);
}

int main(void)
{
    physical_rec();
    touch_wake();
    confirmed_recording();
    switch_safety();
    transport_ticket();
    late_recording();
    saved_cameras();
    from_blank_to_recording();
    app_switch();
    preferences();
    touchscreen();
    menu_safety();
    transitions();
    photo_and_timeout();
    stuck_close();
    preset_readback();
    key_context();
    manage_book();
    puts("Remote: key, wake, REC truth, switching, late reports, pairing, storage and settings passed.");
    return 0;
}
