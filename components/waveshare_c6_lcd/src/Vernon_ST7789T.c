/*
 * SPDX-FileCopyrightText: 2021-2022 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Modified by RotorREC. Share panel commands and preserve the Waveshare initialization sequence.
 */

#include <assert.h>
#include <stdlib.h>
#include <sys/cdefs.h>
#include "sdkconfig.h"
#if CONFIG_LCD_ENABLE_DEBUG_LOG
#define LOG_LOCAL_LEVEL ESP_LOG_DEBUG
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_lcd_panel_interface.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_commands.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_check.h"
#include "Vernon_ST7789T.h"

static const char *TAG = "lcd_panel.st7789t";

typedef struct {
    esp_lcd_panel_t base;
    esp_lcd_panel_io_handle_t io;
    int reset_pin, x_gap, y_gap;
    bool reset_level;
    uint8_t bytes_per_pixel, madctl;
} st7789t_panel_t;

static st7789t_panel_t *device(esp_lcd_panel_t *panel)
{
    return __containerof(panel, st7789t_panel_t, base);
}

static esp_err_t panel_delete(esp_lcd_panel_t *panel)
{
    st7789t_panel_t *p = device(panel);
    if (p->reset_pin >= 0) gpio_reset_pin(p->reset_pin);
    ESP_LOGD(TAG, "del st7789t panel @%p", p);
    free(p);
    return ESP_OK;
}

