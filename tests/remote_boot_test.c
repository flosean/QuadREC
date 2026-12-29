/* Run the production S3 startup with failed peripherals and a saved peer.
 * Host stubs stop exactly when the suspended controller would be released. */
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include "remote_display.h"
#include "remote_ble.h"

#define RR_REMOTE_BOOT_TEST
#define RTC_NOINIT_ATTR
#define FONT(name) ((remote_font_t){.bytes = #name, .size = 1})
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_ERROR_CHECK(result) assert((result) == 0)
#define pdMS_TO_TICKS(n) (n)
#define portMAX_DELAY UINT32_MAX
enum { ESP_OK, ESP_ERR_NVS_NOT_FOUND, ESP_RST_SW, ESP_OTA_IMG_PENDING_VERIFY, MALLOC_CAP_INTERNAL };
enum { pdPASS = 1, pdTRUE = 1 };
typedef int esp_ota_img_states_t, esp_err_t, nvs_handle_t;
typedef void *QueueHandle_t, *TaskHandle_t;
enum { NVS_READONLY, NVS_READWRITE };

typedef enum {
    NORMAL, FRAME_QUEUE, TOUCH_QUEUE, BOARD, FONTS, BRIGHTNESS, PANEL, FLASH_INIT,
    BAD_BOOK, NO_RADIO, TASK_CREATE, FACTORY, RECOVER
} fault_t;

static fault_t fault;
static jmp_buf done;
static unsigned queue_count, presented, radio_calls, launches, marks, rollbacks, submissions;
static bool image_pending, task_created;
static bool allow_stop;
static uint8_t stored[REMOTE_BOOK_SIZE];
static int token;
static uint32_t board_millis(void) { return 300; }
static bool board_key_down(void) { return false; }
static int board_battery(void) { return 90; }
static bool board_touch(bool *down, int *x, int *y) { (void)down; (void)x; (void)y; return false; }
static int board_init(void) { return fault == BOARD; }
static int board_display(bool on, unsigned value)
{
    assert(on && value > 0);
    return fault == BRIGHTNESS;
}
bool remote_display_init(remote_font_t a, remote_font_t b, remote_font_t c)
{
    assert(a.bytes && b.bytes && c.bytes);
    return fault != FONTS;
}
void remote_display_render(const remote_scene_t *frame)
{
    assert(frame->count && !frame->asleep && !radio_calls && !submissions);
}
static bool board_present_frame(void)
{
    assert(!submissions && !radio_calls);
    ++presented;
    return fault != PANEL;
}
static int nvs_flash_init(void) { return fault == FLASH_INIT; }
static int nvs_open(const char *key, int mode, int *value)
{
    assert(!strcmp(key, "remote") && mode == NVS_READONLY);
    *value = 1;
    return fault == FACTORY ? ESP_ERR_NVS_NOT_FOUND : ESP_OK;
}
static int nvs_get_blob(int ns, const char *key, void *out, size_t *len)
{
    assert(ns == 1 && !strcmp(key, "cameras") && *len == sizeof(stored));
    memcpy(out, stored, *len);
    if (fault == BAD_BOOK) ((uint8_t *)out)[0] = 0xff;
    return ESP_OK;
}
static int nvs_set_blob(int n, const char *k, const void *v, size_t s)
{
    (void)n; (void)k; (void)v; (void)s;
    assert(0 && "Startup must not rewrite the book");
    return -1;
}
static int nvs_commit(int ns) { (void)ns; assert(0); return -1; }
static void nvs_close(int ns) { assert(ns == 1); }
static int esp_reset_reason(void) { return fault == RECOVER ? ESP_RST_SW : 0; }
static int esp_ota_get_running_partition(void) { return 42; }
static int esp_ota_get_state_partition(int part, int *state)
{
    assert(part == 42);
    *state = image_pending ? ESP_OTA_IMG_PENDING_VERIFY : 0;
    return ESP_OK;
}
static int esp_ota_mark_app_valid_cancel_rollback(void)
{
    assert(task_created && image_pending && presented && radio_calls && !submissions && !launches);
    ++marks;
    return ESP_OK;
}
static void esp_ota_mark_app_invalid_rollback_and_reboot(void)
{
    assert(image_pending && !marks && !submissions && !launches);
    ++rollbacks;
}
static QueueHandle_t xQueueCreate(unsigned n, size_t size)
{
    assert(size && n == (!queue_count ? 1U : 12U));
    ++queue_count;
    if (fault == FRAME_QUEUE && queue_count == 1) return NULL;
    if (fault == TOUCH_QUEUE && queue_count == 2) return NULL;
    return &token;
}
static int xTaskCreatePinnedToCore(void (*fn)(void *), const char *name, int stack, void *arg,
                                   int priority, TaskHandle_t *handle, int cpu)
{
    assert(fn && name && stack && !arg && priority && cpu == 1 && !submissions && presented);
    task_created = fault != TASK_CREATE;
    *handle = &token;
    return task_created;
}
static void xTaskNotifyGive(TaskHandle_t handle)
{
    assert(handle && task_created && (!image_pending || marks == 1));
    ++launches;
    longjmp(done, 1);
}
static void ulTaskNotifyTake(int all, uint32_t wait) { (void)all; (void)wait; assert(0); }
static void esp_restart(void) { assert(0); }
static void vTaskDelay(int ticks) { (void)ticks; assert(0); }
static void lv_timer_handler(void) { assert(0); }
static int xQueueReceive(QueueHandle_t q, void *v, int t) { (void)q; (void)v; (void)t; return 0; }
static void xQueueOverwrite(QueueHandle_t q, const void *v) { (void)q; (void)v; }
static int xQueueSend(QueueHandle_t q, const void *v, int t) { (void)q; (void)v; (void)t; return 0; }
bool remote_ble_init(void) { assert(presented && !submissions); ++radio_calls; return fault != NO_RADIO; }
bool remote_ble_submit(const remote_job_t *j)
{
    if (allow_stop) {
        assert(j->type == JOB_RECORD && !j->ticket.start);
        ++submissions;
        return true;
    }
    assert(j->type == JOB_CONNECT && j->remembered && j->link.peer.address[5] == 6);
    assert(task_created && presented && radio_calls && (!image_pending || marks));
    ++submissions;
    return true;
}
void remote_ble_poll(remote_app_t *instance) { (void)instance; assert(0); }
#include "../apps/remote/main/app_main.c"

