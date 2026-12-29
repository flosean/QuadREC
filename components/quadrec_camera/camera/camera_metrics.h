#pragma once
#include "camera_types.h"

typedef struct {
    bool link_paused, action2_auto_video, heads_up_warnings;
    uint8_t low_battery_percent;
    uint16_t low_remaining_seconds;
} camera_policy_t;

/* One monitor per link. Reset it on every change of camera, even within a model. */
typedef struct {
    camera_protocol_t protocol;
    bool observed, was_recording, timing;
    bool low_battery, low_time;
    uint32_t last_fresh_ms, started_ms;
} camera_telemetry_t;

void camera_metrics_apply(camera_telemetry_t *monitor, uint32_t now_ms,
                          const camera_policy_t *policy, camera_controller_state_t *state);
