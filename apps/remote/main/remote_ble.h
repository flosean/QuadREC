#pragma once
#include "remote_app.h"

/* The controller submits copied jobs and drains events on its own task. */
bool remote_ble_init(void);
bool remote_ble_submit(const remote_job_t *job);
void remote_ble_poll(remote_app_t *app);
