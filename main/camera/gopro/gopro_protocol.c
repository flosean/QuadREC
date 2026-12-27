#include "gopro_protocol.h"

#include <string.h>
#include <stdio.h>

/* RequestPairingFinish: BLE payload length, command, SUCCESS, phoneName. */
const uint8_t gopro_pairing_finish[] = {
    13, 0x03, 0x01, 0x08, 0x00, 0x12, 7, 'Q','u','a','d','R','E','C'
};

const gopro_requests_t gopro_legacy = {
    .all_status = {1, GOPRO_QUERY_STATUS},
    .basic_status = {9, GOPRO_QUERY_STATUS, GOPRO_STATUS_BUSY, GOPRO_STATUS_ENCODING,
        GOPRO_STATUS_BATTERY, GOPRO_STATUS_READY, GOPRO_STATUS_PRESET_GROUP, GOPRO_STATUS_BATTERY_PRESENT,
        GOPRO_STATUS_STORAGE, GOPRO_STATUS_FREE_SPACE},
    .format = {3, GOPRO_QUERY_SETTINGS, 2, 3},
    .keepalive = {3, GOPRO_SETTING_KEEPALIVE, 1, 0x42},
};

const gopro_requests_t gopro_extended = {
    .all_status = {1, GOPRO_QUERY_STATUS_2B},
    .basic_status = {19, GOPRO_QUERY_STATUS_2B, 0, GOPRO_STATUS_BUSY, 0, GOPRO_STATUS_ENCODING,
        0, GOPRO_STATUS_BATTERY, 0, GOPRO_STATUS_READY, 0, GOPRO_STATUS_PRESET_GROUP,
        0, GOPRO_STATUS_BATTERY_PRESENT, 0, GOPRO_STATUS_FLATMODE,
        0, GOPRO_STATUS_STORAGE, 0, GOPRO_STATUS_FREE_SPACE},
    .format = {5, GOPRO_QUERY_SETTINGS_2B, 0, 2, 0, 3},
    .keepalive = {5, GOPRO_EXTENDED_SETTING, 0, GOPRO_SETTING_KEEPALIVE, 1, 0x42},
};

static uint64_t big_endian(const uint8_t *data, size_t length)
{
    uint64_t value = 0;
    for (size_t i = 0; i < length; ++i) value = (value << 8) | data[i];
    return value;
}

bool gopro_api_version_supported(const uint8_t *data, size_t length)
{
    /* 0x51 response: result, major-length/value, minor-length/value.
     * Match the official SDK's supported API 2.0, not arbitrary future 2.x. */
    return data && length == 6 && data[0] == GOPRO_CMD_API_VERSION && data[1] == 0 &&
        data[2] == 1 && data[3] == 2 && data[4] == 1 && data[5] == 0;
}

bool gopro_legacy_model(const uint8_t *hardware, size_t length)
{
    /* Avoid an unsupported protobuf query on documented legacy models. The
     * first hardware-info field is a length-prefixed big-endian model number.
     * LIT HERO (70) sits between the two Mission models. Probe all unknowns. */
    if (!hardware || length < 4 || hardware[0] != GOPRO_CMD_HARDWARE_INFO || hardware[1] ||
        !hardware[2] || hardware[2] > 4 || hardware[2] > length - 3) return false;
    switch (big_endian(hardware + 3, hardware[2])) {
    case 55: case 57: case 58: case 60: case 62: case 64: case 65: case 70: return true;
    default: return false;
    }
}

bool gopro_reply_matches(uint8_t expected, const uint8_t *data, size_t length)
{
    if (!data || length < 2) return false;
    if ((expected == GOPRO_EXTENDED_SETTING || expected == GOPRO_SETTING_KEEPALIVE) &&
        data[0] == GOPRO_SETTING_KEEPALIVE) return length == 2 && data[1] <= 2;
    if (data[0] != expected) return false;
    /* Older parsers can reject just the feature or marker as an unknown TLV. */
    if (length == 2 && (data[1] == 1 || data[1] == 2)) return true;
    if (expected == GOPRO_FEATURE_CAPABILITIES)
        return data[1] == GOPRO_CAPABILITIES_REPLY;
    if (expected == GOPRO_EXTENDED_SETTING)
        return length == 4 && data[1] == 0 && data[2] == GOPRO_SETTING_KEEPALIVE && data[3] <= 2;
    return true;
}

bool gopro_keepalive_ok(const uint8_t *data, size_t length)
{
    return gopro_reply_matches(GOPRO_EXTENDED_SETTING, data, length) && data[length - 1] == 0;
}

/* ResponseGetCameraCapabilities is proto2. Walk bounded fields so future
 * extensions, including strings containing tag bytes, cannot select a mode. */
