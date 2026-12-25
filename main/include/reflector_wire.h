/*
 * OpenSVX - SvxReflector UDP wire format
 *
 * This module is independent of ESP-IDF so packet handling can be tested
 * on the host. It implements the public protocol format independently.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

enum {
    REFLECTOR_UDP_HEARTBEAT = 1,
    REFLECTOR_UDP_AUDIO = 101,
    REFLECTOR_UDP_FLUSH = 102,
    REFLECTOR_UDP_ALL_FLUSHED = 103,
};

#define REFLECTOR_UDP_HEADER_SIZE 6
#define REFLECTOR_UDP_AUDIO_HEADER_SIZE 8

typedef struct {
    uint16_t type;
    uint16_t client_id;
    uint16_t sequence;
    const uint8_t *payload;
    size_t payload_len;
} reflector_udp_packet_t;

typedef struct {
    uint16_t type;
    const uint8_t *body;
    size_t body_len;
    size_t frame_len;
} reflector_tcp_frame_t;

int reflector_wire_encode_tcp(uint8_t *out, size_t out_capacity,
                              uint16_t type, const uint8_t *body,
                              size_t body_len);
int reflector_wire_peek_tcp(const uint8_t *data, size_t buffered_len,
                            size_t max_payload_len,
                            reflector_tcp_frame_t *frame);
int reflector_wire_encode_audio(uint8_t *out, size_t out_capacity,
                                uint16_t client_id, uint16_t sequence,
                                const uint8_t *opus, size_t opus_len);
int reflector_wire_encode_control(uint8_t *out, size_t out_capacity,
                                  uint16_t type, uint16_t client_id,
                                  uint16_t sequence);
int reflector_wire_decode_udp(const uint8_t *data, size_t len,
                              uint16_t expected_client_id,
                              reflector_udp_packet_t *packet);
