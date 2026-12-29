#include "remote_scene.h"
#include <stdio.h>
#include <assert.h>
#include <string.h>

enum {
    WHITE = 0xf7f8fa, DIM = 0xb2b7c0, MINT = 0x8defc6, RED = 0xff493e,
    AMBER = 0xffc46c, TILE = 0x202328, DARK = 0x111416, GREEN = 0x102f27,
    LINES = 0x82878e, MUTED = 0x60656c,
};

static const char *model(remote_peer_t peer)
{
    switch (peer.protocol) {
    case CAMERA_PROTOCOL_DJI_ACTION2: return "Action 2";
    case CAMERA_PROTOCOL_DJI_RSDK: return "Osmo Action";
    case CAMERA_PROTOCOL_DJI_NANO: return "Osmo Nano";
    case CAMERA_PROTOCOL_GOPRO: return "GoPro";
    default: return "QuadREC";
    }
}

static const char *name(const remote_entry_t *e)
{
    static const char *const aliases[REMOTE_ALIASES] = {
        "", "安全帽", "車把", "胸前", "機頭", "後方", "手持"
    };
    return e->alias ? aliases[e->alias] : model(e->peer);
}

/* Keep the four-digit suffix unless two peers share it. Rank ties by the
 * complete Bluetooth key, never by RSSI or the order in which ads arrived. */
static void short_id(char code[8], const remote_app_t *a, remote_peer_t peer, bool scan)
{
    unsigned count = scan ? a->found.count : a->book.count;
    unsigned rank = 0;
    bool collision = false;
    for (unsigned i = 0; i < count; ++i) {
        remote_peer_t other = scan ? a->found.peers[i] : a->book.entries[i].peer;
        if (memcmp(other.address + 4, peer.address + 4, 2)) continue;
        int order = memcmp(other.address, peer.address, 6);
        if (!order) order = (int)other.type - peer.type;
        if (!order && !scan) order = (int)other.protocol - (int)peer.protocol;
        if (!order) continue;
        collision = true;
        if (order < 0) ++rank;
    }
    snprintf(code, 8, "%02X%02X", peer.address[4], peer.address[5]);
    if (collision) {
        code[4] = '-';
        code[5] = (char)('A' + rank);
        code[6] = '\0';
    }
}

static void device_id(char *buf, size_t size, const remote_app_t *a, remote_peer_t peer)
{
    char code[8];
    short_id(code, a, peer, a->pairing && remote_find(&a->book, peer) == REMOTE_NONE);
    snprintf(buf, size, "%s  %s", model(peer), code);
}

static remote_element_t *element(remote_scene_t *s, element_kind_t kind, int x, int y, int w, int h,
                                 unsigned color)
{
    assert(s->count < REMOTE_ELEMENTS);
    unsigned index = s->count < REMOTE_ELEMENTS ? s->count++ : REMOTE_ELEMENTS - 1;
    remote_element_t *e = &s->elements[index];
    *e = (remote_element_t){.x = (int16_t)x, .y = (int16_t)y, .w = (int16_t)w, .h = (int16_t)h,
                            .kind = (uint8_t)kind, .color = color};
    return e;
}

static void text(remote_scene_t *s, element_kind_t kind, int x, int y, int w, int h,
                 unsigned color, const char *label)
{
    remote_element_t *e = element(s, kind, x, y, w, h, color);
    snprintf(e->text, sizeof(e->text), "%s", label);
}

static void line(remote_scene_t *s, int y, unsigned color, const char *label)
{
    text(s, SMALL, 24, y, 432, 40, color, label);
}

static void tile(remote_scene_t *s, int x, int y, int w, int h, unsigned bg, unsigned fg,
                 const char *label, remote_action_t action, unsigned slot)
{
    remote_element_t *e = element(s, BOX, x, y, w, h, bg);
    e->radius = 21;
    e->action = action;
    e->slot = slot;
    text(s, w < 170 ? SMALL : LABEL, x, y, w, h, fg, label);
}

