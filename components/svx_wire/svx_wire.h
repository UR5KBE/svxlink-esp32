#ifndef SVX_WIRE_H
#define SVX_WIRE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SVX_TCP_FRAME_PREFIX_SIZE 4U
#define SVX_TCP_MESSAGE_TYPE_SIZE 2U
#define SVX_UDP_V2_HEADER_SIZE 6U
#define SVX_AUTH_CHALLENGE_SIZE 20U
#define SVX_AUTH_DIGEST_SIZE 20U

typedef enum {
    SVX_WIRE_OK = 0,
    SVX_WIRE_INVALID_ARGUMENT,
    SVX_WIRE_INVALID_FRAME,
    SVX_WIRE_BUFFER_TOO_SMALL
} svx_wire_status_t;

typedef struct {
    uint16_t type;
    const uint8_t *payload;
    size_t payload_size;
} svx_tcp_message_t;

typedef struct {
    uint16_t type;
    uint16_t client_id;
    uint16_t sequence;
} svx_udp_v2_header_t;

/*
 * Encode/decode SvxReflector's 4-byte big-endian TCP frame length and
 * 16-bit message type. Payload ownership remains with the caller.
 */
svx_wire_status_t svx_tcp_frame_encode(
    uint16_t type,
    const uint8_t *payload,
    size_t payload_size,
    uint8_t *output,
    size_t output_capacity,
    size_t *output_size);

svx_wire_status_t svx_tcp_frame_decode(
    const uint8_t *frame,
    size_t frame_size,
    svx_tcp_message_t *message);

/* Encode/decode the protocol-v2 UDP header. */
svx_wire_status_t svx_udp_v2_header_encode(
    const svx_udp_v2_header_t *header,
    uint8_t *output,
    size_t output_capacity);

svx_wire_status_t svx_udp_v2_header_decode(
    const uint8_t *packet,
    size_t packet_size,
    svx_udp_v2_header_t *header,
    const uint8_t **payload,
    size_t *payload_size);

/* Protocol-v2 login payload helpers. Digest is HMAC-SHA1(password, challenge). */
svx_wire_status_t svx_auth_challenge_decode(
    const uint8_t *payload,
    size_t payload_size,
    uint8_t challenge[SVX_AUTH_CHALLENGE_SIZE]);

svx_wire_status_t svx_auth_response_payload_encode(
    const char *callsign,
    const uint8_t digest[SVX_AUTH_DIGEST_SIZE],
    uint8_t *output,
    size_t output_capacity,
    size_t *output_size);

#ifdef __cplusplus
}
#endif

#endif
