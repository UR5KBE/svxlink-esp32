#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "reflector_wire.h"

int main(void)
{
    const uint8_t control_body[] = { 0xAA, 0xBB, 0xCC };
    uint8_t tcp_wire[32] = {0};
    int tcp_len = reflector_wire_encode_tcp(tcp_wire, sizeof(tcp_wire),
                                            0x1234, control_body,
                                            sizeof(control_body));
    assert(tcp_len == 9);
    const uint8_t expected_tcp[] = {
        0x00, 0x00, 0x00, 0x05, 0x12, 0x34, 0xAA, 0xBB, 0xCC
    };
    assert(memcmp(tcp_wire, expected_tcp, sizeof(expected_tcp)) == 0);

    reflector_tcp_frame_t tcp_frame = {0};
    assert(reflector_wire_peek_tcp(tcp_wire, 3, 32, &tcp_frame) == 0);
    assert(reflector_wire_peek_tcp(tcp_wire, 8, 32, &tcp_frame) == 0);
    assert(reflector_wire_peek_tcp(tcp_wire, (size_t)tcp_len, 32,
                                   &tcp_frame) == 1);
    assert(tcp_frame.type == 0x1234);
    assert(tcp_frame.body_len == sizeof(control_body));
    assert(tcp_frame.frame_len == sizeof(expected_tcp));
    assert(memcmp(tcp_frame.body, control_body, sizeof(control_body)) == 0);
    tcp_wire[3] = 1;
    assert(reflector_wire_peek_tcp(tcp_wire, sizeof(expected_tcp), 32,
                                   &tcp_frame) == -EBADMSG);
    tcp_wire[3] = 5;
    assert(reflector_wire_peek_tcp(tcp_wire, sizeof(expected_tcp), 4,
                                   &tcp_frame) == -EBADMSG);
    assert(reflector_wire_encode_tcp(tcp_wire, 8, 0x1234, control_body,
                                     sizeof(control_body)) == -EMSGSIZE);

    const uint8_t opus[] = { 0xF8, 0xFF, 0xFE, 0x12 };
    uint8_t wire[32] = {0};
    int len = reflector_wire_encode_audio(wire, sizeof(wire), 0x1234,
                                          0xABCD, opus, sizeof(opus));
    assert(len == 12);
    const uint8_t expected[] = {
        0x00, 0x65, 0x12, 0x34, 0xAB, 0xCD, 0x00, 0x04,
        0xF8, 0xFF, 0xFE, 0x12
    };
    assert(memcmp(wire, expected, sizeof(expected)) == 0);

    reflector_udp_packet_t packet = {0};
    assert(reflector_wire_decode_udp(wire, (size_t)len, 0x1234, &packet) == 0);
    assert(packet.type == REFLECTOR_UDP_AUDIO);
    assert(packet.client_id == 0x1234);
    assert(packet.sequence == 0xABCD);
    assert(packet.payload_len == sizeof(opus));
    assert(memcmp(packet.payload, opus, sizeof(opus)) == 0);
    assert(reflector_wire_decode_udp(wire, (size_t)len, 0x4321, &packet) ==
           -ENOENT);
    assert(reflector_wire_decode_udp(wire, 11, 0x1234, &packet) == -EBADMSG);

    wire[7] = 3;
    assert(reflector_wire_decode_udp(wire, (size_t)len, 0x1234, &packet) ==
           -EBADMSG);
    assert(reflector_wire_encode_audio(wire, 11, 0x1234, 1, opus,
                                       sizeof(opus)) == -EMSGSIZE);
    assert(reflector_wire_encode_audio(wire, sizeof(wire), 0x1234, 1,
                                       opus, 0) == -EINVAL);

    len = reflector_wire_encode_control(wire, sizeof(wire),
                                        REFLECTOR_UDP_HEARTBEAT,
                                        0x1234, 0xABCD);
    assert(len == REFLECTOR_UDP_HEADER_SIZE);
    assert(reflector_wire_decode_udp(wire, (size_t)len, 0x1234, &packet) == 0);
    assert(packet.type == REFLECTOR_UDP_HEARTBEAT);
    assert(packet.payload == NULL && packet.payload_len == 0);
    assert(reflector_wire_decode_udp(wire, (size_t)len + 1,
                                     0x1234, &packet) == -EBADMSG);
    assert(reflector_wire_encode_control(wire, sizeof(wire), 99,
                                         0x1234, 0) == -EINVAL);

    puts("SvxReflector UDP wire tests passed");
    return 0;
}
