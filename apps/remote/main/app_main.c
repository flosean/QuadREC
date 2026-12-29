#include <stdatomic.h>
#include "board.h"
#include "remote_ble.h"
#include "remote_display.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "nvs.h"
#include "nvs_flash.h"

#define TAG "remote"
#define FONT(name) (remote_font_t){ _binary_remote_##name##_start, \
                    (uint32_t)(_binary_remote_##name##_end - _binary_remote_##name##_start) }
extern const uint8_t _binary_remote_small_start[], _binary_remote_small_end[];
extern const uint8_t _binary_remote_label_start[], _binary_remote_label_end[];
extern const uint8_t _binary_remote_digits_start[], _binary_remote_digits_end[];

typedef struct {
    uint32_t revision, ms;
    bool down, invalid;
    int x, y;
} contact_t;

static remote_app_t app;
static remote_scene_t generated, visible;
static QueueHandle_t contacts, frames;
static TaskHandle_t input_task;
static atomic_int battery = -1;
static bool writable;
/* One-shot recovery hint across a user-requested software restart. The
 * persistently saved list and last verified camera are left untouched. */
#define RECOVERY_BOOT 0x51524352u
static RTC_NOINIT_ATTR uint32_t recovery;

static bool load_book(remote_book_t *book)
{
    nvs_handle_t ns;
    esp_err_t result = nvs_open("remote", NVS_READONLY, &ns);
    if (result == ESP_ERR_NVS_NOT_FOUND) return true;
    if (result != ESP_OK) return false;
    uint8_t bytes[REMOTE_BOOK_SIZE];
    size_t size = sizeof(bytes);
    result = nvs_get_blob(ns, "cameras", bytes, &size);
    nvs_close(ns);
    return result == ESP_ERR_NVS_NOT_FOUND ||
           (result == ESP_OK && remote_restore(book, bytes, size));
}

static bool save_book(const uint8_t bytes[REMOTE_BOOK_SIZE])
{
    nvs_handle_t ns;
    if (!writable || nvs_open("remote", NVS_READWRITE, &ns) != ESP_OK) return false;
    esp_err_t result = nvs_set_blob(ns, "cameras", bytes, REMOTE_BOOK_SIZE);
    if (result == ESP_OK) result = nvs_commit(ns);
    nvs_close(ns);
    return result == ESP_OK;
}

static void control(void *arg)
{
    (void)arg;
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    bool first = true;
    uint32_t last = 0;
    for (;;) {
        remote_ble_poll(&app);
        uint32_t now = board_millis();
        bool pressed = remote_button(&app, board_key_down(), now);
        if (pressed) {
            ESP_LOGI(TAG, "REC press at %lu ms, generation %lu", (unsigned long)now,
                     (unsigned long)app.session.link.generation);
        }
        contact_t point;
        while (xQueueReceive(contacts, &point, 0) == pdPASS) {
            /* Never turn an I2C error, stale frame or interrupted gesture into
             * a tap. Consume the rest of that contact through finger-up. */
            if (point.invalid || point.revision != app.revision || point.revision != generated.revision) {
                app.touch_action = UI_NONE;
                app.screen.consume = point.down;
                remote_screen_touch(&app.screen, point.down, point.ms);
                continue;
            }
            remote_pointer(&app, &generated, point.down, point.x, point.y, point.ms);
        }
        now = board_millis();
        remote_tick(&app, now);
        if (app.restart_requested) {
            recovery = RECOVERY_BOOT;
            esp_restart();
        }
        if (first || pressed || app.revision != generated.revision || app.screen.asleep != generated.asleep ||
            (!app.screen.asleep && now - last >= 40)) {
            remote_scene(&generated, &app, now, battery);
            xQueueOverwrite(frames, &generated);
            first = false;
            last = now;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

static bool pending_update(void)
{
    esp_ota_img_states_t state;
    return esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
           state == ESP_OTA_IMG_PENDING_VERIFY;
}

static bool startup(void)
{
    frames = xQueueCreate(1, sizeof(remote_scene_t));
    contacts = xQueueCreate(12, sizeof(contact_t));
    if (!frames || !contacts || board_init() != ESP_OK) return false;
    if (!remote_display_init(FONT(small), FONT(label), FONT(digits))) return false;
    remote_book_t book = remote_defaults();
    bool nvs = nvs_flash_init() == ESP_OK;
    writable = nvs && load_book(&book);
    if (!writable) ESP_LOGW(TAG, "Cannot read camera list. Leaving existing data untouched");
    /* A failed first frame must never leave an invisible controller running.
     * Render with auto-connect suppressed before starting the BLE worker. */
    remote_book_t preview = book;
    preview.last = REMOTE_NONE;
    remote_app_init(&app, preview, save_book, remote_ble_submit, board_millis());
    app.read_only = !writable;
    remote_scene(&visible, &app, board_millis(), -1);
    if (board_display(true, visible.brightness) != ESP_OK) return false;
    remote_display_render(&visible);
    if (!board_present_initial_frame()) return false;
    bool radio = nvs && remote_ble_init();
    if (!radio) ESP_LOGE(TAG, "Bluetooth unavailable. Board diagnostics are still accessible");
    if (esp_reset_reason() == ESP_RST_SW && recovery == RECOVERY_BOOT) book.last = REMOTE_NONE;
    recovery = 0;
    remote_app_init(&app, book, save_book, remote_ble_submit, board_millis());
    app.read_only = !writable;
    app.no_radio = !radio;
    return xTaskCreatePinnedToCore(control, "remote_input", 6144, NULL, 6, &input_task, 1) == pdPASS;
}

void app_main(void)
{
    bool pending = pending_update();
    if (!startup()) {
        ESP_LOGE(TAG, "Remote startup failed");
        if (pending) esp_ota_mark_app_invalid_rollback_and_reboot();
        return;
    }
    if (pending) {
        if (app.no_radio || !writable) {
            esp_ota_mark_app_invalid_rollback_and_reboot();
            return;
        }
        ESP_ERROR_CHECK(esp_ota_mark_app_valid_cancel_rollback());
    }
    xTaskNotifyGive(input_task);
    uint32_t last_touch = 0, last_power = board_millis() - 5000, last_log = 0;
    contact_t point = {0};
    bool touched = false, reject = false;
    /* Only this task owns the display and the shared touch/PMU I2C bus. */
    for (;;) {
        uint32_t now = board_millis();
        if (now - last_touch >= 15) {
            last_touch = now;
            bool ok = board_touch(&point.down, &point.x, &point.y);
            if (!ok) reject = true;
            if (ok && (point.down || touched)) {
                point.invalid = reject;
                point.ms = now;
                point.revision = visible.revision;
                if (xQueueSend(contacts, &point, 0) == pdPASS) touched = point.down;
                else reject = true;
            }
            if (ok && !point.down && !touched) reject = false;
        }
        if (xQueueReceive(frames, &visible, 0) == pdPASS) {
            if (board_display(!visible.asleep, visible.brightness) != ESP_OK) ESP_LOGE(TAG, "Panel update failed");
            if (!visible.asleep) remote_display_render(&visible);
        }
        if (!visible.asleep) lv_timer_handler();
        if (now - last_power >= 5000) {
            last_power = now;
            battery = board_battery();
        }
        if (now - last_log >= 30000) {
            last_log = now;
            ESP_LOGI(TAG, "Internal free=%u low=%u largest=%u UI stack=%u",
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                     (unsigned)uxTaskGetStackHighWaterMark(NULL));
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}
