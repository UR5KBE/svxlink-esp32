#include "svx_wire.h"

#include <limits.h>
#include <string.h>

static void write_u16_be(uint16_t value, uint8_t *output)
{
    output[0] = (uint8_t)(value >> 8);
    output[1] = (uint8_t)value;
}

static uint16_t read_u16_be(const uint8_t *input)
{
    return (uint16_t)(((uint16_t)input[0] << 8) | input[1]);
}

static void write_u32_be(uint32_t value, uint8_t *output)
{
    output[0] = (uint8_t)(value >> 24);
    output[1] = (uint8_t)(value >> 16);
    output[2] = (uint8_t)(value >> 8);
    output[3] = (uint8_t)value;
}

static uint32_t read_u32_be(const uint8_t *input)
{
    return ((uint32_t)input[0] << 24) |
           ((uint32_t)input[1] << 16) |
           ((uint32_t)input[2] << 8) |
           (uint32_t)input[3];
}

svx_wire_status_t svx_tcp_frame_encode(
    uint16_t type,
    const uint8_t *payload,
    size_t payload_size,
    uint8_t *output,
    size_t output_capacity,
    size_t *output_size)
{
    size_t body_size;
    size_t frame_size;

    if (output == NULL || output_size == NULL ||
        (payload == NULL && payload_size != 0)) {
        return SVX_WIRE_INVALID_ARGUMENT;
    }

    if (payload_size > UINT32_MAX - SVX_TCP_MESSAGE_TYPE_SIZE) {
        return SVX_WIRE_INVALID_ARGUMENT;
    }

    body_size = SVX_TCP_MESSAGE_TYPE_SIZE + payload_size;
    if (body_size > SIZE_MAX - SVX_TCP_FRAME_PREFIX_SIZE) {
        return SVX_WIRE_INVALID_ARGUMENT;
    }
    frame_size = SVX_TCP_FRAME_PREFIX_SIZE + body_size;

    if (output_capacity < frame_size) {
        return SVX_WIRE_BUFFER_TOO_SMALL;
    }

    write_u32_be((uint32_t)body_size, output);
    write_u16_be(type, output + SVX_TCP_FRAME_PREFIX_SIZE);
    if (payload_size != 0) {
        for (size_t i = 0; i < payload_size; ++i) {
            output[SVX_TCP_FRAME_PREFIX_SIZE + SVX_TCP_MESSAGE_TYPE_SIZE + i] =
                payload[i];
        }
    }

    *output_size = frame_size;
    return SVX_WIRE_OK;
}

svx_wire_status_t svx_tcp_frame_decode(
    const uint8_t *frame,
    size_t frame_size,
    svx_tcp_message_t *message)
{
    if (frame == NULL || message == NULL) {
        return SVX_WIRE_INVALID_ARGUMENT;
    }

    if (frame_size < SVX_TCP_FRAME_PREFIX_SIZE +
                     SVX_TCP_MESSAGE_TYPE_SIZE) {
        return SVX_WIRE_INVALID_FRAME;
    }

    const uint32_t body_size = read_u32_be(frame);
    if (body_size < SVX_TCP_MESSAGE_TYPE_SIZE ||
        (size_t)body_size != frame_size - SVX_TCP_FRAME_PREFIX_SIZE) {
        return SVX_WIRE_INVALID_FRAME;
    }

    message->type = read_u16_be(frame + SVX_TCP_FRAME_PREFIX_SIZE);
    message->payload =
        frame + SVX_TCP_FRAME_PREFIX_SIZE + SVX_TCP_MESSAGE_TYPE_SIZE;
    message->payload_size = body_size - SVX_TCP_MESSAGE_TYPE_SIZE;
    return SVX_WIRE_OK;
}

svx_wire_status_t svx_udp_v2_header_encode(
    const svx_udp_v2_header_t *header,
    uint8_t *output,
    size_t output_capacity)
{
    if (header == NULL || output == NULL) {
        return SVX_WIRE_INVALID_ARGUMENT;
    }

    if (output_capacity < SVX_UDP_V2_HEADER_SIZE) {
        return SVX_WIRE_BUFFER_TOO_SMALL;
    }

    write_u16_be(header->type, output);
    write_u16_be(header->client_id, output + 2);
    write_u16_be(header->sequence, output + 4);
    return SVX_WIRE_OK;
}

svx_wire_status_t svx_udp_v2_header_decode(
    const uint8_t *packet,
    size_t packet_size,
    svx_udp_v2_header_t *header,
    const uint8_t **payload,
    size_t *payload_size)
{
    if (packet == NULL || header == NULL ||
        payload == NULL || payload_size == NULL) {
        return SVX_WIRE_INVALID_ARGUMENT;
    }

    if (packet_size < SVX_UDP_V2_HEADER_SIZE) {
        return SVX_WIRE_INVALID_FRAME;
    }

    header->type = read_u16_be(packet);
    header->client_id = read_u16_be(packet + 2);
    header->sequence = read_u16_be(packet + 4);
    *payload = packet + SVX_UDP_V2_HEADER_SIZE;
    *payload_size = packet_size - SVX_UDP_V2_HEADER_SIZE;
    return SVX_WIRE_OK;
}

svx_wire_status_t svx_auth_challenge_decode(
    const uint8_t *payload,
    size_t payload_size,
    uint8_t challenge[SVX_AUTH_CHALLENGE_SIZE])
{
    if (payload == NULL || challenge == NULL) {
        return SVX_WIRE_INVALID_ARGUMENT;
    }

    if (payload_size != sizeof(uint16_t) + SVX_AUTH_CHALLENGE_SIZE ||
        read_u16_be(payload) != SVX_AUTH_CHALLENGE_SIZE) {
        return SVX_WIRE_INVALID_FRAME;
    }

    memcpy(challenge, payload + sizeof(uint16_t), SVX_AUTH_CHALLENGE_SIZE);
    return SVX_WIRE_OK;
}

svx_wire_status_t svx_auth_response_payload_encode(
    const char *callsign,
    const uint8_t digest[SVX_AUTH_DIGEST_SIZE],
    uint8_t *output,
    size_t output_capacity,
    size_t *output_size)
{
    if (callsign == NULL || digest == NULL || output == NULL ||
        output_size == NULL) {
        return SVX_WIRE_INVALID_ARGUMENT;
    }

    const size_t callsign_size = strlen(callsign);
    if (callsign_size == 0 || callsign_size > UINT16_MAX) {
        return SVX_WIRE_INVALID_ARGUMENT;
    }

    const size_t payload_size = 2 + callsign_size + 2 + SVX_AUTH_DIGEST_SIZE;
    if (output_capacity < payload_size) {
        return SVX_WIRE_BUFFER_TOO_SMALL;
    }

    write_u16_be((uint16_t)callsign_size, output);
    memcpy(output + 2, callsign, callsign_size);
    write_u16_be(SVX_AUTH_DIGEST_SIZE, output + 2 + callsign_size);
    memcpy(output + 4 + callsign_size, digest, SVX_AUTH_DIGEST_SIZE);
    *output_size = payload_size;
    return SVX_WIRE_OK;
}
