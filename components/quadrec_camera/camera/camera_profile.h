#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#ifndef RR_ACTION2_HOST_TEST
#include "nvs.h"
#endif

/* GoPro and Action 2 store six address bytes and the BLE address type
 * together. Older devices used two keys and must still reconnect. */
static inline bool camera_profile_load(const char *ns, const char *key, const char *mac_key,
                                       const char *type_key, uint8_t mac[6], uint8_t *type)
{
    nvs_handle_t h;
    if (nvs_open(ns, NVS_READONLY, &h) != ESP_OK) return false;
    uint8_t target[7];
    size_t size = sizeof(target);
    bool found = nvs_get_blob(h, key, target, &size) == ESP_OK && size == sizeof(target) && target[6] <= 1;
    if (found) {
        memcpy(mac, target, 6);
        *type = target[6];
    } else {
        size = 6;
        found = nvs_get_blob(h, mac_key, mac, &size) == ESP_OK && size == 6 &&
                nvs_get_u8(h, type_key, type) == ESP_OK;
    }
    nvs_close(h);
    return found;
}

static inline esp_err_t camera_profile_save_and_close(nvs_handle_t h, const char *key, const uint8_t mac[6], uint8_t type)
{
    uint8_t target[7];
    memcpy(target, mac, 6);
    target[6] = type;
    esp_err_t result = nvs_set_blob(h, key, target, sizeof(target));
    if (result == ESP_OK) result = nvs_commit(h);
    nvs_close(h);
    return result;
}