static bool varint(const uint8_t **p, const uint8_t *end, uint64_t *value)
{
    *value = 0;
    for (unsigned shift = 0; shift < 64 && *p < end; shift += 7) {
        uint8_t b = *(*p)++;
        if (shift == 63 && b > 1) return false;
        *value |= (uint64_t)(b & 0x7f) << shift;
        if (!(b & 0x80)) return true;
    }
    return false;
}

typedef struct {
    uint32_t number, wire;
    uint64_t value; /* Varint or byte count. */
    const uint8_t *bytes;
} proto_field_t;

static bool next_field(const uint8_t **p, const uint8_t *end, proto_field_t *field)
{
    uint64_t key;
    if (!varint(p, end, &key) || key < 8 || key > UINT32_MAX) return false;
    field->number = (uint32_t)(key >> 3);
    field->wire = (uint32_t)(key & 7);
    switch (field->wire) {
    case 0: return varint(p, end, &field->value);
    case 1: field->value = 8; break;
    case 2: if (!varint(p, end, &field->value)) return false; break;
    case 5: field->value = 4; break;
    default: return false;
    }
    if (field->value > (uint64_t)(end - *p)) return false;
    field->bytes = *p;
    *p += (size_t)field->value;
    return true;
}

bool gopro_parse_capabilities(const uint8_t *data, size_t length, bool *two_byte_ids)
{
    if (!two_byte_ids || !gopro_reply_matches(GOPRO_FEATURE_CAPABILITIES, data, length)) return false;
    if (data[1] != GOPRO_CAPABILITIES_REPLY) {
        *two_byte_ids = false; /* TLV error from a camera without this operation. */
        return true;
    }
    const uint8_t *p = data + 2, *end = data + length;
    bool schema = false, protocol = false, flag = false, wide = false;
    unsigned result = 0;
    while (p < end) {
        proto_field_t f;
        if (!next_field(&p, end, &f)) return false;
        if (f.number == 1) {
            if (result || f.wire != 0 || (f.value != 1 && f.value != 3)) return false;
            result = (unsigned)f.value;
        } else if (f.number == 2) {
            if (schema || f.wire != 2 || !f.value) return false;
            schema = true;
        } else if (f.number == 3) {
            if (protocol || f.wire != 2) return false;
            protocol = true;
            const uint8_t *sub = f.bytes;
            while (sub < p) {
                proto_field_t cap;
                if (!next_field(&sub, p, &cap)) return false;
                if (cap.number != 1) continue;
                if (flag || cap.wire != 0 || cap.value > 1) return false;
                flag = true;
                wide = cap.value == 1;
            }
        }
    }
    if (!result || (result == 1 && !schema)) return false;
    *two_byte_ids = result == 1 && wide; /* NOT_SUPPORTED or absent flag defaults to legacy. */
    return true;
}

int gopro_rx_feed(gopro_rx_t *rx, const uint8_t *packet, size_t length)
{
    if (!packet || !length) goto invalid;
    size_t header = 1;
    uint8_t first = packet[0];
    if (first & 0x80) {
        if ((first & 0x70) || !rx->expected || rx->used >= rx->expected ||
            (first & 0x0f) != rx->sequence) goto invalid;
        rx->sequence = (rx->sequence + 1) & 0x0f;
    } else {
        rx->used = 0;
        rx->sequence = 0;
        switch (first & 0x60) {
        case 0x00: rx->expected = first & 0x1f; break;
        case 0x20:
            if (length < 2) goto invalid;
            header = 2;
            rx->expected = ((size_t)(first & 0x1f) << 8) | packet[1];
            break;
        case 0x40:
            if (length < 3 || (first & 0x1f)) goto invalid;
            header = 3;
            rx->expected = ((size_t)packet[1] << 8) | packet[2];
            break;
        default: goto invalid;
        }
        if (!rx->expected || rx->expected > sizeof(rx->data)) goto invalid;
    }
    if (length <= header || length - header > rx->expected - rx->used) goto invalid;
    memcpy(rx->data + rx->used, packet + header, length - header);
    rx->used += length - header;
    return rx->used == rx->expected ? 1 : 0;
invalid:
    rx->expected = rx->used = 0;
    return -1;
}

/* Only the ID grows. Length and individual value encodings stay unchanged. */
static bool read_tlv(const uint8_t *data, size_t length, size_t *i, bool wide,
                     uint16_t *id, size_t *size)
{
    size_t width = wide ? 2 : 1;
    if (length - *i < width + 1) return false;
    *id = (uint16_t)big_endian(data + *i, width);
    *i += width;
    *size = data[(*i)++];
    return *size <= length - *i;
}

