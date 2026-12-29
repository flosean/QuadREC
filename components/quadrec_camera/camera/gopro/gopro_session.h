#pragma once
#include "gopro_protocol.h"

/* One request at a time. A complete negative reply and a silent write have
 * different recovery rules. There is one bounded RX buffer per active link. */
typedef enum { EXCHANGE_FAILED, EXCHANGE_REPLIED, EXCHANGE_NO_REPLY } gopro_exchange_result_t;
typedef gopro_exchange_result_t (*gopro_exchange_t)(gopro_rx_t *rx, unsigned channel,
                                                     const uint8_t *packet, uint32_t timeout_ms);
typedef struct {
    gopro_rx_t rx;
    gopro_exchange_t exchange;
    const gopro_requests_t *requests;
    const uint8_t *keepalive;
    bool all_status;
} gopro_session_t;

bool gopro_session_setup(gopro_session_t *session, void (*pause_ms)(unsigned));
bool gopro_session_keepalive(gopro_session_t *session);
bool gopro_session_status(gopro_session_t *session, gopro_status_t *status);
int gopro_session_shutter(gopro_session_t *session, bool start);