static void row(remote_scene_t *s, int pos, const char *label, remote_action_t action, unsigned slot)
{
    tile(s, 24, 72 + pos * 98, 432, 86, TILE, WHITE, label, action, slot);
}

static void back(remote_scene_t *s)
{
    tile(s, 24, 366, 432, 84, DARK, DIM, "返回", UI_BACK, 0);
}

static void heading(remote_scene_t *s, const char *label)
{
    text(s, LABEL, 28, 12, 424, 52, WHITE, label);
}

static void message(remote_scene_t *s, const char *title, const char *detail)
{
    text(s, LABEL, 18, 125, 444, 60, WHITE, title);
    line(s, 191, DIM, detail);
}

static void duration(char out[16], bool valid, uint32_t seconds)
{
    if (!valid) snprintf(out, 16, "--:--");
    else if (seconds >= 60000) snprintf(out, 16, "%uh%02u", (unsigned)(seconds / 3600), (unsigned)(seconds / 60 % 60));
    else snprintf(out, 16, "%02u:%02u", (unsigned)(seconds / 60), (unsigned)(seconds % 60));
}

static const char *option_title(remote_option_key_t key)
{
    switch (key) {
    case OPTION_PRESET: return "拍攝預設";
    case OPTION_MODE: return "拍攝模式";
    case OPTION_FPS: return "影格率";
    case OPTION_STABILIZATION: return "防手震";
    default: return "";
    }
}

static const char *choice(const remote_option_t *option)
{
    for (unsigned i = 0; i < option->count; ++i)
        if (option->values[i].id == option->current) return option->values[i].label;
    return "--";
}

