#pragma once
#include "remote_session.h"

/* The BLE worker is the sole caller after initialization. */
bool remote_gopro_init(void);
bool remote_gopro_open(remote_peer_t peer);
void remote_gopro_retire(void);
/* 1 = fresh report, 0 = nothing due, -1 = retire link. */
int remote_gopro_poll(camera_controller_state_t *state, bool final);
/* 1 = sent, 0 = rejected or stale, -1 = unknown. Never retry a shutter. */
int remote_gopro_record(remote_ticket_t ticket);
