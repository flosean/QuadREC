/* Flight owns auto-reconnect and its original single-camera NVS profile. */
#ifndef RR_NANO_HOST_TEST
#include "ble.h"
#include "connect_logic.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "management/management.h"
#include "nvs.h"
#endif
#include "dji_nano.h"
#include "nano_session.h"
#include "camera_picker.h"
#include <string.h>

#define TAG "DJI_NANO"
#define NANO_NS "dji_nano"
static uint8_t s_profile[7], s_identifier[16];
static bool s_saved;

static bool save_target(void)
{
    uint8_t target[7];
    ble_diagnostics_t d;
    ble_get_diagnostics(&d);
    memcpy(target, s_ble_profile.remote_bda, 6);
    target[6] = d.address_type;
    if (!picker_matches(target, target[6])) return false;
    if (s_saved && !memcmp(s_profile, target, sizeof(target))) return true;
    nvs_handle_t h;
    if (nvs_open(NANO_NS, NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t err = nvs_set_blob(h, "target", target, sizeof(target));
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) return false;
    memcpy(s_profile, target, sizeof(target));
    s_saved = true;
    return true;
}

static camera_phase_t run_session(bool *profile_error, bool *targeted)
{
    nano_session_t link;
    if (!nano_session_begin(&link, s_identifier, true)) return CAMERA_PHASE_SUBSCRIBE_FAILED;
    bool saved = false;
    while (s_ble_profile.connection_status.is_connected && connect_logic_get_state() == BLE_CONNECTED) {
        vTaskDelay(pdMS_TO_TICKS(120));
        camera_phase_t phase = nano_session_check(&link);
        if (phase == CAMERA_PHASE_RECONNECTING || phase == CAMERA_PHASE_PAIR_REJECTED ||
            phase == CAMERA_PHASE_SUBSCRIBE_FAILED) return phase;
        if (!saved && phase == CAMERA_PHASE_READY) {
            if (!save_target()) {
                ESP_LOGE(TAG, "Cannot persist Nano target");
                *profile_error = true;
                return CAMERA_PHASE_PAIR_REJECTED;
            }
            saved = true;
            if (*targeted) {
                picker_finish(true, true);
                *targeted = false;
            }
            nano_session_saved();
        }
        if (!nano_session_service(&link)) break;
    }
    return CAMERA_PHASE_RECONNECTING;
}

static void worker(void *unused)
{
    (void)unused;
    bool paused = false;
    for (;;) {
        bool discover = nano_take_pair_request();
        if (discover) paused = false;
        else if (paused || management_active() || (!s_saved && picker_used())) {
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }
        uint8_t target[7];
        picker_link_t mode = picker_link_begin(discover, target);
        if (mode == PICK_BLOCKED) {
            if (discover) dji_nano_request_pairing();
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }
        bool targeted = mode == PICK_SELECTED;
        bool remembered = s_saved && !discover;
        nano_session_reset(remembered ? CAMERA_PHASE_RECONNECTING : CAMERA_PHASE_SCANNING, false);
        if (targeted) ble_set_reconnect_target(target, target[6]);
        else if (remembered) ble_set_reconnect_target(s_profile, s_profile[6]);
        camera_phase_t end = CAMERA_PHASE_SCAN_FAILED;
        bool profile_error = false;
        bool linked = connect_logic_ble_connect(remembered || targeted) == 0;
        picker_link_end();
        if (linked) {
            if ((discover || remembered || !picker_used()) &&
                (!remembered || !memcmp(s_profile, s_ble_profile.remote_bda, 6)) &&
                (!targeted || !memcmp(target, s_ble_profile.remote_bda, 6)))
                end = run_session(&profile_error, &targeted);
            ble_set_notify_callback(NULL);
        }
        if (targeted) picker_finish(profile_error, false);
        nano_session_reset(end, profile_error);
        if (s_ble_profile.connection_status.is_connected) connect_logic_ble_disconnect();
        paused = end == CAMERA_PHASE_PAIR_REJECTED || (discover && end == CAMERA_PHASE_SCAN_FAILED);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

esp_err_t dji_nano_init(void)
{
    nano_session_reset(CAMERA_PHASE_INITIALIZING, false);
    ble_select_nano(true);
    if (connect_logic_ble_init() != 0) return ESP_FAIL;
    nvs_handle_t h;
    esp_err_t err = nvs_open(NANO_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    size_t n = sizeof(s_identifier);
    err = nvs_get_blob(h, "id", s_identifier, &n);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        esp_fill_random(s_identifier, sizeof(s_identifier));
        err = nvs_set_blob(h, "id", s_identifier, sizeof(s_identifier));
        if (err == ESP_OK) err = nvs_commit(h);
    } else if (err == ESP_OK && n != sizeof(s_identifier)) err = ESP_ERR_INVALID_STATE;
    if (err == ESP_OK) {
        n = sizeof(s_profile);
        err = nvs_get_blob(h, "target", s_profile, &n);
        s_saved = err == ESP_OK && n == sizeof(s_profile) && s_profile[6] <= BLE_ADDR_TYPE_RANDOM;
        if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
        else if (err == ESP_OK && !s_saved) err = ESP_ERR_INVALID_STATE;
    }
    nvs_close(h);
    return err;
}

void dji_nano_start(void)
{
    if (xTaskCreate(worker, "nano_ble", 6144, NULL, 5, NULL) != pdPASS) {
        picker_unavailable();
        nano_session_reset(CAMERA_PHASE_SCAN_FAILED, false);
    }
}
