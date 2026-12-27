/*
 * SPDX-FileCopyrightText: 2026 Waveshare
 * SPDX-License-Identifier: Apache-2.0
 * Modified by RotorREC. Rotate the display and apply the panel offset on the rotated axis.
 */
#include "LVGL_Driver.h"

static const char *TAG_LVGL = "WS_LVGL";

static lv_color_t buf1[LVGL_BUF_LEN], buf2[LVGL_BUF_LEN];
lv_disp_draw_buf_t disp_buf;
lv_disp_drv_t disp_drv;
lv_disp_t *disp;

void example_increase_lvgl_tick(void *arg)
{
    lv_tick_inc(EXAMPLE_LVGL_TICK_PERIOD_MS);
}

bool example_notify_lvgl_flush_ready(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_io_event_data_t *edata, void *user_ctx)
{
    lv_disp_flush_ready(user_ctx);
    return false;
}

void example_lvgl_flush_cb(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_map)
{
    bool swapped = drv->rotated == LV_DISP_ROT_90 || drv->rotated == LV_DISP_ROT_270;
    int x = swapped ? 0 : Offset_X, y = swapped ? Offset_X : Offset_Y;
    esp_lcd_panel_draw_bitmap(drv->user_data, area->x1 + x, area->y1 + y, area->x2 + x + 1, area->y2 + y + 1, color_map);
}

void example_lvgl_port_update_callback(lv_disp_drv_t *drv)
{
    const unsigned r = drv->rotated;
    if (r > LV_DISP_ROT_270) return;
    esp_lcd_panel_swap_xy(drv->user_data, r == LV_DISP_ROT_90 || r == LV_DISP_ROT_270);
    esp_lcd_panel_mirror(drv->user_data, r == LV_DISP_ROT_NONE || r == LV_DISP_ROT_90,
                        r == LV_DISP_ROT_90 || r == LV_DISP_ROT_180);
}

void LVGL_Init(void)
{
    ESP_LOGI(TAG_LVGL, "Initialize LVGL library");
    lv_init();

    lv_disp_draw_buf_init(&disp_buf, buf1, buf2, LVGL_BUF_LEN);

    ESP_LOGI(TAG_LVGL, "Register display driver to LVGL");
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = EXAMPLE_LCD_H_RES;
    disp_drv.ver_res = EXAMPLE_LCD_V_RES;

    disp_drv.flush_cb = example_lvgl_flush_cb;
    disp_drv.drv_update_cb = example_lvgl_port_update_callback;
    disp_drv.draw_buf = &disp_buf;
    disp_drv.user_data = panel_handle;
    ESP_LOGI(TAG_LVGL,"Register display indev to LVGL");
    disp = lv_disp_drv_register(&disp_drv);

    ESP_LOGI(TAG_LVGL, "Install LVGL tick timer");

    const esp_timer_create_args_t lvgl_tick_timer_args = {
        .callback = &example_increase_lvgl_tick,
        .name = "lvgl_tick"
    };

    esp_timer_handle_t lvgl_tick_timer = NULL;
    ESP_ERROR_CHECK(esp_timer_create(&lvgl_tick_timer_args, &lvgl_tick_timer));
    ESP_ERROR_CHECK(esp_timer_start_periodic(lvgl_tick_timer, EXAMPLE_LVGL_TICK_PERIOD_MS * 1000));
}
