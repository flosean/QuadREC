#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* The primary is still handled by the normal pinned scan. Keep only the
 * highest-priority saved alternate seen in this same advertising window. */
typedef struct {
    uint8_t peers[4][7];
    uint8_t count;
    uint8_t skipped;
} ble_alternates_t;

typedef struct {
    uint8_t slot; /* one-based, zero means no match */
    int8_t rssi;
} ble_saved_match_t;

static inline void ble_saved_observe(const ble_alternates_t *list, ble_saved_match_t *match,
                                     const uint8_t address[6], uint8_t type, int8_t rssi)
{
    for (unsigned i = 0; i < list->count && i < 4; ++i) {
        if (match->slot && i + 1 >= match->slot) break;
        if (list->skipped & (1u << i)) continue;
        if (list->peers[i][6] == type && !memcmp(list->peers[i], address, 6)) {
            *match = (ble_saved_match_t){.slot = (uint8_t)(i + 1), .rssi = rssi};
            return;
        }
    }
}

/* Applies only to the next pinned scan. The callback runs on the BLE task. */
void ble_offer_alternates(const ble_alternates_t *list, bool (*allowed)(void));
unsigned ble_chosen_alternate(void);
