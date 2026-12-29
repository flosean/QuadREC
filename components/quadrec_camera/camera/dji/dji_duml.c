#include "dji_duml.h"
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_rom_crc.h"
#endif

static uint8_t header_crc(const uint8_t *data)
{
    static const uint8_t nibble[16] = { /* reflected polynomial 0x8c */
        0x00, 0x9d, 0x23, 0xbe, 0x46, 0xdb, 0x65, 0xf8,
        0x8c, 0x11, 0xaf, 0x32, 0xca, 0x57, 0xe9, 0x74,
    };
    uint8_t crc = 0x77;
    for (unsigned i = 0; i < 3; ++i) {
        crc ^= data[i];
        crc = (crc >> 4) ^ nibble[crc & 15];
        crc = (crc >> 4) ^ nibble[crc & 15];
    }
    return crc;
}

static uint16_t duml_crc16(const uint8_t *data, size_t length)
{
    uint16_t crc = 0x3692;
#ifdef ESP_PLATFORM
    /* ROM complements the input and output. DUML uses the raw accumulator. */
    return (uint16_t)~esp_rom_crc16_le((uint16_t)~crc, data, length);
#else
    while (length--) {
        crc ^= *data++;
        for (unsigned i = 0; i < 8; ++i) crc = (crc >> 1) ^ ((crc & 1) ? 0x8408 : 0);
    }
    return crc;
#endif
}

size_t duml_build(uint8_t *output, size_t capacity,
                  uint8_t sender, uint8_t receiver, uint16_t sequence,
                  uint8_t flags, uint8_t command_set, uint8_t command_id,
                  const uint8_t *payload, size_t payload_length)
{
    if (!output || payload_length > 0x3ff - 13 || (payload_length && !payload)) return 0;
    size_t total_length = 13 + payload_length;
    if (total_length > capacity) return 0;

    output[0] = 0x55;
    output[1] = total_length & 0xff;
    output[2] = 0x04 | ((total_length >> 8) & 0x03);
    output[3] = header_crc(output);
    output[4] = sender;
    output[5] = receiver;
    output[6] = sequence >> 8;
    output[7] = sequence & 0xff;
    output[8] = flags;
    output[9] = command_set;
    output[10] = command_id;
    if (payload_length) memcpy(output + 11, payload, payload_length);
    uint16_t crc = duml_crc16(output, total_length - 2);
    output[total_length - 2] = crc & 0xff;
    output[total_length - 1] = crc >> 8;
    return total_length;
}

/* Need four bytes for the header. Zero means discard the leading byte. */
static size_t frame_size(const uint8_t *data, size_t used)
{
    if (used && data[0] != 0x55) return 0;
    if (used < 4) return 4;
    size_t n = duml_le16(data + 1) & 0x3ff;
    return (data[2] >> 2) == 1 && n >= 13 &&
           data[3] == header_crc(data) ? n : 0;
}

static bool parse_body(const uint8_t *data, size_t length, duml_frame_t *frame)
{
    if (duml_le16(data + length - 2) != duml_crc16(data, length - 2)) return false;
    *frame = (duml_frame_t) {
        .sender = data[4], .receiver = data[5],
        .sequence = ((uint16_t)data[6] << 8) | data[7],
        .flags = data[8],
        .command_set = data[9],
        .command_id = data[10],
        .payload = data + 11,
        .payload_length = length - 13,
    };
    return true;
}

bool duml_parse(const uint8_t *data, size_t length, duml_frame_t *frame)
{
    return data && frame && length >= 13 && frame_size(data, length) == length && parse_body(data, length, frame);
}

void duml_rx_feed(duml_rx_t *rx, const uint8_t *data, size_t length,
                  duml_frame_callback_t callback)
{
    if (!rx || !data || !callback) return;
    while (length || rx->used) {
        /* A complete notification is already contiguous. Borrow it for the
         * synchronous callback and buffer only split frames. */
        bool buffered = rx->used != 0;
        const uint8_t *bytes = buffered ? rx->data : data;
        size_t available = buffered ? rx->used : length;
        size_t expected = frame_size(bytes, available);
        if (available < expected) {
            if (!buffered) {
                memcpy(rx->data, data, length);
                rx->used = length;
                return;
            }
            if (!length) return;
            size_t n = expected - available;
            if (n > length) n = length;
            memcpy(rx->data + available, data, n);
            rx->used += n;
            data += n;
            length -= n;
            continue;
        }
        duml_frame_t frame;
        size_t consumed = expected;
        if (expected && parse_body(bytes, expected, &frame)) {
            callback(frame);
        } else {
            /* A corrupt frame may enclose the next valid header. */
            const uint8_t *next = memchr(bytes + 1, 0x55, available - 1);
            consumed = next ? (size_t)(next - bytes) : available;
        }
        if (buffered) {
            rx->used = available - consumed;
            if (rx->used) memmove(rx->data, bytes + consumed, rx->used);
        } else {
            data += consumed;
            length -= consumed;
        }
    }
}