static void finder(remote_scene_t *s, const remote_app_t *a, uint32_t now)
{
    const remote_session_t *link = &a->session;
    const camera_controller_state_t *c = &link->state;
    const camera_snapshot_t *v = &c->snapshot;
    const unsigned slot = remote_find(&a->book, link->link.peer);
    const bool fresh = remote_status_known(link, now);
    const bool rec = remote_confirmed(link, now);
    const bool busy = link->queued || link->feedback.pending || c->command_pending || v->starting;
    const bool stalled = remote_stalled(link, now);
    const bool recent = link->reported && now - link->report_ms < 5000;
    const bool photo = fresh && v->photo_mode && !rec;
    const bool starting = link->queued ? link->requested_start :
                          link->feedback.pending ? link->feedback.target : v->starting;
    unsigned tone = rec ? RED : busy || !fresh || c->saving ? AMBER : MINT;
    char buf[64], timer[16];
    const char *who = slot == REMOTE_NONE ? model(link->link.peer) : name(&a->book.entries[slot]);
    bool duplicate = false;
    for (unsigned i = 0; i < a->book.count; ++i)
        if (i != slot && !strcmp(name(&a->book.entries[i]), who)) duplicate = true;
    if (duplicate) {
        char code[8];
        short_id(code, a, link->link.peer, false);
        snprintf(buf, sizeof(buf), "%s  %s", who, code);
        who = buf;
    }
    text(s, LABEL, 28, 16, 255, 48, WHITE, who);
    if (c->battery_valid && now - link->report_ms < 5000)
        snprintf(buf, sizeof(buf), "%u%%", c->snapshot.battery);
    else snprintf(buf, sizeof(buf), "--%%");
    text(s, SMALL, 302, 15, 94, 48, DIM, buf);
    remote_element_t *battery = element(s, BOX, 391, 29, 37, 20, DIM);
    battery->radius = 4;
    battery->border = 2;
    element(s, BOX, 430, 35, 3, 8, DIM);
    if (c->battery_valid && v->battery > 0 && v->battery <= 100 && now - link->report_ms < 5000)
        element(s, BOX, 395, 33, (v->battery * 29 + 99) / 100, 12, v->battery <= 15 ? AMBER : MINT);

    int long_edge = rec ? 44 : 32, short_edge = rec ? 5 : 3;
    for (int i = 0; i < 4; ++i) {
        int x = i & 1 ? 458 : 22, y = i & 2 ? 266 : 76;
        element(s, BOX, i & 1 ? x - long_edge : x, i & 2 ? y - short_edge : y,
                long_edge, short_edge, rec ? RED : LINES);
        element(s, BOX, i & 1 ? x - short_edge : x, i & 2 ? y - long_edge : y,
                short_edge, long_edge, rec ? RED : LINES);
    }
    const char *status = a->applying ? "正在套用設定" :
                         stalled || !recent ? "請確認相機狀態" : c->saving ? "儲存中" :
                         busy ? (starting ? "啟錄中" : "停止中") :
                         !fresh ? "等候相機回報" :
                         rec && c->record_result == CAMERA_RECORD_STOP_FAILED ? "仍在錄影" :
                         rec ? (v->record_time_estimated ? "錄影中  /  估計時間" : "錄影中") :
                         c->warnings & CAMERA_WARN_SD_MISSING ? "未插入記憶卡" :
                         c->warnings & (CAMERA_WARN_STORAGE_FULL | CAMERA_WARN_INT_FULL | CAMERA_WARN_SD_FULL) ? "儲存空間已滿" :
                         c->warnings & CAMERA_STORAGE_WARNINGS ? "請檢查儲存空間" :
                         c->warnings & CAMERA_WARN_HOT ? "相機過熱" :
                         c->record_result == CAMERA_RECORD_START_FAILED ? "未能開始錄影" :
                         c->record_result == CAMERA_RECORD_UNEXPECTED_STOP &&
                         now - link->stopped_ms < 2200 ? "錄影已停止" :
                         v->photo_mode ? "拍照模式" : "待機  /  還可錄";
    if (!busy && !rec && ((c->warnings & (CAMERA_STORAGE_WARNINGS | CAMERA_WARN_HOT)) ||
        c->record_result == CAMERA_RECORD_START_FAILED)) tone = AMBER;
    text(s, LABEL, 40, 72, 400, 54, tone, status);
    duration(timer, fresh && !photo && !c->saving && (rec ? v->record_time_valid : v->remain_time_valid),
             rec ? v->record_time : v->remain_time);
    text(s, DIGITS, 24, 113, 432, 155, WHITE, timer);

    const char *format = photo ? (slot != REMOTE_NONE && a->book.entries[slot].auto_video ?
                         "按 REC 會轉錄影" : "請先切回影片模式") :
                         fresh && v->parameters_valid ? v->parameters : "拍攝資訊";
    if (a->save_error) format = "已連線，未儲存";
    if (a->hint) format = a->hint;
    bool shortcut = !photo && a->options.count && a->options.items[0].writable && !a->hint && !a->save_error &&
                    !busy && !rec && !a->locked && !a->applying && !c->saving && fresh;
    if (shortcut) {
        tile(s, 24, 278, 432, 78, GREEN, WHITE, "", UI_GROUP, 0);
        text(s, LABEL, 28, 278, 198, 78, WHITE, choice(&a->options.items[0]));
        text(s, SMALL, 214, 278, 238, 78, MINT, format);
    } else {
        tile(s, 24, 278, 432, 78, GREEN, a->hint || a->save_error ? AMBER : MINT, format,
             a->locked || busy || rec || c->saving || a->applying ? UI_NONE : UI_INFO, 0);
    }
    if (a->locked) tile(s, 24, 369, 432, 84, DARK, DIM, "長按解除鎖定", UI_UNLOCK, 0);
    else if ((stalled || link->uncertain || (!fresh && !(recent && (busy || c->saving)))) &&
             !link->queued && !link->feedback.pending)
        tile(s, 24, 369, 432, 84, TILE, AMBER, "中斷並檢查連線", UI_RECOVER, 0);
    else if (busy || c->saving || a->applying) line(s, 389, AMBER, "等待相機確認");
    else if (rec) {
        duration(timer, v->remain_time_valid, v->remain_time);
        snprintf(buf, sizeof(buf), "還可錄   %s", timer);
        text(s, LABEL, 24, 375, 432, 68, WHITE, buf);
    } else {
        tile(s, 24, 368, 144, 86, TILE, WHITE, "換相機", UI_CAMERAS, 0);
        tile(s, 180, 368, 276, 86, TILE, WHITE, "相機設定", UI_SETTINGS, 0);
    }
    if (rec) {
        /* Smooth 1.6 s pulse, never fully dark. */
        uint32_t t = now % 1600;
        if (t > 800) t = 1600 - t;
        unsigned p = t * 100 / 800;
        unsigned r = 255 - 181 * p * p * (300 - 2 * p) / 1000000;
        remote_element_t *ring = element(s, BOX, 0, 0, 480, 480,
                                         (r << 16) | ((r * 55 / 255) << 8) | (r * 44 / 255));
        ring->radius = 54;
        ring->border = 7;
    }
}

