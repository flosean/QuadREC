#include "remote_app.h"
#include <string.h>

static void page(remote_app_t *a, remote_page_t next)
{
    ++a->revision;
    a->page = next;
    a->offset = 0;
    a->hint = NULL;
}

static void hint(remote_app_t *a, const char *text, uint32_t now)
{
    a->hint = text;
    a->hint_ms = now;
}

static void connect_target(remote_app_t *a, remote_peer_t peer, bool pair, uint32_t now)
{
    if (!remote_begin(&a->session, peer)) return;
    remote_job_t job = {.type = JOB_CONNECT, .link = a->session.link};
    job.remembered = !pair && remote_find(&a->book, peer) != REMOTE_NONE;
    a->pairing = !job.remembered;
    a->pair_rejected = false;
    a->telemetry = (camera_telemetry_t){0};
    a->verified = false;
    a->started_ms = now;
    page(a, PAGE_PAIR);
    if (!a->submit(&job)) remote_lost(a, job.link, now);
}

void remote_app_init(remote_app_t *a, remote_book_t book, remote_writer_t write,
                     remote_submit_t submit, uint32_t now)
{
    *a = (remote_app_t){.book = book, .submit = submit, .write = write};
    remote_screen_wake(&a->screen, now);
    if (book.last < book.count) connect_target(a, book.entries[book.last].peer, false, now);
}

static bool close_for(remote_app_t *a, remote_action_t action, unsigned slot, uint32_t now)
{
    if (a->session.draining) return false;
    if (action == UI_RECOVER) {
        /* Retire this generation. Even a late acknowledgement must never
         * dispatch a command or an automatic switch on a different link. */
        a->session.uncertain = true;
        a->session.queued = false;
        a->session.feedback.pending = false;
        action = UI_NONE;
    } else if (a->verified && !remote_drain(&a->session, now)) {
        hint(a, "請先確認已停止錄影", now);
        return false;
    }
    remote_job_t job = {.type = JOB_CLOSE, .link = a->session.link};
    a->session.draining = true;
    if (!a->submit(&job)) {
        a->session.draining = false;
        hint(a, "連線忙碌", now);
        return false;
    }
    a->after_close = action;
    a->next_slot = slot;
    a->started_ms = now;
    page(a, PAGE_CLOSING);
    return true;
}

static bool save(remote_app_t *a, const remote_book_t *candidate, uint32_t now)
{
    if (remote_save(&a->book, candidate, a->write)) return true;
    hint(a, "儲存失敗", now);
    return false;
}

static bool current(const remote_app_t *a, unsigned slot)
{
    return a->session.connected && slot < a->book.count &&
           remote_same_peer(a->book.entries[slot].peer, a->session.link.peer);
}

static bool belongs(const remote_app_t *a, remote_link_t link)
{
    return a->verified && !a->session.draining && remote_same_link(a->session.link, link);
}

static bool valid_options(const remote_options_t *list)
{
    if (!list || list->count > 3) return false;
    for (unsigned i = 0; i < list->count; ++i) {
        const remote_option_t *o = &list->items[i];
        if (o->key > OPTION_STABILIZATION || o->count > 5 || !o->count) return false;
        for (unsigned j = 0; j < i; ++j) if (o->key == list->items[j].key) return false;
        for (unsigned j = 0; j < o->count; ++j) {
            const remote_value_t *v = &o->values[j];
            if (!*v->label || !memchr(v->label, 0, sizeof(v->label))) return false;
            for (unsigned k = 0; k < j; ++k) if (o->values[k].id == v->id) return false;
        }
    }
    return true;
}

void remote_options(remote_app_t *a, remote_link_t link, const remote_options_t *list)
{
    if (!belongs(a, link) || a->applying) return;
    a->options = valid_options(list) ? *list : (remote_options_t){0};
    if (a->page == PAGE_CHOICES) page(a, PAGE_HOME);
    else ++a->revision;
}

