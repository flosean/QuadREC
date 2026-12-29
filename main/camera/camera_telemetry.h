#pragma once
#include "camera_metrics.h"
#include "management/settings.h"

static inline void camera_telemetry_apply(camera_telemetry_t *monitor, uint32_t now_ms,
                                          const rr_settings_t *settings, camera_controller_state_t *state)
{
    const camera_policy_t policy = {
        .link_paused = settings->link_paused,
        .action2_auto_video = settings->action2_auto_video,
        .heads_up_warnings = settings->heads_up_warnings,
        .low_battery_percent = settings->low_battery_percent,
        .low_remaining_seconds = settings->low_remaining_seconds,
    };
    camera_metrics_apply(monitor, now_ms, &policy, state);
}
