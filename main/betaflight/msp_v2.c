#include "msp_v2.h"

#include <string.h>

static uint8_t frame_crc(const uint8_t *frame, size_t length)
{
    uint8_t crc = 0;
    for (size_t i = 3; i < 8 + length; ++i)
        crc = msp_v2_crc8_dvb_s2(crc, frame[i]);
    return crc;
}

void msp_v2_parser_reset(msp_v2_parser_t *parser)
{
    parser->used = parser->expected = 0;
}

bool msp_v2_parser_feed(msp_v2_parser_t *parser, uint8_t byte, msp_v2_reply_t *reply)
{
    if (!parser->used) {
        if (byte != '$') return false;
        parser->bytes[parser->used++] = byte;
        parser->expected = 0;
        return false;
    }
    parser->bytes[parser->used++] = byte;
    if (parser->used < parser->expected) return false;
    parser->expected = 0;
    while (parser->used != 0) {
        uint8_t *b = parser->bytes;
        bool bad = b[0] != '$' || (parser->used >= 2 && b[1] != 'X') ||
            (parser->used >= 3 && b[2] != '>' && b[2] != '!') ||
            (parser->used >= 4 && b[3] != 0);
        size_t length = parser->used >= 8 ? b[6] | ((size_t)b[7] << 8) : 0;
        bad |= length > MSP_V2_MAX_PAYLOAD;
        if (!bad && parser->used < 9 + length) {
            /* Bytes 4..7 are command and length, with no prefix checks. */
            if (parser->used >= 4) parser->expected = parser->used < 8 ? 8 : (uint16_t)(9 + length);
            return false;
        }
        if (!bad && frame_crc(b, length) == b[8 + length]) {
            reply->command = b[4] | ((uint16_t)b[5] << 8);
            reply->length = (uint16_t)length;
            reply->error = b[2] == '!';
            memcpy(reply->payload, b + 8, length);
            parser->used -= (uint16_t)(length + 9);
            if (parser->used) memmove(b, b + length + 9, parser->used);
            return true;
        }
        /* Slide past noise, corrupt CRCs and oversized headers without allocating. */
        const uint8_t *next = memchr(b + 1, '$', parser->used - 1);
        if (!next) { parser->used = 0; return false; }
        parser->used -= (uint16_t)(next - b);
        memmove(b, next, parser->used);
    }
    return false;
}

uint8_t msp_v2_crc8_dvb_s2(uint8_t crc, uint8_t value)
{
    /* CRC is linear: XOR the high and low nibble contributions at
     * compile time, keeping a single lookup per byte on the UART path.
     * Each constant is eight MSB-first steps with polynomial 0xd5. */
#define CRC_ROW(h) h, h^0xd5, h^0x7f, h^0xaa, h^0xfe, h^0x2b, h^0x81, h^0x54, \
                   h^0x29, h^0xfc, h^0x56, h^0x83, h^0xd7, h^0x02, h^0xa8, h^0x7d
    static const uint8_t table[256] = {
        CRC_ROW(0x00), CRC_ROW(0x52), CRC_ROW(0xa4), CRC_ROW(0xf6),
        CRC_ROW(0x9d), CRC_ROW(0xcf), CRC_ROW(0x39), CRC_ROW(0x6b),
        CRC_ROW(0xef), CRC_ROW(0xbd), CRC_ROW(0x4b), CRC_ROW(0x19),
        CRC_ROW(0x72), CRC_ROW(0x20), CRC_ROW(0xd6), CRC_ROW(0x84),
    };
#undef CRC_ROW
    return table[crc ^ value];
}

size_t msp_v2_build_request(uint16_t command,
                            const uint8_t *payload,
                            size_t payload_length,
                            uint8_t *output,
                            size_t output_capacity)
{
    const size_t frame_length = 9 + payload_length;
    if (output == NULL || payload_length > UINT16_MAX || output_capacity < frame_length ||
        (payload_length > 0 && payload == NULL)) {
        return 0;
    }

    memcpy(output, "$X<", 4); /* The terminating zero is the flags byte. */
    output[4] = (uint8_t)(command & 0xFF);
    output[5] = (uint8_t)(command >> 8);
    output[6] = (uint8_t)(payload_length & 0xFF);
    output[7] = (uint8_t)(payload_length >> 8);
    if (payload_length > 0) {
        memcpy(output + 8, payload, payload_length);
    }

    output[8 + payload_length] = frame_crc(output, payload_length);
    return frame_length;
}
