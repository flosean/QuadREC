#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t changed_ms;
    bool sampled, down, armed;
} remote_key_t;

/* Sample logical presses. Require a stable release before the first shot
 * and between shots. Holding the key never repeats. */
bool remote_key_sample(remote_key_t *key, bool down, uint32_t now_ms);

typedef struct {
    uint32_t activity_ms;
    bool asleep, touching, consume;
} remote_screen_t;

void remote_screen_wake(remote_screen_t *screen, uint32_t now_ms);
bool remote_screen_idle(remote_screen_t *screen, uint32_t now_ms, uint32_t timeout_ms);
/* Returns the state to present to the touch UI. A wake gesture and
 * everything up to the finger release are suppressed. */
bool remote_screen_touch(remote_screen_t *screen, bool down, uint32_t now_ms);