static void cameras(remote_scene_t *s, const remote_app_t *a, bool scan)
{
    char buf[64];
    unsigned count = scan ? a->found.count : a->book.count;
    if (scan && a->scanning) {
        heading(s, "搜尋相機");
        message(s, "正在搜尋附近相機", "請在相機上開啟配對");
        back(s);
        return;
    }
    snprintf(buf, sizeof(buf), "%s   %u / %u", scan ? "選擇相機" : "我的相機",
             count ? 1 + a->offset / 2 : 0, (count + 1) / 2);
    heading(s, buf);
    if (!count) message(s, scan ? "沒有找到相機" : "還沒有相機", scan ? "請確認藍牙配對已開啟" : "先新增一台相機");
    for (unsigned i = a->offset; i < count && i < a->offset + 2; ++i) {
        int y = 72 + (int)(i - a->offset) * 98;
        char code[8];
        if (scan) {
            remote_peer_t peer = a->found.peers[i];
            short_id(code, a, peer, true);
            const char *label = a->found.dji_candidates && peer.protocol == CAMERA_PROTOCOL_DJI_ACTION2 ?
                                "DJI" : model(peer);
            snprintf(buf, sizeof(buf), "%s  %s", label, code);
            tile(s, 24, y, 432, 86, TILE, WHITE, buf, UI_PICK, i);
        } else {
            const remote_entry_t *entry = &a->book.entries[i];
            bool active = a->verified && remote_same_peer(a->session.link.peer, entry->peer);
            short_id(code, a, entry->peer, false);
            snprintf(buf, sizeof(buf), "%s  %s", name(entry), code);
            tile(s, 24, y, 314, 86, active ? GREEN : TILE, active ? MINT : WHITE, buf, UI_SWITCH, i);
            tile(s, 350, y, 106, 86, TILE, DIM, "管理", UI_MANAGE, i);
        }
    }
    bool full = !scan && count >= REMOTE_MAX;
    tile(s, 24, 268, 210, 86, full ? DARK : GREEN, full ? DIM : MINT,
         scan ? "重新搜尋" : full ? "名單已滿" : "新增相機", full ? UI_NONE : UI_ADD, 0);
    if (!scan) tile(s, 246, 268, 210, 86, TILE, WHITE, "本機設定", UI_LOCAL, 0);
    else if (count > 2) tile(s, 246, 268, 210, 86, TILE, WHITE, "下一頁", UI_NEXT, 0);
    if (!scan && count > 2) {
        tile(s, 24, 366, 210, 84, DARK, DIM, "返回", UI_BACK, 0);
        tile(s, 246, 366, 210, 84, TILE, WHITE, "下一頁", UI_NEXT, 0);
    } else back(s);
}

