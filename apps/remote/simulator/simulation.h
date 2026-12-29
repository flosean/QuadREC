#pragma once
#include "remote_scene.h"

/* The viewer owns no radio, serial port, charger or real profile storage. */
void sim_init(void);
void sim_tick(uint32_t ms);
void sim_key(bool down);
void sim_pointer(bool down, int x, int y);
void sim_event(int key);
const remote_scene_t *sim_scene(void);
int sim_check(void);
bool sim_capture(const char *name);
bool sim_preview(const char *name);
