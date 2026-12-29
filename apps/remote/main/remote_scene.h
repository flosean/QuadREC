#pragma once
#include "remote_app.h"

enum { REMOTE_ELEMENTS = 32 };
typedef enum { BOX, SMALL, LABEL, DIGITS } element_kind_t;
typedef struct {
    int16_t x, y, w, h;
    uint32_t color;
    uint8_t kind, radius, border;
    char text[64];
    remote_action_t action;
    unsigned slot;
} remote_element_t;

typedef struct {
    remote_element_t elements[REMOTE_ELEMENTS];
    unsigned count, revision;
    bool asleep;
    uint8_t brightness;
} remote_scene_t;

void remote_scene(remote_scene_t *scene, const remote_app_t *app, uint32_t now, int power);
void remote_pointer(remote_app_t *app, const remote_scene_t *scene, bool down, int x, int y, uint32_t now);