void remote_scene(remote_scene_t *s, const remote_app_t *a, uint32_t now, int power)
{
    s->count = 0;
    s->revision = a->revision;
    s->brightness = a->book.brightness;
    s->asleep = a->screen.asleep;
    if (s->asleep) return;
    char buf[64];
    unsigned slot = remote_find(&a->book, a->session.link.peer);
    switch (a->page) {
    case PAGE_HOME:
        if (a->verified) {
            finder(s, a, now);
            return;
        }
        heading(s, "QuadREC");
        message(s, "運動相機遙控器", a->no_radio ? "藍牙未啟用" : a->read_only ? "名單無法讀取，暫停儲存" :
                a->book.count ? "選擇已配對的相機" : "加入第一台相機");
        if (!a->locked) {
            if (!a->no_radio)
                tile(s, 24, 268, 432, 86, GREEN, MINT, a->book.count ? "選擇相機" : "新增相機",
                     a->book.count ? UI_CAMERAS : UI_ADD, 0);
            tile(s, 24, 366, 432, 84, TILE, WHITE, "本機設定", UI_LOCAL, 0);
        }
        break;
    case PAGE_SCAN: case PAGE_CAMERAS:
        cameras(s, a, a->page == PAGE_SCAN);
        if (a->session.draining) {
            for (unsigned i = 0; i < s->count; ++i) s->elements[i].action = UI_NONE;
            tile(s, 18, 12, 444, 52, DARK, AMBER, "等待斷線，暫停操作", UI_NONE, 0);
        }
        break;
    case PAGE_DJI: {
        char code[8];
        short_id(code, a, a->found.peers[a->selected], true);
        snprintf(buf, sizeof(buf), "DJI  %s    選擇機型", code);
        heading(s, buf);
        tile(s, 24, 88, 432, 100, TILE, WHITE, "Action 2", UI_DJI, 0);
        tile(s, 24, 200, 432, 100, TILE, WHITE, "Osmo Action  /  360", UI_DJI, 1);
        line(s, 310, DIM, "Action 4  /  5 Pro  /  6  /  360");
        back(s);
        break;
    }
    case PAGE_PAIR:
        heading(s, "正在連線");
        device_id(buf, sizeof(buf), a, a->session.link.peer);
        message(s, buf, "首次配對請在相機上確認");
        if (a->session.link.peer.protocol == CAMERA_PROTOCOL_DJI_ACTION2) line(s, 240, MINT, "配對碼   5160");
        else if (a->session.state.pairing_code) {
            snprintf(buf, sizeof(buf), "配對碼   %04u", (unsigned)a->session.state.pairing_code);
            line(s, 240, MINT, buf);
        }
        tile(s, 24, 366, 432, 84, DARK, DIM, "取消", UI_BACK, 0);
        break;
    case PAGE_CLOSING:
        heading(s, "中斷連線");
        message(s, now - a->started_ms >= 8000 ? "仍在等待相機" : "正在結束連線", "尚未連接其他相機");
        if (now - a->started_ms >= 8000)
            tile(s, 24, 366, 432, 84, DARK, DIM, "取消操作並回清單", UI_BACK, 0);
        break;
    case PAGE_FAULT:
        heading(s, "藍牙無法中斷");
        message(s, "已取消換機", "請先確認相機是否在錄影");
        line(s, 264, DIM, "重啟後請重新選擇相機");
        tile(s, 24, 366, 432, 84, DARK, AMBER, "長按重啟遙控器", UI_RESTART, 0);
        break;
    case PAGE_OFFLINE:
        heading(s, "未連線");
        device_id(buf, sizeof(buf), a, a->session.link.peer);
        message(s, buf, a->session.uncertain ? "錄影結果未知，請確認機身" :
                a->pair_rejected ? "相機已拒絕配對" :
                a->pairing ? "配對未完成，請確認機身" : "請確認相機已開機");
        if (!a->locked) {
            bool repair = a->pair_rejected && !a->session.uncertain && slot != REMOTE_NONE &&
                          a->session.link.peer.protocol == CAMERA_PROTOCOL_DJI_RSDK;
            tile(s, 24, 268, 432, 86, GREEN, MINT, repair || a->pairing ? "重新配對" : "重新連線",
                 repair ? UI_REPAIR : UI_RETRY, repair ? slot : 0);
            tile(s, 24, 366, 432, 84, TILE, a->session.uncertain ? AMBER : WHITE,
                 a->session.uncertain ? "仍要離開這台相機" : "選擇相機", UI_LEAVE, 0);
        }
        break;
    case PAGE_LOCAL:
        if (power >= 0) snprintf(buf, sizeof(buf), "本機設定   %d%%", power);
        else snprintf(buf, sizeof(buf), "本機設定");
        heading(s, buf);
        snprintf(buf, sizeof(buf), "螢幕亮度     %u%%", a->book.brightness);
        row(s, 0, buf, UI_LIGHT, 0);
        if (a->book.sleep_seconds) snprintf(buf, sizeof(buf), "自動熄屏     %u 秒", a->book.sleep_seconds);
        else snprintf(buf, sizeof(buf), "自動熄屏     關閉");
        row(s, 1, buf, UI_SLEEP, 0);
        tile(s, 24, 268, 210, 86, TILE, WHITE, "鎖定觸控", UI_LOCK, 0);
        tile(s, 246, 268, 210, 86, TILE, WHITE, "硬體測試", UI_TEST, 0);
        back(s);
        break;
    case PAGE_MANAGE:
        device_id(buf, sizeof(buf), a, a->book.entries[a->selected].peer);
        heading(s, buf);
        row(s, 0, "連接相機", UI_SWITCH, a->selected);
        snprintf(buf, sizeof(buf), "機位     %s", name(&a->book.entries[a->selected]));
        row(s, 1, buf, UI_ALIAS, 0);
        if (a->book.entries[a->selected].peer.protocol == CAMERA_PROTOCOL_DJI_RSDK) {
            tile(s, 24, 268, 210, 86, TILE, WHITE, "重新配對", UI_REPAIR, a->selected);
            tile(s, 246, 268, 210, 86, TILE, WHITE, "移除相機", UI_FORGET, 0);
        } else row(s, 2, "移除相機", UI_FORGET, 0);
        back(s);
        break;
    case PAGE_FORGET:
        heading(s, "移除相機");
        device_id(buf, sizeof(buf), a, a->book.entries[a->selected].peer);
        message(s, buf, "只從遙控器的名單移除");
        tile(s, 24, 268, 432, 86, TILE, RED, "長按確認移除", UI_REMOVE, 0);
        back(s);
        break;
    case PAGE_SETTINGS:
        heading(s, "相機設定");
        row(s, 0, "相機資訊", UI_INFO, 0);
        if (a->options.count) {
            int position = 1;
            for (unsigned i = 1; i < a->options.count; ++i) {
                const remote_option_t *option = &a->options.items[i];
                if (!option->writable) continue;
                snprintf(buf, sizeof(buf), "%s    %s", option_title(option->key), choice(option));
                row(s, position++, buf, UI_GROUP, i);
            }
            if (position < 3 && a->options.items[0].writable)
                row(s, position++, option_title(a->options.items[0].key), UI_GROUP, 0);
            if (position < 3 && slot != REMOTE_NONE) row(s, position, "管理相機", UI_MANAGE, slot);
        } else if (slot != REMOTE_NONE) {
            if (a->session.link.peer.protocol == CAMERA_PROTOCOL_DJI_ACTION2)
                row(s, 1, a->book.entries[slot].auto_video ? "自動轉錄影     開啟" : "自動轉錄影     關閉", UI_AUTO, slot);
            row(s, 2, "管理相機", UI_MANAGE, slot);
        }
        back(s);
        break;
    case PAGE_CHOICES: {
        const remote_option_t *option = &a->options.items[a->group];
        heading(s, option_title(option->key));
        for (unsigned i = a->offset; i < option->count && i < a->offset + 3; ++i) {
            bool chosen = option->values[i].id == option->current;
            tile(s, 24, 72 + 98 * (int)(i - a->offset), 432, 86, chosen ? GREEN : TILE,
                 chosen ? MINT : WHITE, option->values[i].label, UI_VALUE, i);
        }
        if (option->count > 3) {
            tile(s, 24, 366, 210, 84, DARK, DIM, "返回", UI_BACK, 0);
            tile(s, 246, 366, 210, 84, TILE, WHITE, "下一頁", UI_NEXT, 0);
        } else back(s);
        break;
    }
    case PAGE_INFO: {
        device_id(buf, sizeof(buf), a, a->session.link.peer);
        heading(s, buf);
        const camera_snapshot_t *v = &a->session.state.snapshot;
        bool valid = now - a->session.report_ms < 5000;
        line(s, 106, MINT, valid && v->parameters_valid ? v->parameters : "拍攝格式   --");
        if (valid && v->remain_capacity_valid) snprintf(buf, sizeof(buf), "剩餘容量   %lu MB", (unsigned long)v->remain_capacity);
        else snprintf(buf, sizeof(buf), "剩餘容量   --");
        line(s, 180, WHITE, buf);
        if (valid && a->session.state.battery_valid) snprintf(buf, sizeof(buf), "相機電量   %u%%", v->battery);
        else snprintf(buf, sizeof(buf), "相機電量   --");
        line(s, 254, WHITE, buf);
        back(s);
        break;
    }
    case PAGE_TEST:
        for (unsigned i = 0; i < 9; ++i) {
            bool hit = a->test_points & (1U << i);
            snprintf(buf, sizeof(buf), "%u", i + 1);
            tile(s, 25 + (int)(i % 3) * 166, 22 + (int)(i / 3) * 120, 98, 89,
                 hit ? GREEN : TILE, hit ? MINT : WHITE, buf, UI_POINT, i);
        }
        snprintf(buf, sizeof(buf), "%s   REC %u   返回", a->test_points == 511 ? "九點完成" : "按鍵測試", a->test_keys);
        tile(s, 24, 366, 432, 84, DARK, DIM, buf, UI_BACK, 0);
        break;
    }
    if (a->locked) tile(s, 24, 366, 432, 84, TILE, WHITE, "長按解除鎖定", UI_UNLOCK, 0);
    if (a->hint) tile(s, 18, 13, 444, 52, DARK, AMBER, a->hint, UI_NONE, 0);
}

