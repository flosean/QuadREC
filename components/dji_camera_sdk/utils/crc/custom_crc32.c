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

#include "custom_crc32.h"
#ifdef ESP_PLATFORM
#include "esp_rom_crc.h"
#endif

crc32_t crc32_update(crc32_t crc, const void *data, size_t data_len)
{
#ifdef ESP_PLATFORM
    /* The ROM implementation complements both ends; the R SDK does not. */
    return ~esp_rom_crc32_le(~crc, data, data_len);
#else
    /* Reflected polynomial 0xedb88320, four bits per lookup. */
    static const uint32_t nibble[16] = {
        0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
        0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c, 0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c,
    };
    const uint8_t *p = data;
    while (data_len--) {
        crc ^= *p++;
        crc = (crc >> 4) ^ nibble[crc & 15];
        crc = (uint32_t)((crc >> 4) ^ nibble[crc & 15]);
    }
    return (uint32_t)crc;
#endif
}

uint32_t calculate_crc32(const uint8_t *data, size_t length)
{
    return (uint32_t)crc32_finalize(crc32_update(crc32_init(), data, length));
}
