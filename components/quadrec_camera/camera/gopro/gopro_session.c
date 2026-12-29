#include "gopro_session.h"
#include <string.h>

bool gopro_session_setup(gopro_session_t *s, void (*pause_ms)(unsigned))
{
    const uint8_t hardware[] = {1, GOPRO_CMD_HARDWARE_INFO};
    gopro_rx_t *rx = &s->rx;
    for (unsigned attempt = 0; ; ++attempt) {
        if (s->exchange(rx, 0, hardware, 3000) != EXCHANGE_REPLIED) return false;
        if (rx->data[1] == 0) break;
        unsigned wait = gopro_hardware_retry_ms(attempt);
        if (!wait) return false;
        pause_ms(wait);
    }
    bool legacy = gopro_legacy_model(rx->data, rx->used);
    const uint8_t version[] = {1, GOPRO_CMD_API_VERSION};
    const uint8_t identify[] = {1, GOPRO_CMD_IDENTIFY};
    if (s->exchange(rx, 0, version, 3000) != EXCHANGE_REPLIED ||
        !gopro_api_version_supported(rx->data, rx->used)) return false;

    /* Some cameras never answer third-party identification. Only a completed
     * write without a response is tolerated. Pairing still needs confirmation. */
    gopro_exchange_result_t identified = s->exchange(rx, 0, identify, 3000);
    if (identified == EXCHANGE_FAILED || (identified == EXCHANGE_REPLIED && rx->data[1])) return false;
    if (s->exchange(rx, 3, gopro_pairing_finish, 3000) != EXCHANGE_REPLIED || rx->used != 4 ||
        memcmp(rx->data, (uint8_t[]){0x03, 0x81, 0x08, 0x01}, 4)) return false;

    bool wide = false;
    if (!legacy) {
        const uint8_t capabilities[] = {2, GOPRO_FEATURE_CAPABILITIES, GOPRO_GET_CAPABILITIES};
        gopro_exchange_result_t result = s->exchange(rx, 2, capabilities, 1500);
        if (result == EXCHANGE_FAILED || (result == EXCHANGE_REPLIED &&
            !gopro_parse_capabilities(rx->data, rx->used, &wide))) return false;
    }
    const gopro_requests_t *selected = wide ? &gopro_extended : &gopro_legacy;
    if (selected != s->requests) s->all_status = true;
    s->requests = selected;
    s->keepalive = selected->keepalive;
    return true;
}

bool gopro_session_keepalive(gopro_session_t *s)
{
    if (!s->keepalive || s->exchange(&s->rx, 1, s->keepalive, 3000) != EXCHANGE_REPLIED) return false;
    if (gopro_keepalive_ok(s->rx.data, s->rx.used)) return true;
    /* Only an explicit rejection permits switching to the legacy form. */
    if (s->keepalive != gopro_extended.keepalive) return false;
    s->keepalive = gopro_legacy.keepalive;
    return s->exchange(&s->rx, 1, s->keepalive, 3000) == EXCHANGE_REPLIED &&
           gopro_keepalive_ok(s->rx.data, s->rx.used);
}

bool gopro_session_status(gopro_session_t *s, gopro_status_t *status)
{
    if (!s->requests) return false;
    const uint8_t *basic = s->requests->basic_status;
    gopro_exchange_result_t received = s->exchange(&s->rx, 2, s->all_status ? s->requests->all_status : basic, 3000);
    if (received == EXCHANGE_REPLIED && gopro_parse_status(s->rx.data, s->rx.used, status)) return true;
    if (!s->all_status) return false;
    s->all_status = false;
    /* A late reply from an ambiguous exchange must never acknowledge a retry. */
    return received == EXCHANGE_REPLIED && s->exchange(&s->rx, 2, basic, 3000) == EXCHANGE_REPLIED &&
           gopro_parse_status(s->rx.data, s->rx.used, status);
}

int gopro_session_shutter(gopro_session_t *s, bool start)
{
    const uint8_t shutter[] = {3, GOPRO_CMD_SHUTTER, 1, start ? 1 : 0};
    if (s->exchange(&s->rx, 0, shutter, 3000) != EXCHANGE_REPLIED) return -3;
    return s->rx.data[1]; /* ACK only. Always query actual recording status. */
}