void remote_pointer(remote_app_t *a, const remote_scene_t *s, bool down, int x, int y, uint32_t now)
{
    bool first = !a->screen.touching;
    bool deliver = remote_screen_touch(&a->screen, down, now);
    if (first) {
        a->touch_action = UI_NONE;
        if (!deliver || s->asleep || s->revision != a->revision) return;
        for (unsigned i = 0; i < s->count; ++i) {
            const remote_element_t *e = &s->elements[i];
            if (e->action && x >= e->x && x < e->x + e->w && y >= e->y && y < e->y + e->h) {
                a->touch_action = e->action;
                a->touch_slot = e->slot;
                a->touch_revision = a->revision;
                a->touch_ms = now;
                a->touch_x = x;
                a->touch_y = y;
                break;
            }
        }
        return;
    }
    if (x - a->touch_x > 28 || a->touch_x - x > 28 || y - a->touch_y > 28 || a->touch_y - y > 28 ||
        a->revision != a->touch_revision) a->touch_action = UI_NONE;
    if (!down && a->touch_action) {
        remote_action_t action = a->touch_action;
        a->touch_action = UI_NONE;
        if ((action != UI_UNLOCK && action != UI_REMOVE && action != UI_RESTART) || now - a->touch_ms >= 900)
            remote_action(a, action, a->touch_slot, now);
    }
}
