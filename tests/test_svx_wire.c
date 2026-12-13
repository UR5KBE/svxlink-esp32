#include "svx_wire.h"

#include <assert.h>
#include <stdint.h>
#include <string.h>

static void test_tcp_frame_round_trip(void)
{
    const uint8_t payload[] = {0x00, 0x02, 0x00, 0x00};
    uint8_t frame[32];
    size_t frame_size = 0;
    svx_tcp_message_t decoded;

    assert(svx_tcp_frame_encode(
               5, payload, sizeof(payload), frame, sizeof(frame),
               &frame_size) == SVX_WIRE_OK);
    assert(frame_size == 10);
    assert(memcmp(frame, (uint8_t[]){0x00, 0x00, 0x00, 0x06,
                                     0x00, 0x05, 0x00, 0x02,
                                     0x00, 0x00}, 10) == 0);

    assert(svx_tcp_frame_decode(frame, frame_size, &decoded) == SVX_WIRE_OK);
    assert(decoded.type == 5);
    assert(decoded.payload_size == sizeof(payload));
    assert(memcmp(decoded.payload, payload, sizeof(payload)) == 0);
}

static void test_tcp_frame_rejects_bad_length(void)
{
    const uint8_t malformed[] = {0x00, 0x00, 0x00, 0x05, 0x00, 0x05};
    svx_tcp_message_t decoded;
    uint8_t output[16];
    size_t output_size = 0;

    assert(svx_tcp_frame_decode(
               malformed, sizeof(malformed), &decoded) ==
           SVX_WIRE_INVALID_FRAME);
    assert(svx_tcp_frame_encode(
               5, output, SIZE_MAX, output, sizeof(output),
               &output_size) == SVX_WIRE_INVALID_ARGUMENT);
}

static void test_udp_v2_header_round_trip(void)
{
    const svx_udp_v2_header_t header = {
        .type = 101,
        .client_id = 0x1234,
        .sequence = 0x5678
    };
    const uint8_t expected[] = {0x00, 0x65, 0x12, 0x34, 0x56, 0x78};
    uint8_t packet[SVX_UDP_V2_HEADER_SIZE];
    svx_udp_v2_header_t decoded;
    const uint8_t *payload = NULL;
    size_t payload_size = 0;

    assert(svx_udp_v2_header_encode(
               &header, packet, sizeof(packet)) == SVX_WIRE_OK);
    assert(memcmp(packet, expected, sizeof(expected)) == 0);
    assert(svx_udp_v2_header_decode(
               packet, sizeof(packet), &decoded, &payload,
               &payload_size) == SVX_WIRE_OK);
    assert(decoded.type == header.type);
    assert(decoded.client_id == header.client_id);
    assert(decoded.sequence == header.sequence);
    assert(payload_size == 0);
    assert(payload == packet + sizeof(packet));
}

static void test_auth_payloads(void)
{
    const uint8_t challenge_payload[] = {
        0x00, 0x14,
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09,
        0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x12, 0x13
    };
    const uint8_t digest[SVX_AUTH_DIGEST_SIZE] = {
        0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29,
        0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f, 0x30, 0x31, 0x32, 0x33
    };
    uint8_t challenge[SVX_AUTH_CHALLENGE_SIZE];
    uint8_t response[64];
    size_t response_size = 0;

    assert(svx_auth_challenge_decode(
               challenge_payload, sizeof(challenge_payload), challenge) ==
           SVX_WIRE_OK);
    assert(memcmp(challenge, challenge_payload + 2, sizeof(challenge)) == 0);

    assert(svx_auth_response_payload_encode(
               "N0CALL", digest, response, sizeof(response),
               &response_size) == SVX_WIRE_OK);
    assert(response_size == 30);
    assert(memcmp(response, (uint8_t[]){0x00, 0x06, 'N', '0', 'C', 'A', 'L', 'L',
                                        0x00, 0x14}, 10) == 0);
    assert(memcmp(response + 10, digest, sizeof(digest)) == 0);
}

int main(void)
{
    test_tcp_frame_round_trip();
    test_tcp_frame_rejects_bad_length();
    test_udp_v2_header_round_trip();
    test_auth_payloads();
    return 0;
}
