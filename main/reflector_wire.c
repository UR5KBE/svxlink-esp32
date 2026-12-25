/*
 * OpenSVX - SvxReflector UDP wire format
 */
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <string.h>

#include "reflector_wire.h"

static uint16_t read_u16_be(const uint8_t *data)
{
    return (uint16_t)(((uint16_t)data[0] << 8) | data[1]);
}

static uint32_t read_u32_be(const uint8_t *data)
{
    return ((uint32_t)data[0] << 24) | ((uint32_t)data[1] << 16) |
           ((uint32_t)data[2] << 8) | data[3];
}

static void write_u16_be(uint8_t *data, uint16_t value)
{
    data[0] = (uint8_t)(value >> 8);
    data[1] = (uint8_t)value;
}

static void write_u32_be(uint8_t *data, uint32_t value)
{
    data[0] = (uint8_t)(value >> 24);
    data[1] = (uint8_t)(value >> 16);
    data[2] = (uint8_t)(value >> 8);
    data[3] = (uint8_t)value;
}

static bool is_control_type(uint16_t type)
{
    return type == REFLECTOR_UDP_HEARTBEAT ||
           type == REFLECTOR_UDP_FLUSH ||
           type == REFLECTOR_UDP_ALL_FLUSHED;
}

int reflector_wire_encode_tcp(uint8_t *out, size_t out_capacity,
                              uint16_t type, const uint8_t *body,
                              size_t body_len)
{
    if (out == NULL || (body_len > 0 && body == NULL)) {
        return -EINVAL;
    }
    if (body_len > UINT32_MAX - 2 || body_len > INT_MAX - 6 ||
        out_capacity < 6 || body_len > out_capacity - 6) {
        return -EMSGSIZE;
    }

    write_u32_be(out, (uint32_t)(body_len + 2));
    write_u16_be(out + 4, type);
    if (body_len > 0) {
        memcpy(out + 6, body, body_len);
    }
    return (int)(body_len + 6);
}

int reflector_wire_peek_tcp(const uint8_t *data, size_t buffered_len,
                            size_t max_payload_len,
                            reflector_tcp_frame_t *frame)
{
    if (data == NULL || frame == NULL) {
        return -EINVAL;
    }
    if (buffered_len < 4) {
        return 0;
    }

    uint32_t payload_len = read_u32_be(data);
    if (payload_len < 2 || payload_len > max_payload_len) {
        return -EBADMSG;
    }

    size_t frame_len = (size_t)payload_len + 4;
    if (buffered_len < frame_len) {
        return 0;
    }

    frame->type = read_u16_be(data + 4);
    frame->body = data + 6;
    frame->body_len = payload_len - 2;
    frame->frame_len = frame_len;
    return 1;
}

int reflector_wire_encode_audio(uint8_t *out, size_t out_capacity,
                                uint16_t client_id, uint16_t sequence,
                                const uint8_t *opus, size_t opus_len)
{
    if (out == NULL || opus == NULL || opus_len == 0) {
        return -EINVAL;
    }
    if (opus_len > UINT16_MAX ||
        out_capacity < REFLECTOR_UDP_AUDIO_HEADER_SIZE + opus_len) {
        return -EMSGSIZE;
    }

    write_u16_be(out, REFLECTOR_UDP_AUDIO);
    write_u16_be(out + 2, client_id);
    write_u16_be(out + 4, sequence);
    write_u16_be(out + 6, (uint16_t)opus_len);
    memcpy(out + REFLECTOR_UDP_AUDIO_HEADER_SIZE, opus, opus_len);
    return (int)(REFLECTOR_UDP_AUDIO_HEADER_SIZE + opus_len);
}

int reflector_wire_encode_control(uint8_t *out, size_t out_capacity,
                                  uint16_t type, uint16_t client_id,
                                  uint16_t sequence)
{
    if (out == NULL || !is_control_type(type)) {
        return -EINVAL;
    }
    if (out_capacity < REFLECTOR_UDP_HEADER_SIZE) {
        return -EMSGSIZE;
    }

    write_u16_be(out, type);
    write_u16_be(out + 2, client_id);
    write_u16_be(out + 4, sequence);
    return REFLECTOR_UDP_HEADER_SIZE;
}

int reflector_wire_decode_udp(const uint8_t *data, size_t len,
                              uint16_t expected_client_id,
                              reflector_udp_packet_t *packet)
{
    if (data == NULL || packet == NULL) {
        return -EINVAL;
    }
    if (len < REFLECTOR_UDP_HEADER_SIZE) {
        return -EMSGSIZE;
    }

    uint16_t type = read_u16_be(data);
    uint16_t client_id = read_u16_be(data + 2);
    if (client_id != 0 && client_id != expected_client_id) {
        return -ENOENT;
    }

    const uint8_t *payload = NULL;
    size_t payload_len = 0;
    if (type == REFLECTOR_UDP_AUDIO) {
        if (len < REFLECTOR_UDP_AUDIO_HEADER_SIZE) {
            return -EBADMSG;
        }
        payload_len = read_u16_be(data + 6);
        if (payload_len == 0 ||
            payload_len != len - REFLECTOR_UDP_AUDIO_HEADER_SIZE) {
            return -EBADMSG;
        }
        payload = data + REFLECTOR_UDP_AUDIO_HEADER_SIZE;
    } else if (is_control_type(type)) {
        if (len != REFLECTOR_UDP_HEADER_SIZE) {
            return -EBADMSG;
        }
    } else {
        return -ENOTSUP;
    }

    packet->type = type;
    packet->client_id = client_id;
    packet->sequence = read_u16_be(data + 4);
    packet->payload = payload;
    packet->payload_len = payload_len;
    return 0;
}
