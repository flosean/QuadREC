#include "board.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_co5300.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_touch_cst9217.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lvgl.h"

enum { SIDE = 480, ROWS = 20, BUFFER_BYTES = SIDE * ROWS * 2, REC = GPIO_NUM_18 };
static const char *TAG = "remote_board";
static esp_lcd_panel_handle_t panel;
static esp_lcd_touch_handle_t touch;
static i2c_master_dev_handle_t pmu;
static bool awake;
static unsigned level;
static SemaphoreHandle_t completed;
static bool transfer_pending, transfer_failed, transfer_started;

/* Register values for the 480x480 glass, from Waveshare boards 0.3.9,
 * esp32_s3_touch_amoled_2_16/setup_device.c (Espressif Systems, CC0-1.0).
 * Retain MADCTL 0xa0. The generic CO5300 defaults target different glass. */
static const co5300_lcd_init_cmd_t init_cmds[] = {
    {0x11, NULL, 0, 600},
    {0xfe, (uint8_t[]){0x20}, 1, 0}, {0x19, (uint8_t[]){0x10}, 1, 0},
    {0x1c, (uint8_t[]){0xa0}, 1, 0}, {0xfe, (uint8_t[]){0x00}, 1, 0},
    {0xc4, (uint8_t[]){0x80}, 1, 0}, {0x3a, (uint8_t[]){0x55}, 1, 0},
    {0x35, (uint8_t[]){0x00}, 1, 0}, {0x53, (uint8_t[]){0x20}, 1, 0},
    {0x51, (uint8_t[]){0x00}, 1, 0}, {0x63, (uint8_t[]){0xff}, 1, 0},
    {0x2a, (uint8_t[]){0, 0, 1, 0xdf}, 4, 0},
    {0x2b, (uint8_t[]){0, 0, 1, 0xdf}, 4, 0},
    {0x36, (uint8_t[]){0xa0}, 1, 0}, {0x29, NULL, 0, 600},
};

uint32_t board_millis(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

bool board_key_down(void)
{
    return gpio_get_level(REC) == 0;
}

static bool flushed(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *event, void *ctx)
{
    BaseType_t wake = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t)ctx, &wake);
    return wake == pdTRUE;
}

/* LVGL permits a single in-flight flush with partial double buffering.
 * Keep the interrupt free of UI calls and bound the very first transfer. */
static void wait_transfer(lv_display_t *display)
{
    (void)display;
    if (!transfer_pending) return;
    if (xSemaphoreTake(completed, pdMS_TO_TICKS(500)) != pdTRUE) {
        ESP_LOGE(TAG, "Panel transfer timeout");
        transfer_failed = true;
    }
    transfer_pending = false;
}

static void flush(lv_display_t *display, const lv_area_t *a, uint8_t *data)
{
    if (transfer_failed) {
        lv_display_flush_ready(display);
        return;
    }
    lv_draw_rgb565_swap(data, lv_area_get_size(a));
    esp_err_t result = esp_lcd_panel_draw_bitmap(panel, a->x1, a->y1, a->x2 + 1, a->y2 + 1, data);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "Panel transfer failed: %s", esp_err_to_name(result));
        transfer_failed = true;
        lv_display_flush_ready(display);
    } else transfer_pending = transfer_started = true;
}

bool board_present_frame(void)
{
    wait_transfer(NULL);
    transfer_started = false;
    lv_refr_now(NULL);
    wait_transfer(NULL);
    return transfer_started && !transfer_failed;
}

static void align_update(lv_event_t *event)
{
    lv_area_t *a = lv_event_get_param(event);
    a->x1 &= ~1;
    a->y1 &= ~1;
    a->x2 |= 1;
    a->y2 |= 1;
}

