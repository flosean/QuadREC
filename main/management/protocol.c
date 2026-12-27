#include "protocol.h"
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_rom_crc.h"
#endif

uint32_t rr_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
void rr_put32(uint8_t *p, uint32_t n)
{
    for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(n >> (8 * i));
}
uint32_t rr_crc32(const uint8_t *data, size_t length)
{
#ifdef ESP_PLATFORM
    /* The ROM routine complements both ends, so zero starts a fresh CRC. */
    return esp_rom_crc32_le(0, data, length);
#else
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < length; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U)));
    }
    return ~crc;
#endif
}
size_t rr_encode(const rr_packet_t *p, uint8_t *out)
{
    if (p->length > RR_PAYLOAD_MAX) return 0;
    memcpy(out, "RREC", 4);
    out[4] = 1; out[5] = p->command;
    rr_put32(out + 6, p->session); rr_put32(out + 10, p->sequence);
    out[14] = (uint8_t)p->length; out[15] = (uint8_t)(p->length >> 8);
    memcpy(out + 16, p->payload, p->length);
    rr_put32(out + 16 + p->length, rr_crc32(out, 16 + p->length));
    return 20 + p->length;
}
static size_t payload_size(const uint8_t *data)
{
    return data[14] | (size_t)data[15] << 8;
}

/* Both transports check the header and bounds before entering here. */
static bool decode_body(const uint8_t *data, size_t length, rr_packet_t *p)
{
    if (rr_u32(data + 16 + length) != rr_crc32(data, 16 + length)) return false;
    p->command = data[5];
    p->session = rr_u32(data + 6);
    p->sequence = rr_u32(data + 10);
    p->length = (uint16_t)length;
    memcpy(p->payload, data + 16, length);
    return true;
}

bool rr_decode(const uint8_t *wire, size_t size, rr_packet_t *p)
{
    return size >= 20 && size <= RR_FRAME_MAX && !memcmp(wire, "RREC", 4) &&
           wire[4] == 1 && payload_size(wire) == size - 20 && decode_body(wire, size - 20, p);
}

bool rr_feed(rr_parser_t *s, uint8_t byte, rr_packet_t *p)
{
    if (!s->used) {
        if (byte != 'R') return false;
        s->data[s->used++] = byte;
        s->expected = 0;
        return false;
    }
    s->data[s->used++] = byte;
    /* Once the prefix is verified, only the length and CRC need checks.
     * Recovered trailing bytes still need a full header check. */
    if (s->used < s->expected) return false;
    s->expected = 0;
    while (s->used) {
        const uint8_t *next;
        size_t prefix = s->used < 4 ? s->used : 4;
        if (memcmp(s->data, "RREC", prefix) != 0 || (s->used >= 5 && s->data[4] != 1)) goto discard;
        if (s->used < 16) {
            if (s->used >= 5) s->expected = 16;
            return false;
        }
        size_t length = payload_size(s->data);
        if (length > RR_PAYLOAD_MAX) goto discard;
        if (s->used < length + 20) {
            s->expected = (uint16_t)(length + 20);
            return false;
        }
        if (!decode_body(s->data, length, p)) goto discard;
        s->used -= (uint16_t)(length + 20);
        if (s->used) memmove(s->data, s->data + length + 20, s->used);
        return true;
discard:
        /* Skip noise in one move, including corrupt maximum-size frames. */
        next = memchr(s->data + 1, 'R', s->used - 1);
        if (!next) { s->used = 0; return false; }
        s->used -= (uint16_t)(next - s->data);
        memmove(s->data, next, s->used);
    }
    return false;
}
