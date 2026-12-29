#pragma once
#include "remote_book.h"
#include "remote_input.h"
#include "camera_metrics.h"

/* Options are a snapshot of the active camera, never a static product list.
 * Entry zero is the quick selector. No data means read-only information. */
typedef enum { OPTION_PRESET, OPTION_MODE, OPTION_FPS, OPTION_STABILIZATION } remote_option_key_t;
typedef struct {
    uint32_t id;
    char label[24];
} remote_value_t;
typedef struct {
    remote_option_key_t key;
    bool writable;
    uint32_t current;
    unsigned count;
    remote_value_t values[5];
} remote_option_t;
typedef struct {
    unsigned count;
    remote_option_t items[3];
} remote_options_t;

typedef enum { JOB_SCAN, JOB_CONNECT, JOB_RECORD, JOB_CLOSE, JOB_SET } remote_job_type_t;
typedef struct {
    remote_job_type_t type;
    uint32_t scan_id;
    remote_link_t link;
    remote_ticket_t ticket;
    bool auto_video, remembered;
    uint32_t id, value;
    remote_option_key_t option;
} remote_job_t;

typedef bool (*remote_submit_t)(const remote_job_t *job);
typedef struct {
    unsigned count;
    remote_peer_t peers[8];
    int8_t rssi[8];
    bool dji_candidates;
} remote_scan_t;

typedef enum {
    PAGE_HOME, PAGE_SCAN, PAGE_DJI, PAGE_PAIR, PAGE_OFFLINE, PAGE_CAMERAS, PAGE_CLOSING,
    PAGE_MANAGE, PAGE_FORGET, PAGE_LOCAL, PAGE_SETTINGS, PAGE_INFO, PAGE_TEST, PAGE_CHOICES, PAGE_FAULT
} remote_page_t;
typedef enum {
    UI_NONE, UI_ADD, UI_PICK, UI_LOCK, UI_SWITCH, UI_RETRY, UI_LEAVE, UI_BACK, UI_CAMERAS,
    UI_UNLOCK, UI_LOCAL, UI_SLEEP, UI_LIGHT, UI_MANAGE, UI_ALIAS, UI_FORGET, UI_REMOVE,
    UI_SETTINGS, UI_INFO, UI_AUTO, UI_NEXT, UI_TEST, UI_POINT, UI_HOME, UI_GROUP, UI_VALUE, UI_RECOVER,
    UI_RESTART, UI_DJI, UI_REPAIR
} remote_action_t;

typedef struct {
    remote_session_t session;
    camera_telemetry_t telemetry;
    remote_book_t book;
    remote_screen_t screen;
    remote_key_t key;
    uint32_t key_generation, key_revision;
    bool key_tracked, key_recording, key_eligible;
    remote_submit_t submit;
    remote_writer_t write;
    remote_scan_t found;
    uint32_t scan_id, started_ms, hint_ms, revision;
    remote_page_t page;
    remote_page_t detail_from, manage_from, local_from;
    remote_action_t after_close;
    remote_action_t touch_action;
    unsigned touch_slot, touch_revision;
    int touch_x, touch_y;
    uint32_t touch_ms;
    unsigned next_slot, selected, offset, test_points, test_keys, list_offset;
    bool scanning, verified, locked, save_error, read_only, no_radio;
    bool pairing, pair_rejected;
    bool restart_requested;
    remote_options_t options;
    unsigned group;
    uint32_t set_id, set_value, set_ms;
    bool applying;
    const char *hint;
} remote_app_t;

void remote_app_init(remote_app_t *app, remote_book_t book, remote_writer_t write,
                     remote_submit_t submit, uint32_t now);
void remote_tick(remote_app_t *app, uint32_t now);
void remote_record(remote_app_t *app, uint32_t now);
bool remote_button(remote_app_t *app, bool down, uint32_t now);
void remote_action(remote_app_t *app, remote_action_t action, unsigned slot, uint32_t now);
void remote_discovered(remote_app_t *app, uint32_t id, const remote_scan_t *list, uint32_t now);
void remote_camera(remote_app_t *app, remote_link_t link, const camera_controller_state_t *state,
                   remote_stamp_t stamp, uint32_t now);
void remote_accepted(remote_app_t *app, remote_ticket_t ticket, bool ok, uint32_t now);
void remote_lost(remote_app_t *app, remote_link_t link, uint32_t now);
void remote_options(remote_app_t *app, remote_link_t link, const remote_options_t *list);
void remote_applied(remote_app_t *app, remote_link_t link, uint32_t id, const remote_options_t *readback,
                    uint32_t now);