static bool store_book(const uint8_t data[REMOTE_BOOK_SIZE])
{
    memcpy(stored, data, sizeof(stored));
    return true;
}
static void run(fault_t fail, bool update)
{
    fault = fail;
    image_pending = update;
    task_created = false;
    queue_count = presented = radio_calls = launches = marks = rollbacks = submissions = 0;
    recovery = fail == RECOVER ? RECOVERY_BOOT : 0;
    if (!setjmp(done)) app_main();
    bool no_interface = (fail >= FRAME_QUEUE && fail <= PANEL) || fail == TASK_CREATE;
    bool bad_flash = fail == FLASH_INIT || fail == BAD_BOOK;
    bool usable = !no_interface && !bad_flash && fail != NO_RADIO;
    bool launch = !no_interface && (!update || usable);
    assert(launches == (unsigned)launch);
    assert(marks == (unsigned)(update && usable));
    assert(rollbacks == (unsigned)(update && !usable));
    assert(submissions == (unsigned)(usable && fail != FACTORY && fail != RECOVER));
    if (fail >= FRAME_QUEUE && fail <= PANEL) assert(!radio_calls);
    if (launch) {
        assert(app.read_only == bad_flash);
        assert(app.no_radio == (fail == FLASH_INIT || fail == NO_RADIO));
        if (fail == RECOVER || fail == NO_RADIO) assert(app.book.count == 1 && app.book.last == 0);
        if (fail == FACTORY || bad_flash) assert(!app.book.count);
        assert(!recovery);
    }
}

int main(void)
{
    remote_book_t book = remote_defaults(), live;
    remote_peer_t peer = {CAMERA_PROTOCOL_DJI_ACTION2, {1,2,3,4,5,6}, 0};
    assert(remote_remember(&book, peer) && remote_save(&live, &book, store_book));
    for (int f = NORMAL; f <= RECOVER; ++f) {
        run((fault_t)f, false);
        run((fault_t)f, true);
    }
    allow_stop = true;
    unsigned before = submissions;
    panel_failed = true;
    remote_job_t press = {.type = JOB_RECORD, .ticket = {.start = true}};
    assert(!submit_live(&press) && submissions == before);
    press.ticket.start = false;
    assert(submit_live(&press) && submissions == before + 1);
    puts("Remote S3 startup: 26 normal/pending boot paths, display failures, read-only NVS and rollback gates passed.");
    return 0;
}
