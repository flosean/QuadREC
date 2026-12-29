#include "gopro_gatt.h"
#include <string.h>

esp_err_t gopro_security(void)
{
    esp_err_t result;
    uint8_t auth = ESP_LE_AUTH_BOND, io = ESP_IO_CAP_NONE, key_size = 16;
    uint8_t keys = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;
    if ((result = esp_ble_gap_set_security_param(ESP_BLE_SM_AUTHEN_REQ_MODE, &auth, 1)) != ESP_OK ||
        (result = esp_ble_gap_set_security_param(ESP_BLE_SM_IOCAP_MODE, &io, 1)) != ESP_OK ||
        (result = esp_ble_gap_set_security_param(ESP_BLE_SM_MAX_KEY_SIZE, &key_size, 1)) != ESP_OK ||
        (result = esp_ble_gap_set_security_param(ESP_BLE_SM_SET_INIT_KEY, &keys, 1)) != ESP_OK ||
        (result = esp_ble_gap_set_security_param(ESP_BLE_SM_SET_RSP_KEY, &keys, 1)) != ESP_OK) return result;
    return ESP_OK;
}

static esp_bt_uuid_t gp_uuid(uint16_t id)
{
    esp_bt_uuid_t uuid = {.len = ESP_UUID_LEN_128, .uuid.uuid128 = {
        0x1b, 0xc5, 0xd5, 0xa5, 0x02, 0x00, 0x46, 0x90,
        0xe3, 0x11, 0x8d, 0xaa, 0, 0, 0xf9, 0xb5,
    }};
    uuid.uuid.uuid128[12] = id & 0xff;
    uuid.uuid.uuid128[13] = id >> 8;
    return uuid;
}

int gopro_service_index(const esp_bt_uuid_t *uuid)
{
    esp_bt_uuid_t management = gp_uuid(0x0090);
    if (uuid->len == ESP_UUID_LEN_16 && uuid->uuid.uuid16 == 0xfea6) return 0;
    if (uuid->len == ESP_UUID_LEN_128 && !memcmp(uuid->uuid.uuid128, management.uuid.uuid128, 16)) return 1;
    return -1;
}

camera_phase_t gopro_subscribe(esp_gatt_if_t client, uint16_t conn, esp_bd_addr_t address,
                               gopro_handles_t *h, bool (*wait)(bool descriptor, uint16_t handle))
{
    if (!h->start[0] || !h->start[1]) return CAMERA_PHASE_GATT_MISMATCH;
    const uint16_t ids[] = {0x72, 0x74, 0x76, 0x91};
    for (unsigned i = 0; i < 4; ++i) {
        unsigned service = i == 3 ? 1 : 0;
        for (unsigned response = 0; response < 2; ++response) {
            esp_gattc_char_elem_t characteristic;
            uint16_t count = 1;
            esp_bt_uuid_t uuid = gp_uuid(ids[i] + response);
            if (esp_ble_gattc_get_char_by_uuid(client, conn, h->start[service],
                    h->end[service], uuid, &characteristic, &count) != ESP_GATT_OK ||
                count != 1 || !(characteristic.properties &
                    (response ? ESP_GATT_CHAR_PROP_BIT_NOTIFY : ESP_GATT_CHAR_PROP_BIT_WRITE))) {
                return CAMERA_PHASE_GATT_MISMATCH;
            }
            if (response) h->notify[i] = characteristic.char_handle;
            else h->write[i] = characteristic.char_handle;
        }
        if (esp_ble_gattc_register_for_notify(client, address, h->notify[i]) != ESP_OK ||
            !wait(false, h->notify[i])) return CAMERA_PHASE_SUBSCRIBE_FAILED;
        esp_gattc_descr_elem_t descriptor;
        uint16_t count = 1;
        esp_bt_uuid_t cccd = {.len = ESP_UUID_LEN_16, .uuid.uuid16 = ESP_GATT_UUID_CHAR_CLIENT_CONFIG};
        uint8_t enable[] = {1, 0};
        if (esp_ble_gattc_get_descr_by_char_handle(client, conn, h->notify[i], cccd,
                &descriptor, &count) != ESP_GATT_OK || count != 1 ||
            esp_ble_gattc_write_char_descr(client, conn, descriptor.handle, sizeof(enable),
                enable, ESP_GATT_WRITE_TYPE_RSP, ESP_GATT_AUTH_REQ_NONE) != ESP_OK ||
            !wait(true, descriptor.handle)) {
            return CAMERA_PHASE_SUBSCRIBE_FAILED;
        }
    }
    return CAMERA_PHASE_READY;
}
