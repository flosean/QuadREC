#pragma once
#include "remote_session.h"
#include <stddef.h>

enum { REMOTE_MAX = 5, REMOTE_NONE = 255, REMOTE_ALIASES = 7, REMOTE_BOOK_SIZE = 6 + 10 * REMOTE_MAX };

typedef struct {
    remote_peer_t peer;
    uint8_t alias;
    bool auto_video;
} remote_entry_t;

typedef struct {
    uint8_t count, last, brightness, sleep_seconds;
    remote_entry_t entries[REMOTE_MAX];
} remote_book_t;

typedef bool (*remote_writer_t)(const uint8_t data[REMOTE_BOOK_SIZE]);
remote_book_t remote_defaults(void);
unsigned remote_find(const remote_book_t *book, remote_peer_t peer);
/* Change a candidate copy. The live list changes only after a durable write. */
bool remote_remember(remote_book_t *candidate, remote_peer_t verified);
bool remote_forget(remote_book_t *candidate, unsigned slot);
bool remote_save(remote_book_t *live, const remote_book_t *candidate, remote_writer_t write);
bool remote_restore(remote_book_t *live, const uint8_t *data, size_t len);