static esp_err_t panel_reset(esp_lcd_panel_t *panel)
{
    st7789t_panel_t *p = device(panel);
    if (p->reset_pin >= 0) {
        gpio_set_level(p->reset_pin, p->reset_level);
        vTaskDelay(pdMS_TO_TICKS(10));
        gpio_set_level(p->reset_pin, !p->reset_level);
        vTaskDelay(pdMS_TO_TICKS(10));
    } else {
        esp_lcd_panel_io_tx_param(p->io, LCD_CMD_SWRESET, NULL, 0);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return ESP_OK;
}

static esp_err_t panel_init(esp_lcd_panel_t *panel)
{
    /* Waveshare's power-on sequence. The original D0 transfer sends only A4.
     * The first mirror command applies the configured color order. */
    static const struct { uint8_t cmd, count, data[14]; } init[] = {
        {LCD_CMD_MADCTL, 1, {0x00}}, {LCD_CMD_COLMOD, 1, {0x55}},
        {0xB0, 2, {0x00, 0xE8}}, {0xB2, 5, {0x0C, 0x0C, 0x00, 0x33, 0x33}}, /* Porch */
        {0xB7, 1, {0x75}}, {0xBB, 1, {0x1A}}, {0xC0, 1, {0x80}}, /* Gate, VCOM 1.175 V, LCM */
        {0xC2, 2, {0x01, 0xFF}}, {0xC3, 1, {0x13}}, {0xC4, 1, {0x20}}, /* VRH and VDV */
        {0xC6, 1, {0x0F}}, {0xD0, 1, {0xA4}}, /* 60 Hz, power control */
        {0xE0, 14, {0xD0, 0x0D, 0x14, 0x0D, 0x0D, 0x09, 0x38, 0x44, 0x4E, 0x3A, 0x17, 0x18, 0x2F, 0x30}},
        {0xE1, 14, {0xD0, 0x09, 0x0F, 0x08, 0x07, 0x14, 0x37, 0x44, 0x4D, 0x38, 0x15, 0x16, 0x2C, 0x2E}},
        {LCD_CMD_INVON, 0, {0}}, {LCD_CMD_DISPON, 0, {0}}, {LCD_CMD_RAMWR, 0, {0}},
    };
    esp_lcd_panel_io_handle_t io = device(panel)->io;
    esp_lcd_panel_io_tx_param(io, LCD_CMD_SLPOUT, NULL, 0);
    vTaskDelay(pdMS_TO_TICKS(100));
    for (size_t i = 0; i < sizeof(init) / sizeof(init[0]); ++i)
        esp_lcd_panel_io_tx_param(io, init[i].cmd, init[i].count ? init[i].data : NULL, init[i].count);
    return ESP_OK;
}

static void window(esp_lcd_panel_io_handle_t io, int cmd, int first, int end)
{
    int last = end - 1;
    uint8_t bounds[] = {first >> 8, first, last >> 8, last};
    esp_lcd_panel_io_tx_param(io, cmd, bounds, sizeof(bounds));
}

static esp_err_t draw_bitmap(esp_lcd_panel_t *panel, int x0, int y0, int x1, int y1, const void *pixels)
{
    assert(x0 < x1 && y0 < y1 && "start position must be smaller than end position");
    st7789t_panel_t *p = device(panel);
    window(p->io, LCD_CMD_CASET, x0 + p->x_gap, x1 + p->x_gap);
    window(p->io, LCD_CMD_RASET, y0 + p->y_gap, y1 + p->y_gap);
    esp_lcd_panel_io_tx_color(p->io, LCD_CMD_RAMWR, pixels, (x1 - x0) * (y1 - y0) * p->bytes_per_pixel);
    return ESP_OK;
}

static esp_err_t panel_invert(esp_lcd_panel_t *panel, bool invert)
{
    esp_lcd_panel_io_tx_param(device(panel)->io, invert ? LCD_CMD_INVON : LCD_CMD_INVOFF, NULL, 0);
    return ESP_OK;
}

static esp_err_t display_on(esp_lcd_panel_t *panel, bool on)
{
    esp_lcd_panel_io_tx_param(device(panel)->io, on ? LCD_CMD_DISPON : LCD_CMD_DISPOFF, NULL, 0);
    return ESP_OK;
}

static esp_err_t orientation(esp_lcd_panel_t *panel, uint8_t mask, uint8_t bits)
{
    st7789t_panel_t *p = device(panel);
    p->madctl = (p->madctl & ~mask) | bits;
    esp_lcd_panel_io_tx_param(p->io, LCD_CMD_MADCTL, &p->madctl, 1);
    return ESP_OK;
}

static esp_err_t mirror(esp_lcd_panel_t *panel, bool x, bool y)
{
    return orientation(panel, LCD_CMD_MX_BIT | LCD_CMD_MY_BIT, (x ? LCD_CMD_MX_BIT : 0) | (y ? LCD_CMD_MY_BIT : 0));
}

static esp_err_t swap_xy(esp_lcd_panel_t *panel, bool swap)
{
    return orientation(panel, LCD_CMD_MV_BIT, swap ? LCD_CMD_MV_BIT : 0);
}

static esp_err_t set_gap(esp_lcd_panel_t *panel, int x, int y)
{
    device(panel)->x_gap = x;
    device(panel)->y_gap = y;
    return ESP_OK;
}

esp_err_t esp_lcd_new_panel_st7789t(esp_lcd_panel_io_handle_t io,
                                    const esp_lcd_panel_dev_st7789t_config_t *cfg, esp_lcd_panel_handle_t *out)
{
#if CONFIG_LCD_ENABLE_DEBUG_LOG
    esp_log_level_set(TAG, ESP_LOG_DEBUG);
#endif
    ESP_RETURN_ON_FALSE(io && cfg && out, ESP_ERR_INVALID_ARG, TAG, "invalid argument");
    st7789t_panel_t *p = calloc(1, sizeof(*p));
    ESP_RETURN_ON_FALSE(p, ESP_ERR_NO_MEM, TAG, "no mem for st7789t panel");
    esp_err_t ret = ESP_OK;
    p->reset_pin = cfg->reset_gpio_num;
    if (p->reset_pin >= 0) {
        gpio_config_t pin = {.mode = GPIO_MODE_OUTPUT, .pin_bit_mask = 1ULL << p->reset_pin};
        ESP_GOTO_ON_ERROR(gpio_config(&pin), err, TAG, "configure GPIO for RST line failed");
    }
    ESP_GOTO_ON_FALSE(cfg->rgb_endian == LCD_RGB_ENDIAN_RGB || cfg->rgb_endian == LCD_RGB_ENDIAN_BGR,
                      ESP_ERR_NOT_SUPPORTED, err, TAG, "unsupported color space");
    ESP_GOTO_ON_FALSE(cfg->bits_per_pixel == 16 || cfg->bits_per_pixel == 18,
                      ESP_ERR_NOT_SUPPORTED, err, TAG, "unsupported pixel width");
    p->io = io;
    p->madctl = cfg->rgb_endian == LCD_RGB_ENDIAN_BGR ? LCD_CMD_BGR_BIT : 0;
    p->bytes_per_pixel = cfg->bits_per_pixel == 16 ? 2 : 3; /* RGB666 uses three bytes. */
    p->reset_level = cfg->flags.reset_active_high;
    p->base = (esp_lcd_panel_t){
        .del = panel_delete, .reset = panel_reset, .init = panel_init, .draw_bitmap = draw_bitmap,
        .invert_color = panel_invert, .set_gap = set_gap, .mirror = mirror, .swap_xy = swap_xy,
        .disp_on_off = display_on,
    };
    *out = &p->base;
    ESP_LOGD(TAG, "new st7789t panel @%p", p);
    return ESP_OK;
err:
    if (p->reset_pin >= 0) gpio_reset_pin(p->reset_pin);
    free(p);
    return ret;
}
