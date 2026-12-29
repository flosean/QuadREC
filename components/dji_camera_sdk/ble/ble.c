/* SPDX-License-Identifier: MIT */
/*
 * Copyright (C) 2025 SZ DJI Technology Co., Ltd.
 *
 * All information contained herein is, and remains, the property of DJI.
 * The intellectual and technical concepts contained herein are proprietary
 * to DJI and may be covered by U.S. and foreign patents, patents in process,
 * and protected by trade secret or copyright law.  Dissemination of this
 * information, including but not limited to data and other proprietary
 * material(s) incorporated within the information, in any form, is strictly
 * prohibited without the express written consent of DJI.
 *
 * If you receive this source code without DJI’s authorization, you may not
 * further disseminate the information, and you must immediately remove the
 * source code and notify DJI of its removal. DJI reserves the right to pursue
 * legal actions against you for any loss(es) or damage(s) caused by your
 * failure to do so.
 */

#include <stdatomic.h>
#include <string.h>
#include "ble.h"
#include "ble_link_stats.h"
#include "ble_saved_scan.h"
#include "dji_wake.h"
#include "nano_scan.h"
#include "camera_picker.h"
#include "nvs_flash.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_bt.h"
#include "esp_gap_ble_api.h"
#include "esp_gattc_api.h"
#include "esp_bt_main.h"
#include "esp_gatt_common_api.h"
#ifdef QUADREC_SELECTED_LINK
#include "dji_protocol_data_structures.h"
/* The R SDK parser expects one whole 1D02 frame. Add 18 bytes of
 * framing and the 3 bytes used for a GATT notification. */
#define RSDK_MIN_MTU (sizeof(camera_status_push_command_frame) + 18 + 3)
#endif

#define TAG "BLE"
#define LOCAL_MTU 500
#define NANO_MIN_MTU 80 // Largest identity reply is 77 bytes plus ATT overhead.

static bool s_nano;
static bool s_nano_ambiguous;

// The connection worker issues one setup request at a time. Only the GATT
// callback completes it, after the corresponding ATT write response.
enum { SETUP_IDLE, SUB_FFF4, SUB_FFF5, SUB_ACK, NANO_ENABLE, NANO_READY, SETUP_FAILED };
static atomic_int s_setup;
static uint16_t s_setup_cccd; // Used only on the GATT callback task.

void ble_select_nano(bool enabled) {
    s_nano = enabled;
}

static atomic_bool s_connecting;
#ifdef QUADREC_SELECTED_LINK
static atomic_bool s_abort;
static bool s_rs;
void ble_select_rs(bool enabled) { s_rs = enabled; }
static atomic_uint s_callbacks;
static _Atomic(const ble_delegate_t *) s_delegate;
static atomic_bool s_delegated;
void ble_delegate_init(const ble_delegate_t *handler) { s_delegate = handler; }
void ble_delegate_enable(bool enable) { s_delegated = enable; }
static _Atomic(ble_notify_callback_t) s_notify_cb;
static _Atomic(connect_logic_state_callback_t) s_state_cb;
#define CHECK_LINK true
#define CHECK_OPEN true

bool ble_selected_idle(void) {
    return !s_connecting && !s_ble_profile.connection_status.is_connected && !s_callbacks;
}
void ble_selected_cancel(bool cancel) { s_abort = cancel; }
bool ble_selected_cancelled(void) { return s_abort; }
#else
#define CHECK_LINK s_nano
#define CHECK_OPEN s_pinned_action2
static ble_notify_callback_t s_notify_cb;
static connect_logic_state_callback_t s_state_cb;
#endif

#define MIN_RSSI_THRESHOLD -80
static esp_bd_addr_t best_addr;
static esp_ble_addr_type_t best_addr_type = BLE_ADDR_TYPE_PUBLIC;
static int8_t best_rssi = -128;
static bool s_is_reconnecting;
static atomic_uint s_scans, s_links, s_drops, s_reason, s_lost_ms, s_timeouts;
static atomic_uint s_signal_at;
static atomic_int s_signal = -128;
static _Atomic(const char *) s_step = "idle";
static bool s_target_scan, s_retry_scan;
static bool s_pinned_action2, s_fast_open;
static ble_alternates_t s_alternates;
static ble_saved_match_t s_match;
static bool (*s_switch_allowed)(void);
static atomic_uint s_chosen;

void ble_offer_alternates(const ble_alternates_t *list, bool (*allowed)(void))
{
    s_alternates = *list;
    s_switch_allowed = allowed;
}

unsigned ble_chosen_alternate(void) { return s_chosen; }
static atomic_uint s_misses;
static unsigned link_ms(void) { return (unsigned)(esp_timer_get_time() / 1000); }
static atomic_bool s_services_discovered;
bool ble_services_discovered(void) { return s_services_discovered; }

ble_link_stats_t ble_link_stats(void)
{
    static unsigned queried;
    unsigned now = link_ms();
    bool connected = s_ble_profile.connection_status.is_connected;
    if (connected && (!queried || now - queried >= 2000)) {
        queried = now;
        esp_ble_gap_read_rssi(s_ble_profile.remote_bda);
    }
    return (ble_link_stats_t){.scans=s_scans, .links=s_links, .drops=s_drops,
        .reason=s_reason, .last_loss_ms=s_lost_ms, .gatt_timeouts=s_timeouts,
        .signal_dbm=connected && now - s_signal_at < 5000 ? s_signal : -128, .step=s_step};
}

void ble_target_scan(bool first_link)
{
    s_target_scan = true;
    s_fast_open = first_link;
    s_retry_scan = !first_link && picker_pairing();
}

void ble_discovery_timeout(void)
{
    ++s_timeouts;
    s_step = "discovery_timeout";
}
static ble_diagnostics_t s_diagnostics = {.rssi = -128};
ble_profile_t s_ble_profile = {.gattc_if = ESP_GATT_IF_NONE};