void remote_applied(remote_app_t *a, remote_link_t link, uint32_t id, const remote_options_t *readback,
                    uint32_t now)
{
    if (!a->applying || a->set_id != id || !belongs(a, link)) return;
    remote_option_key_t key = a->options.items[a->group].key;
    a->applying = false;
    remote_options(a, link, readback);
    page(a, PAGE_HOME);
    for (unsigned i = 0; i < a->options.count; ++i) {
        const remote_option_t *item = &a->options.items[i];
        if (item->key == key && item->current == a->set_value) return;
    }
    hint(a, "請確認相機設定", now);
}

static bool can_edit(const remote_app_t *a, uint32_t now)
{
    const remote_session_t *s = &a->session;
    const camera_controller_state_t *c = &s->state;
    return a->verified && remote_status_known(s, now) &&
           !c->recording && !c->saving && !c->snapshot.starting &&
           !c->command_pending && !s->queued && !s->feedback.pending && !s->uncertain;
}

void remote_action(remote_app_t *a, remote_action_t action, unsigned slot, uint32_t now)
{
    if ((a->locked && action != UI_UNLOCK) || a->screen.asleep || a->applying) return;
    if (a->session.draining) {
        if (action == UI_RESTART && a->page == PAGE_FAULT) a->restart_requested = true;
        if (action == UI_BACK && a->page == PAGE_CLOSING && now - a->started_ms >= 8000) {
            a->after_close = UI_NONE;
            page(a, PAGE_CAMERAS);
        }
        return;
    }
    remote_screen_wake(&a->screen, now);
    remote_book_t candidate = a->book;
    switch (action) {
    case UI_ADD: {
        if (a->scanning || a->book.count == REMOTE_MAX || a->session.uncertain) break;
        if (a->session.connected) {
            close_for(a, UI_ADD, 0, now);
            break;
        }
        if (!++a->scan_id) ++a->scan_id;
        remote_job_t job = {.type = JOB_SCAN, .scan_id = a->scan_id};
        a->found.count = 0;
        a->started_ms = now;
        page(a, PAGE_SCAN);
        a->scanning = a->submit(&job);
        if (!a->scanning) hint(a, "無法搜尋", now);
        break;
    }
    case UI_PICK:
        if (a->page != PAGE_SCAN || a->scanning || slot >= a->found.count) break;
        if (a->found.dji_candidates && a->found.peers[slot].protocol == CAMERA_PROTOCOL_DJI_ACTION2) {
            a->selected = slot;
            page(a, PAGE_DJI);
        } else connect_target(a, a->found.peers[slot], true, now);
        break;
    case UI_DJI:
        if (a->page == PAGE_DJI && a->selected < a->found.count && slot < 2) {
            remote_peer_t peer = a->found.peers[a->selected];
            peer.protocol = slot ? CAMERA_PROTOCOL_DJI_RSDK : CAMERA_PROTOCOL_DJI_ACTION2;
            connect_target(a, peer, true, now);
        }
        break;
    case UI_LOCK:
        a->locked = true;
        page(a, PAGE_HOME);
        break;
    case UI_UNLOCK:
        a->locked = false;
        /* A retired link retains its generation for rejecting old replies.
         * It may have been deliberately left or removed. */
        page(a, a->page);
        break;
    case UI_HOME:
        page(a, PAGE_HOME);
        break;
    case UI_NEXT: {
        unsigned count = a->page == PAGE_SCAN ? a->found.count : a->book.count;
        unsigned step = 2;
        if (a->page == PAGE_CHOICES) { count = a->options.items[a->group].count; step = 3; }
        a->offset = a->offset + step < count ? a->offset + step : 0;
        ++a->revision;
        break;
    }
    case UI_LOCAL:
        a->local_from = a->page;
        a->list_offset = a->offset;
        page(a, PAGE_LOCAL);
        break;
    case UI_TEST:
        a->test_keys = a->test_points = 0;
        page(a, PAGE_TEST);
        break;
    case UI_POINT:
        if (a->page == PAGE_TEST && slot < 9) a->test_points |= 1U << slot;
        break;
    case UI_LIGHT:
        candidate.brightness = candidate.brightness < 40 ? 40 : candidate.brightness < 70 ? 70 :
                               candidate.brightness < 100 ? 100 : 15;
        save(a, &candidate, now);
        break;
    case UI_SLEEP:
        candidate.sleep_seconds = !candidate.sleep_seconds ? 15 : candidate.sleep_seconds == 15 ? 30 :
                                  candidate.sleep_seconds == 30 ? 60 : 0;
        save(a, &candidate, now);
        break;
    case UI_SETTINGS:
        if (a->verified) page(a, PAGE_SETTINGS);
        break;
    case UI_GROUP:
        if (slot < a->options.count && a->options.items[slot].writable && can_edit(a, now)) {
            a->group = slot;
            a->detail_from = a->page;
            page(a, PAGE_CHOICES);
        }
        break;
    case UI_VALUE: {
        if (a->page != PAGE_CHOICES || a->group >= a->options.count || !can_edit(a, now)) break;
        const remote_option_t *opt = &a->options.items[a->group];
        if (!opt->writable || slot >= opt->count) break;
        if (opt->values[slot].id == opt->current) { page(a, PAGE_HOME); break; }
        if (!++a->set_id) ++a->set_id;
        a->set_value = opt->values[slot].id;
        a->set_ms = now;
        remote_job_t j = {.type = JOB_SET, .link = a->session.link, .id = a->set_id,
                          .value = a->set_value, .option = opt->key};
        a->applying = a->submit(&j);
        page(a, PAGE_HOME);
        if (!a->applying) hint(a, "相機忙碌", now);
        break;
    }
    case UI_INFO:
        a->detail_from = a->page;
        if (a->verified) page(a, PAGE_INFO);
        break;
    case UI_AUTO:
        if (current(a, slot) && a->session.link.peer.protocol == CAMERA_PROTOCOL_DJI_ACTION2 &&
            can_edit(a, now)) {
            candidate.entries[slot].auto_video = !candidate.entries[slot].auto_video;
            if (save(a, &candidate, now)) {
                bool automatic = candidate.entries[slot].auto_video;
                if (a->session.state.snapshot.photo_mode) {
                    if (automatic) a->session.state.warnings &= ~CAMERA_WARN_MODE;
                    else a->session.state.warnings |= CAMERA_WARN_MODE;
                }
                hint(a, automatic ? "拍照時按 REC 會轉錄影" : "請手動切回影片", now);
            }
        }
        break;
    case UI_MANAGE:
        if (slot < a->book.count) {
            a->selected = slot;
            a->manage_from = a->page;
            a->list_offset = a->offset;
            page(a, PAGE_MANAGE);
        }
        break;
    case UI_ALIAS:
        if (a->page == PAGE_MANAGE && a->selected < candidate.count) {
            remote_entry_t *e = &candidate.entries[a->selected];
            e->alias = (uint8_t)((e->alias + 1) % REMOTE_ALIASES);
            save(a, &candidate, now);
        }
        break;
    case UI_FORGET:
        if (a->page == PAGE_MANAGE) page(a, PAGE_FORGET);
        break;
    case UI_REMOVE:
        if (a->page != PAGE_FORGET || a->selected >= candidate.count || a->session.uncertain) break;
        if (current(a, a->selected)) close_for(a, UI_REMOVE, a->selected, now);
        else if (remote_forget(&candidate, a->selected)) {
            page(a, PAGE_CAMERAS);
            save(a, &candidate, now);
        }
        break;
    case UI_CAMERAS:
        page(a, PAGE_CAMERAS);
        break;
    case UI_SWITCH:
        if (slot >= a->book.count || a->scanning || a->session.uncertain) break;
        if (!a->session.connected) connect_target(a, a->book.entries[slot].peer, false, now);
        else if (remote_same_peer(a->session.link.peer, a->book.entries[slot].peer)) page(a, PAGE_HOME);
        else close_for(a, UI_SWITCH, slot, now);
        break;
    case UI_REPAIR:
        if (slot >= a->book.count || a->scanning || a->session.uncertain ||
            a->book.entries[slot].peer.protocol != CAMERA_PROTOCOL_DJI_RSDK) break;
        if (a->session.connected) close_for(a, UI_REPAIR, slot, now);
        else connect_target(a, a->book.entries[slot].peer, true, now);
        break;
    case UI_LEAVE:
        if (a->session.connected) break;
        remote_leave_unconfirmed(&a->session);
        page(a, PAGE_CAMERAS);
        break;
    case UI_RETRY:
        if (a->page == PAGE_OFFLINE && !a->session.connected && a->session.link.generation)
            connect_target(a, a->session.link.peer, a->pairing, now);
        break;
    case UI_RECOVER:
        if (a->verified && (!remote_status_known(&a->session, now) || a->session.uncertain ||
                            remote_stalled(&a->session, now)))
            close_for(a, UI_RECOVER, 0, now);
        break;
    case UI_BACK:
        if (a->page == PAGE_PAIR) close_for(a, UI_BACK, 0, now);
        else if (a->page == PAGE_DJI) {
            page(a, PAGE_SCAN);
            a->offset = a->selected / 2 * 2;
        }
        else if (a->page == PAGE_SCAN) {
            a->scanning = false;
            a->found.count = 0;
            page(a, PAGE_CAMERAS);
        } else if (a->page == PAGE_LOCAL || a->page == PAGE_MANAGE) {
            page(a, a->page == PAGE_LOCAL ? a->local_from : a->manage_from);
            a->offset = a->list_offset;
        }
        else if (a->page == PAGE_TEST) page(a, PAGE_LOCAL);
        else if (a->page == PAGE_FORGET) page(a, PAGE_MANAGE);
        else if (a->page == PAGE_INFO || a->page == PAGE_CHOICES) page(a, a->detail_from);
        else if (a->page != PAGE_CLOSING)
            page(a, a->session.uncertain ? PAGE_OFFLINE : PAGE_HOME);
        break;
    default: break;
    }
}

