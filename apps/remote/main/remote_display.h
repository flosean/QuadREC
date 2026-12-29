#pragma once
#include "remote_scene.h"

typedef struct {
    const void *bytes;
    uint32_t size;
} remote_font_t;

/* Call only on the task that owns LVGL, after display creation. */
bool remote_display_init(remote_font_t small_text, remote_font_t label, remote_font_t digits);
void remote_display_render(const remote_scene_t *scene);
