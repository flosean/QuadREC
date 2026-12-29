#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

enum { A2_CAPACITY = 5, A2_KEY_SIZE = 7 };
typedef struct {
    uint8_t count;
    uint8_t peer[A2_CAPACITY][A2_KEY_SIZE]; /* BLE address + address type, newest first */
} action2_profiles_t;

/* All 48 factory bits fit in 15 decimal digits, without truncation or hashing.
 * Use a range disjoint from the old shared ID. This is not a secret. */
static inline bool action2_device_id(const uint8_t mac[6], uint8_t digits[15])
{
    uint64_t value = 0;
    for (unsigned i = 0; i < 6; ++i) value = (value << 8) | mac[i];
    if (!value || value == UINT64_C(0xffffffffffff)) return false;
    value += UINT64_C(300000000000000);
    for (unsigned i = 15; i; --i) {
        digits[i - 1] = (uint8_t)('0' + value % 10);
        value /= 10;
    }
    return true;
}

static inline bool action2_peer_valid(const uint8_t key[7])
{
    static const uint8_t zero[6] = {0};
    return key[6] <= 1 && memcmp(key, zero, 6) != 0;
}

static inline bool action2_profiles_valid(const action2_profiles_t *list)
{
    if (!list->count || list->count > A2_CAPACITY) return false;
    for (unsigned i = 0; i < list->count; ++i) {
        if (!action2_peer_valid(list->peer[i])) return false;
        for (unsigned j = 0; j < i; ++j)
            if (!memcmp(list->peer[i], list->peer[j], A2_KEY_SIZE)) return false;
    }
    return true;
}

static inline bool action2_promote(action2_profiles_t *list, const uint8_t key[7])
{
    if (!action2_peer_valid(key) || list->count > A2_CAPACITY) return false;
    unsigned i = 0;
    while (i < list->count && memcmp(list->peer[i], key, A2_KEY_SIZE)) ++i;
    if (i == list->count && list->count < A2_CAPACITY) ++list->count;
    if (i == A2_CAPACITY) --i;
    uint8_t copy[A2_KEY_SIZE];
    memcpy(copy, key, sizeof(copy));
    memmove(list->peer + 1, list->peer, i * A2_KEY_SIZE);
    memcpy(list->peer[0], copy, sizeof(copy));
    return true;
}