#define REMOTE_TARGET_SERVICE_UUID   0xFFF0
#define REMOTE_LEGACY_CHAR_UUID      0xFFF3
#define REMOTE_NOTIFY_CHAR_UUID      0xFFF4
#define REMOTE_WRITE_CHAR_UUID       0xFFF5

static esp_bt_uuid_t s_notify_descr_uuid = {
    .len = ESP_UUID_LEN_16,
    .uuid.uuid16 = ESP_GATT_UUID_CHAR_CLIENT_CONFIG,
};

#ifndef QUADREC_SELECTED_LINK
static esp_ble_scan_params_t s_ble_scan_params = {
    .scan_type          = BLE_SCAN_TYPE_ACTIVE,
    .own_addr_type      = BLE_ADDR_TYPE_PUBLIC,
    .scan_filter_policy = BLE_SCAN_FILTER_ALLOW_ALL,
    .scan_interval      = 0x50,
    .scan_window        = 0x30,
    .scan_duplicate     = BLE_SCAN_DUPLICATE_DISABLE
};
#endif

/* Callback declarations */
static void gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param);
static void gattc_event_handler(esp_gattc_cb_event_t event,
                                esp_gatt_if_t gattc_if,
                                esp_ble_gattc_cb_param_t *param);

static void route_gap_event(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param)
{
    dji_wake_gap(event, param);
    gap_event_handler(event, param);
}

static TimerHandle_t scan_timer;
static atomic_bool s_scan_finished;
static atomic_bool s_registered;

bool ble_client_registered(void) {
    return s_registered;
}
static atomic_bool s_scan_stop_requested;
static atomic_bool s_target_absent;
static bool s_target_type_conflict;

bool ble_reconnect_target_absent(void) {
    return ble_connect_attempt_finished() && s_target_absent;
}

bool ble_connect_attempt_finished(void) {
    return s_scan_finished && !s_connecting &&
           !s_ble_profile.connection_status.is_connected;
}

static void scan_stop_timer_callback(TimerHandle_t timer) {
    if (s_scan_finished || atomic_exchange(&s_scan_stop_requested, true)) return;
    esp_err_t ret = esp_ble_gap_stop_scanning();
    if (ret != ESP_OK) {
        s_scan_stop_requested = false;
        if (timer) s_scan_finished = true;
        ESP_LOGW(TAG, "Failed to stop scanning: %s", esp_err_to_name(ret));
    }
}

static esp_err_t trigger_scan_task(void) {
    s_scan_finished = false;
    s_target_type_conflict = false;
    s_scan_stop_requested = false;
    uint32_t scan_ms = s_is_reconnecting ? (s_retry_scan ? 2000 : 1000) : 4000;
    ESP_LOGI(TAG, "esp_ble_gap_start_scanning...");
    /* The timer handles early stop. Bound the radio scan even if stop fails. */
    esp_err_t ret = esp_ble_gap_start_scanning(scan_ms / 1000 + 1);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start scanning: %s", esp_err_to_name(ret));
        return ret;
    }

    if (scan_timer == NULL) {
        scan_timer = xTimerCreate("scan_timer", pdMS_TO_TICKS(4000), pdFALSE,
                                  NULL, scan_stop_timer_callback);
    }
    if (scan_timer == NULL || xTimerChangePeriod(scan_timer, pdMS_TO_TICKS(scan_ms), 0) != pdPASS) {
        ESP_LOGE(TAG, "Failed to arm scan stop timer");
        esp_ble_gap_stop_scanning();
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t ble_init(void) {
    s_registered = false;
    esp_err_t ret = nvs_flash_init();
    if (ret != ESP_OK) return ret; // Never erase settings implicitly.

    ESP_ERROR_CHECK(esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT));

    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    const char *step = "initialize controller";
    if ((ret = esp_bt_controller_init(&bt_cfg)) != ESP_OK) goto init_failed;
    step = "enable controller";
    if ((ret = esp_bt_controller_enable(ESP_BT_MODE_BLE)) != ESP_OK) goto init_failed;
    step = "init bluedroid";
    if ((ret = esp_bluedroid_init()) != ESP_OK) goto init_failed;
    step = "enable bluedroid";
    if ((ret = esp_bluedroid_enable()) != ESP_OK) goto init_failed;

    step = "gap";
    if ((ret = esp_ble_gap_register_callback(route_gap_event)) != ESP_OK) goto register_failed;
    step = "gattc";
    if ((ret = esp_ble_gattc_register_callback(gattc_event_handler)) != ESP_OK) goto register_failed;
    step = "gattc app";
    if ((ret = esp_ble_gattc_app_register(0)) != ESP_OK) goto register_failed;

    ret = esp_ble_gatt_set_local_mtu(LOCAL_MTU);
    if (s_nano && ret != ESP_OK) return ret;

    ESP_LOGI(TAG, "ble_init success!");
    return ESP_OK;

init_failed:
    ESP_LOGE(TAG, "%s failed: %s", step, esp_err_to_name(ret));
    return ret;
register_failed:
    ESP_LOGE(TAG, "%s register error, err code = %x", step, ret);
    return ret;
}

static bool valid_address(const esp_bd_addr_t address)
{
    static const esp_bd_addr_t empty = {0};
    return memcmp(address, empty, sizeof(empty)) != 0;
}

static void try_to_connect(esp_bd_addr_t addr);

