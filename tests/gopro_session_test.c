#include "gopro/gopro_session.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static unsigned writes, shots, waits;
static bool missing, reject_all, bad_version, legacy, unsupported, lost_shutter;
static void pause_ms(unsigned ms)
{
    assert(ms == 100);
    ++waits;
}
static gopro_exchange_result_t exchange(gopro_rx_t *rx, unsigned channel, const uint8_t *req, uint32_t ms)
{
    assert(ms && req[0]);
    ++writes;
    rx->data[0] = req[1];
    rx->data[1] = 0;
    rx->used = 2;
    switch (req[1]) {
    case GOPRO_CMD_HARDWARE_INFO:
        assert(!channel);
        if (!waits) { rx->data[1] = 1; break; }
        rx->data[2] = 1; rx->data[3] = legacy ? 60 : 100; rx->used = 4;
        break;
    case GOPRO_CMD_API_VERSION:
        memcpy(rx->data + 2, (uint8_t[]){1, 2, 1, 0}, 4);
        if (bad_version) rx->data[3] = 4;
        rx->used = 6;
        break;
    case GOPRO_CMD_IDENTIFY: return EXCHANGE_NO_REPLY;
    case 3:
        assert(channel == 3 && !memcmp(req, gopro_pairing_finish, 14));
        memcpy(rx->data, (uint8_t[]){3,0x81,8,1}, 4);
        rx->used = 4;
        break;
    case GOPRO_FEATURE_CAPABILITIES:
        assert(!legacy && channel == 2);
        return EXCHANGE_NO_REPLY;
    case GOPRO_QUERY_STATUS: {
        assert(channel == 2);
        if (missing) return EXCHANGE_NO_REPLY;
        if (req[0] == 1 && reject_all) { rx->data[1] = 1; break; }
        const uint8_t status[] = {0x13,0, 8,1,0, 10,1,0, 70,1,90, 82,1,1, 96,4,0,0,3,232,1,1,1};
        memcpy(rx->data, status, sizeof(status));
        rx->used = sizeof(status);
        break;
    }
    case GOPRO_CMD_SHUTTER:
        assert(!channel && req[0] == 3 && req[2] == 1 && req[3] <= 1);
        ++shots;
        if (lost_shutter) return EXCHANGE_NO_REPLY;
        break;
    case GOPRO_SETTING_KEEPALIVE:
        assert(channel == 1);
        rx->data[1] = unsupported;
        break;
    default: assert(0);
    }
    return EXCHANGE_REPLIED;
}

int main(void)
{
    gopro_session_t session = {.all_status = true, .exchange = exchange};
    gopro_status_t status;
    bad_version = true;
    assert(!gopro_session_setup(&session, pause_ms) && waits == 1 && !shots);
    bad_version = false;
    assert(gopro_session_setup(&session, pause_ms));
    reject_all = true;
    assert(gopro_session_status(&session, &status));
    assert(!session.all_status && status.telemetry.recording_valid && !status.encoding && status.battery == 90);
    session.all_status = true;
    missing = true;
    unsigned before = writes;
    assert(!gopro_session_status(&session, &status) && writes == before + 1);
    assert(gopro_session_keepalive(&session));
    unsupported = true;
    assert(!gopro_session_keepalive(&session));
    lost_shutter = true;
    assert(gopro_session_shutter(&session, true) == -3 && shots == 1);
    lost_shutter = false;
    assert(!gopro_session_shutter(&session, false) && shots == 2);
    legacy = true;
    assert(gopro_session_setup(&session, pause_ms));
    puts("GoPro: setup, API version, optional identification, no blind status or shutter retry passed.");
    return 0;
}
