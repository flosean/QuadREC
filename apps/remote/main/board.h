#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/* Waveshare ESP32-S3-Touch-AMOLED-2.16 only. The UI task owns LVGL,
 * panel IO and all I2C transactions. The key task only reads GPIO18. */
esp_err_t board_init(void);
uint32_t board_millis(void);
bool board_key_down(void);
bool board_touch(bool *down, int *x, int *y);
esp_err_t board_display(bool awake, unsigned brightness);
/* Synchronous DMA completion only at boot and on a new REC request. */
bool board_present_frame(void);
int board_battery(void);
