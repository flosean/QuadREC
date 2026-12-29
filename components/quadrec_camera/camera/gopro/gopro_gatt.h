#pragma once
#include "camera_types.h"
#include "esp_gattc_api.h"
#include "esp_gap_ble_api.h"

typedef struct {
    uint16_t start[2], end[2];
    /* Command, settings, query, network management. */
    uint16_t write[4], notify[4];
} gopro_handles_t;

esp_err_t gopro_security(void);
int gopro_service_index(const esp_bt_uuid_t *uuid);
camera_phase_t gopro_subscribe(esp_gatt_if_t client, uint16_t conn, esp_bd_addr_t address,
                               gopro_handles_t *h, bool (*wait)(bool descriptor, uint16_t handle));