bool gopro_parse_status(const uint8_t *data, size_t length, gopro_status_t *status)
{
    if (!data || !status || length < 2 || data[1]) return false;
    bool wide = data[0] == GOPRO_QUERY_STATUS_2B;
    if (!wide && data[0] != GOPRO_QUERY_STATUS) return false;
    gopro_status_t result = {0};
    camera_snapshot_t *v = &result.telemetry;
    unsigned found = 0;
    int flatmode = -1;
    bool battery_absent = false;
    uint8_t seen[32] = {0};
    for (size_t i = 2; i < length;) {
        uint16_t id;
        size_t size;
        if (!read_tlv(data, length, &i, wide, &id, &size)) return false;
        /* All consumed statuses are below 256. Never alias 0x010a to encoding. */
        if (id > UINT8_MAX) { i += size; continue; }
        if (seen[id / 8] & (1U << (id % 8))) return false;
        seen[id / 8] |= (uint8_t)(1U << (id % 8));
        /* Validate field width before reading a value. Unknown TLVs stay opaque. */
        static const struct { uint8_t width; bool flag; } fields[] = {
            [GOPRO_STATUS_BUSY] = {1, true}, [GOPRO_STATUS_ENCODING] = {1, true},
            [GOPRO_STATUS_READY] = {1, true}, [GOPRO_STATUS_BATTERY_PRESENT] = {1, true},
            [GOPRO_STATUS_BATTERY] = {1}, [GOPRO_STATUS_HILIGHTS] = {1}, [GOPRO_STATUS_FLATMODE] = {1},
            [GOPRO_STATUS_STORAGE] = {1}, [GOPRO_STATUS_FREE_SPACE] = {8},
            [GOPRO_STATUS_PRESET] = {4}, [GOPRO_STATUS_PRESET_GROUP] = {4},
            [6] = {1, true}, [85] = {1, true}, [111] = {1, true}, [13] = {4}, [35] = {4},
        };
        if (id >= sizeof(fields) / sizeof(fields[0]) || !fields[id].width) { i += size; continue; }
        if (size != fields[id].width || (fields[id].flag && data[i] > 1)) return false;
        uint8_t byte = data[i];
        switch (id) {
        case GOPRO_STATUS_BUSY: result.busy = byte; found |= 1; break;
        case GOPRO_STATUS_ENCODING: result.encoding = byte; found |= 2; break;
        case GOPRO_STATUS_READY: result.ready = byte; found |= 4; break;
        case GOPRO_STATUS_BATTERY_PRESENT: battery_absent = !byte; break;
        case GOPRO_STATUS_BATTERY: result.battery = byte; found |= 8; break;
        case GOPRO_STATUS_HILIGHTS: v->hilights = byte; v->hilights_valid = true; break;
        case GOPRO_STATUS_FLATMODE: flatmode = byte; break;
        case GOPRO_STATUS_PRESET_GROUP:
            result.preset_group = (uint32_t)big_endian(data + i, size);
            found |= 16;
            break;
        case GOPRO_STATUS_PRESET:
            v->preset = (uint32_t)big_endian(data + i, size);
            v->preset_valid = v->preset != UINT32_MAX;
            break;
        case 6: v->temperature_valid = true; v->temperature = byte ? 2 : 0; break;
        case 85: v->cold_valid = true; v->cold = byte; break;
        case 111: v->write_speed_valid = true; v->write_speed_error = byte; break;
        case 13:
            v->record_time = (uint32_t)big_endian(data + i, size);
            v->record_time_valid = true;
            break;
        case 35:
            v->remain_time = (uint32_t)big_endian(data + i, size);
            v->remain_time_valid = v->remain_time != UINT32_MAX;
            break;
        case GOPRO_STATUS_FREE_SPACE: {
            /* Reserve zero for an actual zero reading, not a rounded KiB value. */
            uint64_t kb = big_endian(data + i, 8);
            uint64_t mb = kb && kb < 1024 ? 1 : kb / 1024;
            v->remain_capacity_valid = mb <= UINT32_MAX;
            v->remain_capacity = (uint32_t)mb;
            break;
        }
        case GOPRO_STATUS_STORAGE:
            v->storage = byte;
            v->storage_valid = byte <= 4 || byte == 8;
            break;
        default: break;
        }
        i += size;
    }
    /* Externally powered cameras may explicitly report no internal battery. */
    if (battery_absent) { found |= 8; result.battery = 0; }
    if (found != 31 || result.battery > 100) return false;
    result.battery_valid = !battery_absent;
    v->valid = true;
    v->recording = result.encoding;
    v->battery = result.battery;
    v->mode_valid = true;
    v->video_mode = result.preset_group == GOPRO_PRESET_GROUP_VIDEO;
    /* Mission has a single flat preset group. GENERAL alone never authorizes
     * the shutter. Check EnumFlatMode for Video, Looping or Slo-Mo. */
    bool general = wide && result.preset_group == GOPRO_PRESET_GROUP_GENERAL;
    if (general || (wide && v->video_mode && flatmode >= 0))
        v->video_mode = flatmode == 12 || flatmode == 15 || flatmode == 27;
    v->recording_valid = v->video_mode;
    v->hilights_valid &= v->video_mode && result.encoding;
    v->record_time_valid &= v->video_mode;
    v->remain_time_valid &= v->video_mode;
    bool photo = result.preset_group == 1001 || (general && flatmode >= 16 && flatmode <= 19);
    bool lapse = result.preset_group == 1002 || (general && (flatmode == 13 || flatmode == 24));
    snprintf(v->mode, sizeof(v->mode), "%s",
        v->video_mode ? "VIDEO" : photo ? "PHOTO" : lapse ? "TIMELAPSE" : "NON-VIDEO");
    *status = result;
    return true;
}

