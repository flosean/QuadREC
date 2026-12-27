#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Legacy 0x55 framing only. R SDK 0xAA and model-specific payloads stay separate.
 * Sequence is an opaque two-byte token; preserve the Action 2 capture convention. */
typedef struct {
    uint16_t sequence;
    uint8_t sender, receiver;
    uint8_t flags;
    uint8_t command_set;
    uint8_t command_id;
    const uint8_t *payload;
    size_t payload_length;
} duml_frame_t;

static inline uint16_t duml_command(duml_frame_t f) { return (uint16_t)((f.command_set << 8) | f.command_id); }
static inline uint16_t duml_le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static inline uint32_t duml_le32(const uint8_t *p) { return duml_le16(p) | ((uint32_t)duml_le16(p + 2) << 16); }

size_t duml_build(uint8_t *output, size_t capacity,
                  uint8_t sender, uint8_t receiver, uint16_t sequence,
                  uint8_t flags, uint8_t command_set, uint8_t command_id,
                  const uint8_t *payload, size_t payload_length);
bool duml_parse(const uint8_t *data, size_t length, duml_frame_t *frame);

/* BLE notifications may split or concatenate frames. Bounded by DUML's 10-bit length. */
typedef struct { uint8_t data[1023]; size_t used; } duml_rx_t;
/* The checked frame borrows the RX payload until the callback returns. */
typedef void (*duml_frame_callback_t)(duml_frame_t frame);
void duml_rx_feed(duml_rx_t *rx, const uint8_t *data, size_t length,
                  duml_frame_callback_t callback);