esp_err_t ble_start_scanning_and_connect(bool reconnect) {
    s_target_absent = false;
#ifndef QUADREC_SELECTED_LINK
    if (s_pinned_action2 && s_connecting) return ESP_ERR_INVALID_STATE;
#endif
    if (reconnect && !valid_address(best_addr)) return ESP_ERR_INVALID_ARG;
#ifdef QUADREC_SELECTED_LINK
    /* The list already performed discovery. Do not start a second scan or
     * select by RSSI. The controller opens exactly the chosen address/type. */
    if (!reconnect || !s_registered || s_abort || !ble_selected_idle()) return ESP_ERR_INVALID_STATE;
    s_scan_finished = true;
    s_diagnostics = (ble_diagnostics_t){.address_type = best_addr_type, .rssi = -128};
    try_to_connect(best_addr);
    return ESP_OK;
#else
    s_is_reconnecting = reconnect;
    s_pinned_action2 = reconnect && s_target_scan;
    s_match = (ble_saved_match_t){0};
    s_chosen = 0;
    if (!s_pinned_action2 || picker_pairing()) s_alternates.count = 0;
    ++s_scans;
    s_step = "scanning";
    s_scan_finished = false;
    s_nano_ambiguous = false;
    best_rssi = -128;
    if (!reconnect) {
        memset(best_addr, 0, sizeof(best_addr));
        best_addr_type = BLE_ADDR_TYPE_PUBLIC;
    }
    /* Only the pinned Action 2 path requests an adaptive scan. */
    static bool first_scan = true;
    if (s_target_scan) {
        s_ble_scan_params.scan_window = ble_target_window(s_misses, picker_pairing(), !s_links,
                                                         esp_timer_get_time());
        s_target_scan = false;
    } else {
        s_retry_scan = false;
        s_ble_scan_params.scan_window = first_scan && reconnect ? s_ble_scan_params.scan_interval : 0x30;
    }
    first_scan = false;
    return esp_ble_gap_set_scan_params(&s_ble_scan_params);
#endif
}

static void try_to_connect(esp_bd_addr_t addr) {
    if (s_connecting || !valid_address(addr)) return;
    s_connecting = true;
    s_step = "opening";
    ESP_LOGD(TAG, "ACTION2_DIAG connect address_type=%u", best_addr_type);
#ifndef QUADREC_SELECTED_LINK
    if (s_pinned_action2) {
        ESP_LOGI(TAG, "Opening Action 2 %s, RSSI=%d", s_chosen ? "alternate" : "primary", best_rssi);
        /* Set the opening preference once. Let the peer negotiate subsequent changes. */
        bool fast = s_fast_open && (s_chosen || picker_pairing());
        esp_err_t pref = esp_ble_gap_set_prefer_conn_params(addr, fast ? 8 : 10,
                                                            fast ? 12 : 20, 0, 600);
        if (pref != ESP_OK) ESP_LOGW(TAG, "Using default BLE parameters: %s", esp_err_to_name(pref));
    }
#endif
    esp_err_t open_result = esp_ble_gattc_open(s_ble_profile.gattc_if, addr, best_addr_type, true);
    if (open_result != ESP_OK) {
        s_step = "open_failed";
        s_connecting = false;
        ESP_LOGW(TAG, "Could not start connection: %s", esp_err_to_name(open_result));
    }
}

void ble_set_reconnect_target(const uint8_t address[ESP_BD_ADDR_LEN], uint8_t address_type) {
    if (s_pinned_action2 && s_connecting) return;
    s_alternates.count = 0;
    s_chosen = 0;
    memcpy(best_addr, address, sizeof(best_addr));
    best_addr_type = (esp_ble_addr_type_t)address_type;
}