void remote_discovered(remote_app_t *a, uint32_t id, const remote_scan_t *list, uint32_t now)
{
    if (!a->scanning || id != a->scan_id) return;
    a->scanning = false;
    ++a->revision;
    if (list && list->count <= 8) a->found = *list;
    else hint(a, "搜尋失敗", now);
}

void remote_camera(remote_app_t *a, remote_link_t link, const camera_controller_state_t *status,
                   remote_stamp_t stamp, uint32_t now)
{
    bool was_recording = remote_confirmed(&a->session, now);
    if (now - stamp.ms >= 5000 || !remote_report(&a->session, link, status, stamp)) return;
    unsigned slot = remote_find(&a->book, link.peer);
    const camera_policy_t policy = {
        .action2_auto_video = slot != REMOTE_NONE && a->book.entries[slot].auto_video,
        .heads_up_warnings = true, .low_battery_percent = 15, .low_remaining_seconds = 60
    };
    camera_metrics_apply(&a->telemetry, stamp.ms, &policy, &a->session.state);
    if (a->verified) {
        if (!was_recording && remote_confirmed(&a->session, now)) {
            page(a, PAGE_HOME);
            remote_screen_wake(&a->screen, now);
        }
        return;
    }
    if (!remote_status_known(&a->session, now)) return;

    a->verified = true;
    a->pairing = false;
    a->save_error = false;
    page(a, PAGE_HOME);
    remote_screen_wake(&a->screen, now);
    remote_book_t candidate = a->book;
    if (remote_find(&candidate, link.peer) != REMOTE_NONE &&
        remote_find(&candidate, link.peer) == candidate.last) return;
    if (!remote_remember(&candidate, link.peer) || !remote_save(&a->book, &candidate, a->write)) {
        a->save_error = true;
        hint(a, "已連線，未儲存", now);
    }
}