static esp_err_t init_display(void)
{
    lv_init();
    lv_tick_set_cb(board_millis);
    lv_display_t *display = lv_display_create(SIDE, SIDE);
    ESP_RETURN_ON_FALSE(display, ESP_ERR_NO_MEM, TAG, "LVGL display");
    spi_bus_config_t bus = CO5300_PANEL_BUS_QSPI_CONFIG(38, 4, 5, 6, 7, BUFFER_BYTES);
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO), TAG, "QSPI");
    completed = xSemaphoreCreateBinary();
    ESP_RETURN_ON_FALSE(completed, ESP_ERR_NO_MEM, TAG, "Panel completion");
    esp_lcd_panel_io_spi_config_t io_cfg = CO5300_PANEL_IO_QSPI_CONFIG(12, flushed, completed);
    io_cfg.trans_queue_depth = 3;
    esp_lcd_panel_io_handle_t io;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi(SPI2_HOST, &io_cfg, &io), TAG, "Panel IO");
    static const co5300_vendor_config_t config = {
        .init_cmds = init_cmds, .init_cmds_size = sizeof(init_cmds) / sizeof(*init_cmds),
        .flags.use_qspi_interface = true,
    };
    const esp_lcd_panel_dev_config_t dev = {
        .reset_gpio_num = 39, .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16, .vendor_config = (void *)&config,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_co5300(io, &dev, &panel), TAG, "CO5300");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(panel), TAG, "Panel reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(panel), TAG, "Panel init");
    awake = true;
    void *first = heap_caps_malloc(BUFFER_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    void *second = heap_caps_malloc(BUFFER_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    ESP_RETURN_ON_FALSE(first, ESP_ERR_NO_MEM, TAG, "Draw buffer");
    if (!second) ESP_LOGW(TAG, "Using a single DMA draw buffer");
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, first, second, BUFFER_BYTES, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    lv_display_set_flush_wait_cb(display, wait_transfer);
    lv_display_add_event_cb(display, align_update, LV_EVENT_INVALIDATE_AREA, NULL);
    return ESP_OK;
}

esp_err_t board_display(bool on, unsigned brightness)
{
    if (transfer_failed) return ESP_FAIL;
    if (brightness < 1 || brightness > 100) return ESP_ERR_INVALID_ARG;
    if (on != awake) {
        ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(panel, on), TAG, "Panel power");
        awake = on;
        level = 0;
        if (on) lv_obj_invalidate(lv_screen_active());
    }
    if (on && brightness != level) {
        ESP_RETURN_ON_ERROR(esp_lcd_panel_co5300_set_brightness(panel, brightness), TAG, "Brightness");
        level = brightness;
    }
    return ESP_OK;
}

static esp_err_t init_i2c(void)
{
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_1, .sda_io_num = 15, .scl_io_num = 14,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
    };
    i2c_master_bus_handle_t bus;
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_cfg, &bus), TAG, "Shared I2C");
    const i2c_device_config_t power = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x34, .scl_speed_hz = 400000,
    };
    if (i2c_master_probe(bus, power.device_address, 30) != ESP_OK ||
        i2c_master_bus_add_device(bus, &power, &pmu) != ESP_OK) {
        ESP_LOGW(TAG, "No AXP2101 data");
    }
    esp_lcd_panel_io_i2c_config_t cfg = ESP_LCD_TOUCH_IO_I2C_CST9217_CONFIG();
    cfg.scl_speed_hz = 400000;
    esp_lcd_panel_io_handle_t io;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(bus, &cfg, &io), TAG, "Touch IO");
    /* The 2.16 BSP uses Waveshare's CST9217 driver for the CST9220.
     * Apply the same rotation in board_touch, with zero-based coordinates. */
    const esp_lcd_touch_config_t dev = {
        .x_max = SIDE, .y_max = SIDE, .rst_gpio_num = 40, .int_gpio_num = 11,
        .levels = {.reset = 0, .interrupt = 0},
    };
    return esp_lcd_touch_new_i2c_cst9217(io, &dev, &touch);
}

bool board_touch(bool *down, int *x, int *y)
{
    esp_lcd_touch_point_data_t point;
    uint8_t count = 0;
    if (esp_lcd_touch_read_data(touch) != ESP_OK ||
        esp_lcd_touch_get_data(touch, &point, &count, 1) != ESP_OK) return false;
    *down = count != 0;
    if (*down) {
        if (point.x >= SIDE || point.y >= SIDE) return false;
        *x = SIDE - 1 - point.y;
        *y = point.x;
    }
    return true;
}

/* Read only. Do not program charge current, voltage, TS or power rails. */
int board_battery(void)
{
    uint8_t status = 0, percent = 0;
    const uint8_t reg_status = 0, reg_percent = 0xa4;
    if (!pmu || i2c_master_transmit_receive(pmu, &reg_status, 1, &status, 1, 20) != ESP_OK ||
        !(status & (1 << 3)) ||
        i2c_master_transmit_receive(pmu, &reg_percent, 1, &percent, 1, 20) != ESP_OK ||
        percent > 100) return -1;
    return percent;
}

esp_err_t board_init(void)
{
    const gpio_config_t key = {
        .pin_bit_mask = 1ULL << REC, .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE, .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&key), TAG, "REC GPIO18");
    ESP_RETURN_ON_ERROR(init_display(), TAG, "AMOLED");
    return init_i2c();
}