esp_err_t ble_cancel_pending_connect(void) {
    if (!s_connecting) return ESP_OK;

    esp_ble_gattc_cancel_open_params_t params = {
        .gattc_if = s_ble_profile.gattc_if,
    };
    memcpy(params.remote_bda, best_addr, sizeof(params.remote_bda));
    esp_err_t ret = esp_ble_gattc_cancel_open(&params);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to cancel pending connection: %s", esp_err_to_name(ret));
        return ret;
    }

    for (int i = 0; i < 250 && s_connecting; ++i) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (s_connecting) {
        ESP_LOGE(TAG, "Timed out cancelling pending connection");
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

esp_err_t ble_disconnect(void) {
    if (!s_ble_profile.connection_status.is_connected) return ESP_OK;
    return esp_ble_gattc_close(s_ble_profile.gattc_if, s_ble_profile.conn_id);
}

esp_err_t ble_read(uint16_t conn_id, uint16_t handle) {
    if (!s_ble_profile.connection_status.is_connected) {
        ESP_LOGW(TAG, "Not connected, skip read");
        return ESP_FAIL;
    }
    esp_err_t ret = esp_ble_gattc_read_char(s_ble_profile.gattc_if, conn_id, handle, ESP_GATT_AUTH_REQ_NONE);
    if (ret) ESP_LOGE(TAG, "read_char failed: %s", esp_err_to_name(ret));
    return ret;
}

static esp_err_t wait_for_setup_write(esp_err_t queued) {
    if (queued != ESP_OK) {
        s_setup = SETUP_FAILED;
        return queued;
    }
    const TickType_t start = xTaskGetTickCount();
    while (s_ble_profile.connection_status.is_connected) {
        int state = s_setup;
        if (state == SUB_ACK || state == NANO_READY) return ESP_OK;
        if (state == SETUP_FAILED) return ESP_FAIL;
        if (xTaskGetTickCount() - start >= pdMS_TO_TICKS(3000)) {
            s_setup = SETUP_FAILED;
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(1);
    }
    return ESP_ERR_INVALID_STATE;
}

static esp_err_t write_char(uint16_t conn_id, uint16_t handle, const uint8_t *data, size_t length, bool response) {
#ifdef QUADREC_SELECTED_LINK
    if (s_abort || conn_id != s_ble_profile.conn_id || !handle ||
        handle != (response && !s_rs ? s_ble_profile.notify_char_handle : s_ble_profile.write_char_handle))
        return ESP_ERR_INVALID_STATE;
#endif
    if (!s_ble_profile.connection_status.is_connected) {
        ESP_LOGW(TAG, "Not connected, skip write_%s_response", response ? "with" : "without");
        return ESP_FAIL;
    }
    if (s_nano) {
        uint16_t expected = response ? s_ble_profile.notify_char_handle : s_ble_profile.write_char_handle;
        if (conn_id != s_ble_profile.conn_id || !handle || handle != expected) return ESP_ERR_INVALID_ARG;
        if (!response && (s_diagnostics.mtu < NANO_MIN_MTU || length > (size_t)s_diagnostics.mtu - 3))
            return ESP_ERR_INVALID_ARG;
        if (s_setup != (response ? SUB_ACK : NANO_READY)) return ESP_ERR_INVALID_STATE;
        if (response) s_setup = NANO_ENABLE;
    }
    esp_err_t ret = esp_ble_gattc_write_char(s_ble_profile.gattc_if, conn_id, handle, length, (uint8_t *)data,
        response ? ESP_GATT_WRITE_TYPE_RSP : ESP_GATT_WRITE_TYPE_NO_RSP, ESP_GATT_AUTH_REQ_NONE);
    if (ret) ESP_LOGE(TAG, "write_char %s failed: %s", response ? "RSP" : "NO_RSP", esp_err_to_name(ret));
    return response && s_nano ? wait_for_setup_write(ret) : ret;
}

esp_err_t ble_write_without_response(uint16_t conn_id, uint16_t handle, const uint8_t *data, size_t length) {
    return write_char(conn_id, handle, data, length, false);
}

esp_err_t ble_write_with_response(uint16_t conn_id, uint16_t handle, const uint8_t *data, size_t length) {
    return write_char(conn_id, handle, data, length, true);
}

esp_err_t ble_register_notify(uint16_t conn_id, uint16_t char_handle) {
    if (!s_ble_profile.connection_status.is_connected) {
        ESP_LOGW(TAG, "Not connected, skip register_notify");
        return ESP_FAIL;
    }
    if (conn_id != s_ble_profile.conn_id || !char_handle) return ESP_ERR_INVALID_STATE;
    if (!s_nano && char_handle != s_ble_profile.notify_char_handle) {
        /* Action 2 also requests optional diagnostics after primary setup. */
        return esp_ble_gattc_register_for_notify(s_ble_profile.gattc_if,
                                                  s_ble_profile.remote_bda, char_handle);
    }
    if (char_handle != s_ble_profile.notify_char_handle || !s_ble_profile.write_char_handle)
        return ESP_ERR_INVALID_STATE;
    /* A successful registration request does not yet enable notifications.
     * Wait for FFF4 before the first handshake, including on reconnect. */
    s_setup = SUB_FFF4;
    esp_err_t ret = wait_for_setup_write(esp_ble_gattc_register_for_notify(
        s_ble_profile.gattc_if, s_ble_profile.remote_bda, char_handle));
    if (ret != ESP_OK || !s_nano) return ret;
    s_setup = SUB_FFF5;
    return wait_for_setup_write(esp_ble_gattc_register_for_notify(
        s_ble_profile.gattc_if, s_ble_profile.remote_bda, s_ble_profile.write_char_handle));
}

void ble_set_notify_callback(ble_notify_callback_t cb) {
    s_notify_cb = cb;
}

void ble_set_state_callback(connect_logic_state_callback_t cb) {
    s_state_cb = cb;
}

void ble_get_diagnostics(ble_diagnostics_t *diagnostics) {
    if (diagnostics != NULL) {
        *diagnostics = s_diagnostics;
    }
}

static bool bsp_link_is_dji_camera_adv(esp_ble_gap_cb_param_t *scan_result) {
    const uint8_t *ble_adv = scan_result->scan_rst.ble_adv;
    size_t adv = scan_result->scan_rst.adv_data_len;
    size_t rsp = scan_result->scan_rst.scan_rsp_len;
    if (adv + rsp > sizeof(scan_result->scan_rst.ble_adv)) return false;
    if (s_nano) return nano_scan_matches(ble_adv, adv) || nano_scan_matches(ble_adv + adv, rsp);
    const int adv_len = (int)(adv + rsp);

    for (int i = 0; i < adv_len; ) {
        const uint8_t len = ble_adv[i];

        if (len == 0 || (i + len + 1) > adv_len) break;

        const uint8_t type = ble_adv[i+1];
        const uint8_t *data = &ble_adv[i+2];
        const uint8_t data_len = len - 1;

        if (type == ESP_BLE_AD_MANUFACTURER_SPECIFIC_TYPE && data_len >= 5 &&
            data[0] == 0xAA && data[1] == 0x08 && data[4] == 0xFA) return true;
        i += (len + 1);
    }
    return 0;
}

static void gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param) {
    if (event == ESP_GAP_BLE_READ_RSSI_COMPLETE_EVT && s_ble_profile.connection_status.is_connected &&
        param->read_rssi_cmpl.status == ESP_BT_STATUS_SUCCESS &&
        !memcmp(param->read_rssi_cmpl.remote_addr, s_ble_profile.remote_bda, ESP_BD_ADDR_LEN) &&
        param->read_rssi_cmpl.rssi >= -127 && param->read_rssi_cmpl.rssi <= 20) {
        s_signal = param->read_rssi_cmpl.rssi;
        s_signal_at = link_ms();
    }
    bool result = event == ESP_GAP_BLE_SCAN_RESULT_EVT &&
        param->scan_rst.search_evt == ESP_GAP_SEARCH_INQ_RES_EVT &&
        param->scan_rst.adv_data_len + param->scan_rst.scan_rsp_len <= sizeof(param->scan_rst.ble_adv);
    uint8_t candidate = result && bsp_link_is_dji_camera_adv(param) ? PICK_DJI : 0;
#ifdef QUADREC_SELECTED_LINK
    const ble_delegate_t *handler = s_delegate;
    if (result && (nano_scan_matches(param->scan_rst.ble_adv, param->scan_rst.adv_data_len) ||
                   nano_scan_matches(param->scan_rst.ble_adv + param->scan_rst.adv_data_len,
                                     param->scan_rst.scan_rsp_len))) candidate = PICK_NANO;
    if (handler && result && !candidate &&
        handler->candidate(param->scan_rst.ble_adv, param->scan_rst.adv_data_len)) candidate = PICK_GOPRO;
#endif
    if (picker_gap(event, param, candidate)) return;
#ifdef QUADREC_SELECTED_LINK
    ++s_callbacks;
    if (handler && s_delegated) handler->gap(event, param);
    --s_callbacks;
    /* No fallback scanner owns the radio. A late scan callback must never
     * open a connection or choose an arbitrary peer. */
    return;
#endif
    switch (event) {
    case ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT:
        ESP_LOGI(TAG, "ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT");
        if (param->scan_param_cmpl.status != ESP_BT_STATUS_SUCCESS) {
            s_scan_finished = true;
            break;
        }
        if (trigger_scan_task() != ESP_OK) s_scan_finished = true;
        break;

    case ESP_GAP_BLE_SCAN_START_COMPLETE_EVT:
        if (param->scan_start_cmpl.status != ESP_BT_STATUS_SUCCESS) {
            if (scan_timer) xTimerStop(scan_timer, 0);
            s_scan_finished = true;
        }
        break;

    case ESP_GAP_BLE_SCAN_STOP_COMPLETE_EVT:
        if (scan_timer) xTimerStop(scan_timer, 0);
        if (s_scan_finished || param->scan_stop_cmpl.status != ESP_BT_STATUS_SUCCESS) {
            s_scan_finished = true;
            break;
        }
        if (s_pinned_action2 && best_rssi == -128 && !s_target_type_conflict &&
            s_match.slot && s_match.slot <= s_alternates.count && s_switch_allowed && s_switch_allowed()) {
            const uint8_t *key = s_alternates.peers[s_match.slot - 1];
            memcpy(best_addr, key, 6);
            best_addr_type = (esp_ble_addr_type_t)key[6];
            best_rssi = s_match.rssi;
            s_diagnostics.rssi = best_rssi;
            s_diagnostics.address_type = best_addr_type;
            s_chosen = s_match.slot;
            ESP_LOGI(TAG, "Saved alternate seen in primary scan, rank=%u", s_match.slot);
        }
        if (s_nano && !s_is_reconnecting && s_nano_ambiguous) {
            ESP_LOGW(TAG, "Multiple awake Nano cameras nearby; refusing to pair by signal strength");
        } else if (best_rssi > -128) {
            s_misses = 0;
            try_to_connect(best_addr);
        } else {
            /* Only an empty, successfully completed reconnect scan can lead
             * to wake. The wake packet cannot distinguish address types. */
            s_target_absent = s_is_reconnecting && !s_target_type_conflict;
            if (s_misses < 15) ++s_misses;
            s_step = "not_seen";
            ESP_LOGW(TAG, "No suitable device found with sufficient signal strength");
        }
        s_is_reconnecting = false;
        s_scan_finished = true;
        break;

    case ESP_GAP_BLE_SCAN_RESULT_EVT: {
        esp_ble_gap_cb_param_t *r = param;
        if (!s_scan_finished && r->scan_rst.search_evt == ESP_GAP_SEARCH_INQ_RES_EVT) {
            if (s_is_reconnecting && best_addr_type != r->scan_rst.ble_addr_type &&
                !memcmp(best_addr, r->scan_rst.bda, sizeof(best_addr)))
                s_target_type_conflict = true;
            if (!candidate || !picker_matches(r->scan_rst.bda, r->scan_rst.ble_addr_type)) {
                break;
            }
            if (s_nano && !nano_same_peer(best_addr, best_addr_type, r->scan_rst.bda,
                                          r->scan_rst.ble_addr_type)) {
                if (s_is_reconnecting) break;
                if (best_rssi > -128 && r->scan_rst.rssi >= MIN_RSSI_THRESHOLD) {
                    s_nano_ambiguous = true;
                    break;
                }
            }
            if (s_is_reconnecting) {
                if (best_addr_type != r->scan_rst.ble_addr_type ||
                    memcmp(best_addr, r->scan_rst.bda, sizeof(best_addr)) != 0) {
                    if (s_pinned_action2 && s_alternates.count) {
                        uint8_t previous = s_match.slot;
                        ble_saved_observe(&s_alternates, &s_match, r->scan_rst.bda,
                                          r->scan_rst.ble_addr_type, r->scan_rst.rssi);
                        if (previous != s_match.slot) ESP_LOGI(TAG, "Saved advertisement rank=%u", s_match.slot);
                    }
                    break;
                }
            } else if (r->scan_rst.rssi <= best_rssi || r->scan_rst.rssi < MIN_RSSI_THRESHOLD) {
                break;
            }
            memcpy(best_addr, r->scan_rst.bda, sizeof(best_addr));
            best_rssi = r->scan_rst.rssi;
            best_addr_type = r->scan_rst.ble_addr_type;
            s_diagnostics.rssi = best_rssi;
            s_diagnostics.address_type = best_addr_type;
            if (s_is_reconnecting) scan_stop_timer_callback(NULL);
        }
        break;
    }

    default:
        break;
    }
}

static uint16_t find_characteristic(esp_gatt_if_t gattc_if, uint16_t id, uint8_t required) {
    esp_bt_uuid_t uuid = {.len = ESP_UUID_LEN_16, .uuid.uuid16 = id};
    uint16_t count = 1;
    esp_gattc_char_elem_t item = {0};
    esp_gatt_status_t status = esp_ble_gattc_get_char_by_uuid(
        gattc_if, s_ble_profile.conn_id, s_ble_profile.service_start_handle,
        s_ble_profile.service_end_handle, uuid, &item, &count);
    if (status != ESP_GATT_OK || !count || (item.properties & required) != required) return 0;
    return item.char_handle;
}

static bool current_connection(uint16_t id) {
    return s_ble_profile.connection_status.is_connected && id == s_ble_profile.conn_id;
}

static void gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if, esp_ble_gattc_cb_param_t *param) {
#ifdef QUADREC_SELECTED_LINK
    ++s_callbacks;
    const ble_delegate_t *handler = s_delegated ? s_delegate : NULL;
    if (handler && event != ESP_GATTC_REG_EVT && event != ESP_GATTC_CONNECT_EVT &&
        event != ESP_GATTC_OPEN_EVT && event != ESP_GATTC_DISCONNECT_EVT &&
        event != ESP_GATTC_CANCEL_OPEN_EVT) {
        handler->gatt(event, param);
        --s_callbacks;
        return;
    }
#endif
    switch (event) {
    case ESP_GATTC_REG_EVT: {
        if (param->reg.status == ESP_GATT_OK) {
            s_ble_profile.gattc_if = gattc_if;
            s_registered = true;
            ESP_LOGI(TAG, "GATTC register OK, app_id=%d, gattc_if=%d",
                     param->reg.app_id, gattc_if);
        } else {
            ESP_LOGE(TAG, "GATTC register failed, status=%d", param->reg.status);
        }
        break;
    }
    case ESP_GATTC_CONNECT_EVT: {
#ifdef QUADREC_SELECTED_LINK
        if (!s_connecting || s_ble_profile.connection_status.is_connected) {
            esp_ble_gattc_close(gattc_if, param->connect.conn_id);
            break;
        }
#endif
        if (!picker_matches(param->connect.remote_bda, param->connect.ble_addr_type) ||
            ((CHECK_LINK || s_pinned_action2) && !nano_same_peer(best_addr, best_addr_type, param->connect.remote_bda,
                                     param->connect.ble_addr_type))) {
            esp_ble_gattc_close(gattc_if, param->connect.conn_id);
            break;
        }
        s_ble_profile.conn_id = param->connect.conn_id;
        memcpy(s_ble_profile.remote_bda, param->connect.remote_bda, sizeof(esp_bd_addr_t));
        ++s_links;
        s_signal = -128;
        s_step = "discovery";
        s_services_discovered = false;
        s_ble_profile.connection_status.is_connected = true;
        ESP_LOGI(TAG, "Connected, conn_id=%d", s_ble_profile.conn_id);
        ESP_LOGI(TAG, "BLE interval=%u latency=%u timeout=%u", param->connect.conn_params.interval,
                 param->connect.conn_params.latency, param->connect.conn_params.timeout);
        s_diagnostics.mtu = 0;
        s_diagnostics.target_service_found = false;

        const uint8_t *mac = param->connect.remote_bda;
        ESP_LOGI(TAG, "Connect to camera MAC: %02X:%02X:%02X:%02X:%02X:%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

#ifdef QUADREC_SELECTED_LINK
        if (handler) break;
#endif
        if (esp_ble_gattc_send_mtu_req(gattc_if, param->connect.conn_id) != ESP_OK &&
            (CHECK_LINK || s_pinned_action2)) {
            ble_disconnect();
        }
        break;
    }
    case ESP_GATTC_OPEN_EVT: {
        if (CHECK_OPEN && memcmp(best_addr, param->open.remote_bda, ESP_BD_ADDR_LEN)) break;
        s_connecting = false;
#ifdef QUADREC_SELECTED_LINK
        if (handler) handler->gatt(event, param);
#endif
        if (param->open.status != ESP_GATT_OK) {
            s_step = "open_failed";
            ESP_LOGE(TAG, "Open failed, status=%d", param->open.status);
            break;
        }
        ESP_LOGI(TAG, "Open success, MTU=%u", param->open.mtu);
        break;
    }
    case ESP_GATTC_DIS_SRVC_CMPL_EVT:
        if (!s_pinned_action2 || !current_connection(param->dis_srvc_cmpl.conn_id)) break;
        if (param->dis_srvc_cmpl.status != ESP_GATT_OK) {
            ble_disconnect();
            break;
        }
        s_services_discovered = true;
        break;
    case ESP_GATTC_CFG_MTU_EVT: {
        if ((CHECK_LINK || s_pinned_action2) && !current_connection(param->cfg_mtu.conn_id)) break;
        if (param->cfg_mtu.status != ESP_GATT_OK) {
            ESP_LOGE(TAG, "Config MTU Error, status=%d", param->cfg_mtu.status);
        }
        ESP_LOGI(TAG, "MTU=%d", param->cfg_mtu.mtu);
        s_diagnostics.mtu = param->cfg_mtu.mtu;
#ifdef QUADREC_SELECTED_LINK
        if (s_rs && (param->cfg_mtu.status != ESP_GATT_OK ||
                     s_diagnostics.mtu < RSDK_MIN_MTU || s_diagnostics.mtu > LOCAL_MTU)) {
            ESP_LOGW(TAG, "R SDK requires a complete status notification");
            ble_disconnect();
            break;
        }
#endif
        if (s_nano && (param->cfg_mtu.status != ESP_GATT_OK ||
                       s_diagnostics.mtu < NANO_MIN_MTU || s_diagnostics.mtu > LOCAL_MTU)) {
            ESP_LOGW(TAG, "Nano MTU negotiation failed");
            ble_disconnect();
            break;
        }

        // Bluedroid queues MTU behind discovery. Search the local service list.
        if (s_pinned_action2 && param->cfg_mtu.status == ESP_GATT_OK) s_services_discovered = true;
        if (esp_ble_gattc_search_service(gattc_if, param->cfg_mtu.conn_id, NULL) != ESP_OK &&
            (CHECK_LINK || s_pinned_action2)) {
            ble_disconnect();
        }
        break;
    }
    case ESP_GATTC_SEARCH_RES_EVT: {
        if ((CHECK_LINK || s_pinned_action2) && !current_connection(param->search_res.conn_id)) break;
        if (param->search_res.srvc_id.uuid.len == ESP_UUID_LEN_16) {
            ESP_LOGD(TAG, "ACTION2_DIAG service uuid=0x%04x range=0x%04x-0x%04x",
                     param->search_res.srvc_id.uuid.uuid.uuid16,
                     param->search_res.start_handle, param->search_res.end_handle);
        } else {
            ESP_LOGD(TAG, "ACTION2_DIAG service uuid128 range=0x%04x-0x%04x",
                     param->search_res.start_handle, param->search_res.end_handle);
            ESP_LOG_BUFFER_HEX_LEVEL(TAG, param->search_res.srvc_id.uuid.uuid.uuid128,
                                     ESP_UUID_LEN_128, ESP_LOG_DEBUG);
        }
        if ((param->search_res.srvc_id.uuid.len == ESP_UUID_LEN_16) &&
            (param->search_res.srvc_id.uuid.uuid.uuid16 == REMOTE_TARGET_SERVICE_UUID)) {
            s_diagnostics.target_service_found = true;
            s_ble_profile.service_start_handle = param->search_res.start_handle;
            s_ble_profile.service_end_handle   = param->search_res.end_handle;
            ESP_LOGI(TAG, "Service found: start=%d, end=%d",
                     s_ble_profile.service_start_handle,
                     s_ble_profile.service_end_handle);
        }
        break;
    }
    case ESP_GATTC_SEARCH_CMPL_EVT: {
        if ((CHECK_LINK || s_pinned_action2) && !current_connection(param->search_cmpl.conn_id)) break;
        if (param->search_cmpl.status != ESP_GATT_OK ||
            ((CHECK_LINK || s_pinned_action2) && !s_diagnostics.target_service_found)) {
            ESP_LOGE(TAG, "Service search failed, status=%d", param->search_cmpl.status);
            if (CHECK_LINK || s_pinned_action2) ble_disconnect();
            break;
        }
        ESP_LOGI(TAG, "Service search complete, next get char by UUID");

        uint8_t notify = s_nano ? ESP_GATT_CHAR_PROP_BIT_NOTIFY | ESP_GATT_CHAR_PROP_BIT_WRITE : 0;
        uint8_t write = s_nano ? ESP_GATT_CHAR_PROP_BIT_NOTIFY | ESP_GATT_CHAR_PROP_BIT_WRITE_NR : 0;
#ifdef QUADREC_SELECTED_LINK
        if (s_rs) {
            notify = ESP_GATT_CHAR_PROP_BIT_NOTIFY;
            write = ESP_GATT_CHAR_PROP_BIT_WRITE | ESP_GATT_CHAR_PROP_BIT_WRITE_NR;
        }
#endif
        s_ble_profile.notify_char_handle = find_characteristic(gattc_if, REMOTE_NOTIFY_CHAR_UUID, notify);
        s_ble_profile.read_char_handle = s_nano ? 0 : find_characteristic(gattc_if, REMOTE_LEGACY_CHAR_UUID, 0);
        s_ble_profile.write_char_handle = find_characteristic(gattc_if, REMOTE_WRITE_CHAR_UUID, write);
        if ((CHECK_LINK || s_pinned_action2) &&
            (!s_ble_profile.notify_char_handle || !s_ble_profile.write_char_handle)) {
            ESP_LOGW(TAG, "Missing DJI FFF4/FFF5 characteristics or properties");
            ble_disconnect();
            break;
        }
        s_ble_profile.handle_discovery.notify_char_handle_found = s_ble_profile.notify_char_handle != 0;
        s_ble_profile.handle_discovery.write_char_handle_found = s_ble_profile.write_char_handle != 0;
        s_step = s_ble_profile.notify_char_handle && s_ble_profile.write_char_handle ? "services" : "unsupported";

        break;
    }
    case ESP_GATTC_REG_FOR_NOTIFY_EVT: {
#ifdef QUADREC_SELECTED_LINK
        if (!s_ble_profile.connection_status.is_connected || !param->reg_for_notify.handle ||
            (param->reg_for_notify.handle != s_ble_profile.notify_char_handle &&
             param->reg_for_notify.handle != s_ble_profile.write_char_handle &&
             param->reg_for_notify.handle != s_ble_profile.read_char_handle)) break;
#endif
        bool required = s_nano || param->reg_for_notify.handle == s_ble_profile.notify_char_handle;
        if (required) {
            int state = s_setup;
            uint16_t expected = state == SUB_FFF4 ? s_ble_profile.notify_char_handle :
                                state == SUB_FFF5 ? s_ble_profile.write_char_handle : 0;
            if (!s_ble_profile.connection_status.is_connected || !expected ||
                expected != param->reg_for_notify.handle || s_setup_cccd) break;
        }
        if (param->reg_for_notify.status != ESP_GATT_OK) {
            ESP_LOGE(TAG, "Notify register failed, status=%d", param->reg_for_notify.status);
            if (required) s_setup = SETUP_FAILED;
            break;
        }
        ESP_LOGI(TAG, "Notify register success, handle=0x%x", param->reg_for_notify.handle);

        uint16_t count = 1;
        esp_gattc_descr_elem_t descr_elem = {0};
        esp_gatt_status_t status = esp_ble_gattc_get_descr_by_char_handle(
            gattc_if, s_ble_profile.conn_id, param->reg_for_notify.handle,
            s_notify_descr_uuid, &descr_elem, &count);
        if (status != ESP_GATT_OK || !count || !descr_elem.handle) {
            if (required) s_setup = SETUP_FAILED;
            break;
        }
        if (required) s_setup_cccd = descr_elem.handle;
        uint8_t notify_en[] = {1, 0};
        esp_err_t result = esp_ble_gattc_write_char_descr(
            gattc_if, s_ble_profile.conn_id, descr_elem.handle, sizeof(notify_en),
            notify_en, ESP_GATT_WRITE_TYPE_RSP, ESP_GATT_AUTH_REQ_NONE);
        if (required && result != ESP_OK) {
            s_setup_cccd = 0;
            s_setup = SETUP_FAILED;
        }
        break;
    }
    case ESP_GATTC_NOTIFY_EVT: {
#ifdef QUADREC_SELECTED_LINK
        if (!current_connection(param->notify.conn_id) ||
            memcmp(param->notify.remote_bda, s_ble_profile.remote_bda, ESP_BD_ADDR_LEN) ||
            !param->notify.handle || (s_rs && param->notify.handle != s_ble_profile.notify_char_handle) ||
            (param->notify.handle != s_ble_profile.notify_char_handle &&
             param->notify.handle != s_ble_profile.write_char_handle &&
             param->notify.handle != s_ble_profile.read_char_handle)) break;
#endif
        // connect_logic installs the R SDK parser before discovery. Only pass
        // Nano traffic once its own handler has started the FFF4 value write.
        if (s_nano && s_setup != NANO_ENABLE && s_setup != NANO_READY) break;
        if (s_nano && (!current_connection(param->notify.conn_id) ||
                       memcmp(param->notify.remote_bda, s_ble_profile.remote_bda, ESP_BD_ADDR_LEN) ||
                       /* Subscribe both, but only FFF4 carries the incoming DUML stream. */
                       param->notify.handle != s_ble_profile.notify_char_handle)) break;
        ESP_LOGD(TAG, "ACTION2_DIAG RX notify handle=0x%04x len=%u indication=%u",
                 param->notify.handle, param->notify.value_len, param->notify.is_notify ? 0 : 1);
        ESP_LOG_BUFFER_HEX_LEVEL(TAG, param->notify.value, param->notify.value_len, ESP_LOG_DEBUG);
        ble_notify_callback_t notify = s_notify_cb;
        if (notify) notify(param->notify.value, param->notify.value_len);

        break;
    }
    case ESP_GATTC_CANCEL_OPEN_EVT:
        if (CHECK_OPEN && (memcmp(best_addr, param->cancel_open.remote_bda, ESP_BD_ADDR_LEN) ||
            param->cancel_open.status != ESP_GATT_OK)) break;
        s_connecting = false;
        ESP_LOGI(TAG, "Pending connection cancelled, status=%d", param->cancel_open.status);
        break;
    case ESP_GATTC_WRITE_CHAR_EVT:
        if (s_nano && current_connection(param->write.conn_id) &&
            param->write.handle == s_ble_profile.notify_char_handle) {
            int expected = NANO_ENABLE;
            atomic_compare_exchange_strong(&s_setup, &expected,
                param->write.status == ESP_GATT_OK ? NANO_READY : SETUP_FAILED);
        }
        ESP_LOGD(TAG, "ACTION2_DIAG write char handle=0x%04x status=%d offset=%u",
                 param->write.handle, param->write.status, param->write.offset);
        break;
    case ESP_GATTC_WRITE_DESCR_EVT:
        if (current_connection(param->write.conn_id) && s_setup_cccd &&
            param->write.handle == s_setup_cccd) {
            s_setup_cccd = 0;
            /* A late callback cannot revive a timed-out subscription. */
            int expected = s_setup;
            if (expected == SUB_FFF4 || expected == SUB_FFF5)
                atomic_compare_exchange_strong(&s_setup, &expected,
                    param->write.status == ESP_GATT_OK ? SUB_ACK : SETUP_FAILED);
        }
        ESP_LOGD(TAG, "ACTION2_DIAG write descriptor handle=0x%04x status=%d offset=%u",
                 param->write.handle, param->write.status, param->write.offset);
        break;
    case ESP_GATTC_READ_CHAR_EVT:
        ESP_LOGD(TAG, "ACTION2_DIAG read char handle=0x%04x status=%d len=%u",
                 param->read.handle, param->read.status, param->read.value_len);
        if (param->read.status == ESP_GATT_OK && param->read.value_len > 0) {
            ESP_LOG_BUFFER_HEX_LEVEL(TAG, param->read.value, param->read.value_len, ESP_LOG_DEBUG);
        }
        break;
    case ESP_GATTC_DISCONNECT_EVT: {
        if (s_pinned_action2 && memcmp(best_addr, param->disconnect.remote_bda, ESP_BD_ADDR_LEN)) break;
        if (CHECK_LINK && (!current_connection(param->disconnect.conn_id) ||
                       memcmp(param->disconnect.remote_bda, s_ble_profile.remote_bda, ESP_BD_ADDR_LEN))) break;
        if (s_ble_profile.connection_status.is_connected) {
            ++s_drops;
            s_reason = param->disconnect.reason;
            s_lost_ms = link_ms();
            s_signal = -128;
        }
        s_ble_profile.connection_status.is_connected = false;
#ifdef QUADREC_SELECTED_LINK
        if (handler) handler->gatt(event, param);
#endif
        s_setup = SETUP_FAILED;
        s_setup_cccd = 0;
        if (CHECK_LINK) {
            if (s_ble_profile.read_char_handle) {
                esp_ble_gattc_unregister_for_notify(gattc_if, s_ble_profile.remote_bda,
                                                   s_ble_profile.read_char_handle);
                s_ble_profile.read_char_handle = 0;
            }
            if (s_ble_profile.notify_char_handle) {
                esp_ble_gattc_unregister_for_notify(gattc_if, s_ble_profile.remote_bda,
                                                   s_ble_profile.notify_char_handle);
            }
            if (s_ble_profile.write_char_handle) {
                esp_ble_gattc_unregister_for_notify(gattc_if, s_ble_profile.remote_bda,
                                                   s_ble_profile.write_char_handle);
            }
            s_ble_profile.notify_char_handle = 0;
            s_ble_profile.write_char_handle = 0;
            s_ble_profile.service_start_handle = 0;
            s_ble_profile.service_end_handle = 0;
        }
        s_ble_profile.handle_discovery.write_char_handle_found = false;
        s_ble_profile.handle_discovery.notify_char_handle_found = false;
        s_connecting = false;
        ESP_LOGI(TAG, "Disconnected, reason=0x%x", param->disconnect.reason);

        connect_logic_state_callback_t disconnected = s_state_cb;
        if (disconnected) disconnected();
        break;
    }
    default:
        break;
    }
#ifdef QUADREC_SELECTED_LINK
    --s_callbacks;
#endif
}
