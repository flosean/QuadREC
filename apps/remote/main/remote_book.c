#include "remote_book.h"
#include <string.h>

remote_book_t remote_defaults(void)
{
    return (remote_book_t){.last = REMOTE_NONE, .brightness = 70, .sleep_seconds = 30};
}

unsigned remote_find(const remote_book_t *book, remote_peer_t peer)
{
    for (unsigned i = 0; i < book->count; ++i)
        if (remote_same_peer(book->entries[i].peer, peer)) return i;
    return REMOTE_NONE;
}

static bool valid_peer(remote_peer_t peer)
{
    return peer.protocol >= CAMERA_PROTOCOL_DJI_RSDK && peer.protocol <= CAMERA_PROTOCOL_DJI_NANO &&
           peer.type <= 1 && memcmp(peer.address, (uint8_t[6]){0}, 6) != 0;
}

bool remote_remember(remote_book_t *book, remote_peer_t verified)
{
    if (!valid_peer(verified)) return false;
    unsigned slot = remote_find(book, verified);
    if (slot == REMOTE_NONE) {
        if (book->count == REMOTE_MAX) return false;
        slot = book->count++;
        book->entries[slot] = (remote_entry_t){.peer = verified};
    }
    book->last = (uint8_t)slot;
    return true;
}

bool remote_forget(remote_book_t *book, unsigned slot)
{
    if (slot >= book->count) return false;
    if (slot == book->last) book->last = REMOTE_NONE;
    else if (book->last != REMOTE_NONE && slot < book->last) --book->last;
    --book->count;
    memmove(&book->entries[slot], &book->entries[slot + 1],
            (book->count - slot) * sizeof(book->entries[0]));
    book->entries[book->count] = (remote_entry_t){0};
    return true;
}

static bool valid(const remote_book_t *b)
{
    if (b->count > REMOTE_MAX || (b->last != REMOTE_NONE && b->last >= b->count) ||
        b->brightness < 10 || b->brightness > 100 ||
        (b->sleep_seconds != 0 && b->sleep_seconds != 15 && b->sleep_seconds != 30 &&
         b->sleep_seconds != 60)) return false;
    for (unsigned i = 0; i < b->count; ++i) {
        const remote_entry_t *e = &b->entries[i];
        if (!valid_peer(e->peer) || e->alias >= REMOTE_ALIASES ||
            (e->auto_video && e->peer.protocol != CAMERA_PROTOCOL_DJI_ACTION2) ||
            remote_find(b, e->peer) != i) return false;
    }
    return true;
}

/* A single atomic NVS blob. Keep enum widths and C struct padding out of flash. */
bool remote_save(remote_book_t *live, const remote_book_t *b, remote_writer_t write)
{
    if (!valid(b)) return false;
    uint8_t data[REMOTE_BOOK_SIZE] = {1, b->count, b->last, b->brightness, b->sleep_seconds, 0};
    for (unsigned i = 0; i < b->count; ++i) {
        const remote_entry_t *e = &b->entries[i];
        uint8_t *p = data + 6 + 10 * i;
        p[0] = (uint8_t)e->peer.protocol;
        memcpy(p + 1, e->peer.address, 6);
        p[7] = e->peer.type;
        p[8] = e->alias;
        p[9] = e->auto_video;
    }
    if (!write(data)) return false;
    *live = *b;
    return true;
}

bool remote_restore(remote_book_t *live, const uint8_t *data, size_t len)
{
    if (len != REMOTE_BOOK_SIZE || data[0] != 1 || data[1] > REMOTE_MAX || data[5]) return false;
    remote_book_t b = {.count = data[1], .last = data[2], .brightness = data[3], .sleep_seconds = data[4]};
    for (unsigned i = 0; i < b.count; ++i) {
        const uint8_t *p = data + 6 + 10 * i;
        if (p[9] > 1) return false;
        remote_entry_t *e = &b.entries[i];
        e->peer.protocol = (camera_protocol_t)p[0];
        memcpy(e->peer.address, p + 1, 6);
        e->peer.type = p[7];
        e->alias = p[8];
        e->auto_video = p[9] != 0;
    }
    if (!valid(&b)) return false;
    *live = b;
    return true;
}