static const char *resolution(uint8_t value)
{
    switch (value) {
    case 1: return "4K"; case 4: return "2.7K"; case 6: case 111: return "2.7K4:3";
    case 7: return "1440"; case 9: return "1080"; case 12: return "720";
    case 18: case 112: return "4K4:3"; case 21: return "5.6K";
    case 24: return "5K"; case 25: return "5K4:3";
    case 26: case 107: return "5.3K8:7"; case 27: case 113: return "5.3K4:3";
    case 28: case 108: return "4K8:7"; case 31: return "8K";
    case 35: return "5.3K21:9"; case 36: return "4K21:9";
    case 37: return "4K1:1"; case 38: return "900"; case 39: return "4KSPH";
    case 40: return "8K4:3"; case 44: return "1440 4:3";
    case 100: return "5.3K"; case 109: return "4K9:16"; case 110: return "10809:16";
    default: return NULL;
    }
}

bool gopro_parse_format(const uint8_t *data, size_t length, char parameters[21])
{
    if (!data || !parameters || length < 2 || data[1]) return false;
    bool wide = data[0] == GOPRO_QUERY_SETTINGS_2B;
    if (!wide && data[0] != GOPRO_QUERY_SETTINGS) return false;
    const char *res = NULL;
    unsigned fps = 0, found = 0;
    for (size_t i = 2; i < length;) {
        uint16_t id;
        size_t size;
        if (!read_tlv(data, length, &i, wide, &id, &size)) return false;
        if (id == 2 || id == 3) {
            unsigned bit = id == 2 ? 1 : 2;
            if (size != 1 || (found & bit)) return false;
            found |= bit;
            if (id == 2) res = resolution(data[i]);
            else {
                static const uint16_t rates[] = {
                    [0] = 240, [1] = 120, [2] = 100, [3] = 90, [5] = 60, [6] = 50,
                    [8] = 30, [9] = 25, [10] = 24, [13] = 200, [15] = 400, [16] = 360,
                    [17] = 300, [18] = 480, [19] = 960, [20] = 800,
                };
                if (data[i] < sizeof(rates) / sizeof(rates[0])) fps = rates[data[i]];
            }
        }
        i += size;
    }
    if (found != 3 || !res || !fps) return false;
    snprintf(parameters, 21, "%s %u", res, fps);
    return true;
}

bool gopro_advertisement(const uint8_t *data, size_t length, bool remembered, bool auto_wake)
{
    if (!data) return false;
    bool service = false, known = false;
    for (size_t i = 0; i < length;) {
        size_t size = data[i++];
        if (!size) break;
        if (size > length - i) return false;
        if (data[i] == 0x02 || data[i] == 0x03) {
            if ((size - 1) % 2) return false;
            for (size_t j = 1; j + 1 < size; j += 2)
                if (data[i+j] == 0xa6 && data[i+j+1] == 0xfe) service = true;
        } else if (data[i] == 0xff && size >= 3 && data[i+1] == 0xf2 && data[i+2] == 0x02) {
            /* Open GoPro advertising schemas 2 and 3 share these status bits. */
            if (size < 4 || known) return false;
            if (data[i+3] == 2 || data[i+3] == 3) {
                if (size != 15) return false;
                known = true;
                bool awake = (data[i+4] & 1) != 0;
                bool pairing = (data[i+4] & 4) != 0;
                if ((!remembered && !pairing) || (!awake && !auto_wake)) return false;
            }
        }
        i += size;
    }
    /* A service-only advertisement cannot prove the camera is awake. */
    return service && (known || auto_wake);
}
