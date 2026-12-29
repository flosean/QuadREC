#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    unsigned scans, links, drops, reason, last_loss_ms, gatt_timeouts;
    int signal_dbm;
    const char *step;
} ble_link_stats_t;

/* Only called by the management client. No RSSI polling during flight. */
ble_link_stats_t ble_link_stats(void);
void ble_target_scan(bool first_link);
void ble_discovery_timeout(void);
bool ble_services_discovered(void);

/* Stay responsive for a recently seen peer, then reduce radio duty cycle. */
static inline unsigned ble_target_window(unsigned misses, bool pairing, bool awaiting_first, int64_t uptime_us)
{
    /* The aircraft often powers up well before the camera. */
    if (pairing || misses < 12 || (awaiting_first && uptime_us < 60000000)) return 0x50;
    return misses < 15 ? 0x30 : 0x20;
}
