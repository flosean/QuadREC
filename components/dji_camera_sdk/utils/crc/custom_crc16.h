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

#ifndef CUSTOM_CRC16_H
#define CUSTOM_CRC16_H

#include <stdlib.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Keep the generated streaming API for SDK users. RotorREC also uses
 * the single-buffer helper below. The DJI seed has no final XOR. */
#define CRC_ALGO_TABLE_DRIVEN 1
typedef uint_fast16_t crc16_t;

static inline crc16_t crc_init(void) { return 0x3aa3; }
crc16_t crc16_update(crc16_t crc, const void *data, size_t data_len);
static inline crc16_t crc16_finalize(crc16_t crc) { return crc; }

uint16_t calculate_crc16(const uint8_t *data, size_t length);

#ifdef __cplusplus
}           /* closing brace for extern "C" */
#endif

#endif      /* CUSTOM_CRC16_H */