bool remote_button(remote_app_t *a, bool down, uint32_t now)
{
    /* A connection, a camera shutter or the end of saving can occur
     * during debounce. Keep the first edge's intent through contact bounce. */
    if (down && !a->key_tracked) {
        a->key_tracked = true;
        a->key_generation = a->session.link.generation;
        a->key_revision = a->revision;
        a->key_recording = a->session.state.recording;
        a->key_eligible = a->verified && !a->applying && remote_can_shutter(&a->session, now);
    }
    bool pressed = remote_key_sample(&a->key, down, now);
    if (!down && a->key.armed && now - a->key.changed_ms >= 30) a->key_tracked = false;
    if (!pressed) return false;
    if (a->key_revision != a->revision || a->key_generation != a->session.link.generation ||
        a->key_recording != a->session.state.recording ||
        (!a->key_eligible && a->page == PAGE_HOME && a->verified && remote_can_shutter(&a->session, now))) {
        remote_screen_wake(&a->screen, now);
        return false;
    }
    remote_record(a, now);
    return true;
}

void remote_record(remote_app_t *a, uint32_t now)
{
    bool asleep = a->screen.asleep;
    remote_screen_wake(&a->screen, now);
    remote_job_t job = {.type = JOB_RECORD, .link = a->session.link};
    if (a->page == PAGE_TEST) { ++a->test_keys; return; }
    if (a->page != PAGE_HOME && a->verified) {
        if (asleep && !a->session.draining && !a->applying) {
            page(a, PAGE_HOME);
            return;
        }
        hint(a, "請回主畫面操作 REC", now);
        return;
    }
    if (a->applying) { hint(a, "正在套用設定", now); return; }
    unsigned slot = remote_find(&a->book, job.link.peer);
    job.auto_video = slot != REMOTE_NONE && a->book.entries[slot].auto_video;
    if (a->verified && !a->session.state.recording && a->session.state.snapshot.photo_mode && !job.auto_video) {
        hint(a, "請先切回影片模式", now);
        return;
    }
    if (!a->verified || !remote_shutter(&a->session, now, &job.ticket)) {
        hint(a, !a->verified ? "尚未連線" : "請確認相機狀態", now);
        return;
    }
    page(a, PAGE_HOME);
    if (!a->submit(&job)) remote_accepted(a, job.ticket, false, now);
}

