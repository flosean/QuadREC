#include "remote_input.h"

bool remote_key_sample(remote_key_t *key, bool down, uint32_t now_ms)
{
    if (!key->sampled || down != key->down) {
        key->sampled = true;
        key->down = down;
        key->changed_ms = now_ms;
    }
    if (now_ms - key->changed_ms < 30) return false;
    bool press = down && key->armed;
    key->armed = !down;
    return press;
}

void remote_screen_wake(remote_screen_t *screen, uint32_t now_ms)
{
    screen->activity_ms = now_ms;
    screen->asleep = false;
}

bool remote_screen_idle(remote_screen_t *screen, uint32_t now_ms, uint32_t timeout_ms)
{
    if (!screen->touching && timeout_ms && now_ms - screen->activity_ms >= timeout_ms)
        screen->asleep = true;
    return screen->asleep;
}

bool remote_screen_touch(remote_screen_t *screen, bool down, uint32_t now_ms)
{
    if (down && screen->asleep) screen->consume = true;
    if (down || screen->touching) remote_screen_wake(screen, now_ms);
    screen->touching = down;
    if (!down) screen->consume = false;
    return down && !screen->consume;
}
