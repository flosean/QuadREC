#include <stdatomic.h>
#define TAG "remote"
#ifndef RR_REMOTE_BOOT_TEST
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

#define FONT(name) (remote_font_t){ _binary_remote_##name##_start, \
                    (uint32_t)(_binary_remote_##name##_end - _binary_remote_##name##_start) }
extern const uint8_t _binary_remote_small_start[], _binary_remote_small_end[];
extern const uint8_t _binary_remote_label_start[], _binary_remote_label_end[];
extern const uint8_t _binary_remote_digits_start[], _binary_remote_digits_end[];
#endif

typedef struct {
    uint32_t revision, ms;
    bool down, invalid;
    int x, y;
} contact_t;

static remote_app_t app;
typedef struct {
    remote_scene_t view;
    uint32_t generation, request, edge_ms;
} frame_t;
static frame_t generated, visible;
static atomic_bool panel_failed;
static QueueHandle_t contacts, frames;
static TaskHandle_t input_task;
static atomic_int battery = -1;
static bool writable;
/* One-shot recovery hint across a user-requested software restart. The
 * persistently saved list and last verified camera are left untouched. */
#define RECOVERY_BOOT 0x51524352u
static RTC_NOINIT_ATTR uint32_t recovery;

static bool submit_live(const remote_job_t *job)
{
    /* Do not start a new recording blind. A verified active recording
     * may still be stopped with the dedicated physical key. */
    if (panel_failed && job->type != JOB_CLOSE &&
        (job->type != JOB_RECORD || job->ticket.start)) return false;
    return remote_ble_submit(job);
}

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
    uint32_t last = 0, edge_ms = 0;
    for (;;) {
        remote_ble_poll(&app);
        uint32_t now = board_millis();
        bool down = board_key_down();
        if (down && !app.key_tracked) edge_ms = now;
        uint32_t previous = app.session.request;
        bool pressed = remote_button(&app, down, now);
        bool triggered = pressed && app.session.request != previous;
        if (triggered) {
            generated.generation = app.session.link.generation;
            generated.request = app.session.request;
            generated.edge_ms = edge_ms;
        }
        contact_t point;
        while (xQueueReceive(contacts, &point, 0) == pdPASS) {
            /* Never turn an I2C error, stale frame or interrupted gesture into
             * a tap. Consume the rest of that contact through finger-up. */
            if (panel_failed || point.invalid || point.revision != app.revision || point.revision != generated.view.revision) {
                app.touch_action = UI_NONE;
                app.screen.consume = point.down;
                remote_screen_touch(&app.screen, point.down, point.ms);
                continue;
            }
            remote_pointer(&app, &generated.view, point.down, point.x, point.y, point.ms);
        }
        now = board_millis();
        remote_tick(&app, now);
        if (app.restart_requested) {
            recovery = RECOVERY_BOOT;
            esp_restart();
        }
        if (first || pressed || app.revision != generated.view.revision || app.screen.asleep != generated.view.asleep ||
            (!app.screen.asleep && now - last >= 40)) {
            if (generated.generation != app.session.link.generation || !app.verified) generated.request = 0;
            remote_scene(&generated.view, &app, now, battery);
            xQueueOverwrite(frames, &generated);
            if (triggered) ESP_LOGI(TAG, "REC_INPUT g=%lu id=%lu start=%u edge=%lu queued=%lu",
                (unsigned long)generated.generation, (unsigned long)generated.request,
                (unsigned)app.session.requested_start, (unsigned long)generated.edge_ms,
                (unsigned long)app.session.queued_ms);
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

static bool startup(remote_book_t *ready)
{
    frames = xQueueCreate(1, sizeof(frame_t));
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
    remote_app_init(&app, preview, save_book, submit_live, board_millis());
    app.read_only = !writable;
    remote_scene(&visible.view, &app, board_millis(), -1);
    if (board_display(true, visible.view.brightness) != ESP_OK) return false;
    remote_display_render(&visible.view);
    if (!board_present_frame()) return false;
    bool radio = nvs && remote_ble_init();
    if (!radio) ESP_LOGE(TAG, "Bluetooth unavailable. Board diagnostics are still accessible");
    *ready = book;
    app.no_radio = !radio;
    return xTaskCreatePinnedToCore(control, "remote_input", 6144, NULL, 6, &input_task, 1) == pdPASS;
}

void app_main(void)
{
    bool pending = pending_update();
    remote_book_t book;
    if (!startup(&book)) {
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
    /* Launch only after the panel, queues and controller are ready. A
     * recovery boot suppresses this one connection, not the saved choice. */
    bool radio = !app.no_radio;
    uint8_t last = book.last;
    if (!radio || (esp_reset_reason() == ESP_RST_SW && recovery == RECOVERY_BOOT))
        book.last = REMOTE_NONE;
    recovery = 0;
    ESP_LOGI(TAG, "REMOTE_READY");
    remote_app_init(&app, book, save_book, submit_live, board_millis());
    app.book.last = last;
    app.read_only = !writable;
    app.no_radio = !radio;
    xTaskNotifyGive(input_task);
    uint32_t shown_generation = 0, shown_request = 0;
    uint32_t last_touch = 0, last_power = board_millis() - 5000, last_log = 0;
    contact_t point = {0};
    bool touched = false, reject = false;
    /* Only this task owns the display and the shared touch/PMU I2C bus. */
    for (;;) {
        uint32_t now = board_millis();
        if (!panel_failed && now - last_touch >= 15) {
            last_touch = now;
            bool ok = board_touch(&point.down, &point.x, &point.y);
            if (!ok) reject = true;
            if (ok && (point.down || touched)) {
                point.invalid = reject;
                point.ms = now;
                point.revision = visible.view.revision;
                if (xQueueSend(contacts, &point, 0) == pdPASS) touched = point.down;
                else reject = true;
            }
            if (ok && !point.down && !touched) reject = false;
        }
        if (!panel_failed && xQueueReceive(frames, &visible, 0) == pdPASS) {
            if (board_display(!visible.view.asleep, visible.view.brightness) != ESP_OK) {
                panel_failed = true;
                ESP_LOGE(TAG, "Panel update failed, new recordings disabled");
            } else if (!visible.view.asleep) {
                remote_display_render(&visible.view);
                if (visible.request && (visible.request != shown_request || visible.generation != shown_generation)) {
                    shown_generation = visible.generation;
                    shown_request = visible.request;
                    bool ok = board_present_frame();
                    ESP_LOGI(TAG, "REC_UI g=%lu id=%lu screen=%lu ok=%u", (unsigned long)shown_generation,
                             (unsigned long)shown_request, (unsigned long)board_millis(), (unsigned)ok);
                    if (!ok) panel_failed = true;
                }
            }
        }
        if (!panel_failed && !visible.view.asleep) lv_timer_handler();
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