void remote_accepted(remote_app_t *a, remote_ticket_t ticket, bool ok, uint32_t now)
{
    if (remote_sent(&a->session, ticket, ok, now) && !ok) hint(a, "指令未完成", now);
}

void remote_lost(remote_app_t *a, remote_link_t link, uint32_t now)
{
    if (!remote_closed(&a->session, link)) return;
    a->restart_requested = false;
    a->options = (remote_options_t){0};
    a->applying = false;
    a->verified = false;
    remote_action_t next = a->after_close;
    a->after_close = UI_NONE;
    page(a, PAGE_OFFLINE);
    remote_screen_wake(&a->screen, now);
    if (!a->session.uncertain && next != UI_NONE) {
        page(a, next == UI_REMOVE ? PAGE_FORGET : PAGE_CAMERAS);
        if (next != UI_BACK) remote_action(a, next, a->next_slot, now);
    }
}

void remote_tick(remote_app_t *a, uint32_t now)
{
    if (a->hint && now - a->hint_ms >= 2200) a->hint = NULL;
    if (a->applying && now - a->set_ms >= 10000)
        remote_applied(a, a->session.link, a->set_id, NULL, now);
    remote_session_t *s = &a->session;
    if (s->draining && a->page != PAGE_FAULT && now - a->started_ms >= 15000) {
        a->after_close = UI_NONE;
        s->uncertain = true;
        a->locked = false;
        page(a, PAGE_FAULT);
        remote_screen_wake(&a->screen, now);
    }
    if (s->queued && now - s->queued_ms >= 12000)
        close_for(a, UI_RECOVER, 0, now);
    if (s->feedback.pending && now - s->feedback.requested_ms >= 12000) {
        if (now - s->report_ms >= 5000) {
            s->state.recording_valid = false;
            s->uncertain = true;
        }
        recording_feedback_apply(&s->feedback, now, &s->state);
    }
    if (a->scanning && now - a->started_ms >= 15000)
        remote_discovered(a, a->scan_id, NULL, now);
    if (a->page == PAGE_PAIR && now - a->started_ms >= 60000)
        close_for(a, UI_NONE, 0, now);
    remote_screen_idle(&a->screen, now, (uint32_t)a->book.sleep_seconds * 1000);
}
