#include "svx_reflector.h"

#include <arpa/inet.h>
#include <lwip/sockets.h>
#include <lwip/netdb.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/md.h"
#include "esp_log.h"

#include "svx_wire.h"
#include "svx_radio.h"

#define TCP_TYPE_PROTO_VER 5
#define TCP_TYPE_AUTH_CHALLENGE 10
#define TCP_TYPE_AUTH_RESPONSE 11
#define TCP_TYPE_AUTH_OK 12
#define TCP_TYPE_ERROR 13
#define TCP_TYPE_SERVER_INFO 100
#define TCP_TYPE_TALKER_START 104
#define TCP_TYPE_TALKER_STOP 105
#define TCP_TYPE_SELECT_TG 106
#define TCP_TYPE_NODE_INFO 111
#define UDP_TYPE_HEARTBEAT 1
#define UDP_TYPE_AUDIO 101
#define UDP_TYPE_FLUSH 102

static const char *TAG = "svx_reflector";
static bool authenticated;
static uint16_t client_id;
static uint16_t udp_sequence;
static int udp_socket = -1;
static struct sockaddr_in reflector_udp_addr;
static svx_opus_rx_cb_t audio_rx_cb;
static svx_reflector_config_t node_config;
static bool send_udp_audio_or_type(int type, const uint8_t *payload,
                                   size_t payload_size);

static void udp_listener_task(void *arg)
{
    (void)arg;
    uint8_t packet[1500];
    uint32_t heartbeat_ms = 0;
    for (;;) {
        if (udp_socket < 0) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        struct timeval timeout = {.tv_sec = 0, .tv_usec = 10000};
        setsockopt(udp_socket, SOL_SOCKET, SO_RCVTIMEO,
                   &timeout, sizeof(timeout));
        if (heartbeat_ms >= 30000) {
            if (authenticated) {
                send_udp_audio_or_type(UDP_TYPE_HEARTBEAT, NULL, 0);
            }
            heartbeat_ms = 0;
        }
        int socket_copy = udp_socket;
        ssize_t length = recvfrom(socket_copy, packet, sizeof(packet), 0,
                                  NULL, NULL);
        if (length <= 0) {
            vTaskDelay(pdMS_TO_TICKS(10));
            heartbeat_ms += 10;
            continue;
        }
        svx_udp_v2_header_t header;
        const uint8_t *payload = NULL;
        size_t payload_size = 0;
        if (svx_udp_v2_header_decode(packet, (size_t)length, &header,
                                      &payload, &payload_size) ==
            SVX_WIRE_OK &&
            header.type == UDP_TYPE_AUDIO &&
            header.client_id != client_id &&
            audio_rx_cb != NULL) {
            audio_rx_cb(payload, payload_size);
        }
    }
}

static bool hmac_sha1(const char *password,
                      const uint8_t challenge[20],
                      uint8_t digest[20])
{
    const mbedtls_md_info_t *md =
        mbedtls_md_info_from_type(MBEDTLS_MD_SHA1);
    return md != NULL &&
           mbedtls_md_hmac(md, (const uint8_t *)password,
                           strlen(password), challenge, 20, digest) == 0;
}

static bool tcp_send(int socket, uint16_t type,
                     const uint8_t *payload, size_t payload_size)
{
    uint8_t frame[4096];
    size_t frame_size = 0;
    if (svx_tcp_frame_encode(type, payload, payload_size,
                             frame, sizeof(frame), &frame_size) != SVX_WIRE_OK) {
        return false;
    }
    return send(socket, frame, frame_size, 0) == (int)frame_size;
}

static bool recv_exact(int socket, uint8_t *buffer, size_t size)
{
    size_t received = 0;
    while (received < size) {
        int result = recv(socket, buffer + received, size - received, 0);
        if (result <= 0) {
            return false;
        }
        received += (size_t)result;
    }
    return true;
}

static bool send_udp_audio_or_type(int type, const uint8_t *payload,
                                   size_t payload_size)
{
    if (udp_socket < 0) {
        return false;
    }

    uint8_t packet[1500];
    if (payload_size > sizeof(packet) - SVX_UDP_V2_HEADER_SIZE) {
        return false;
    }

    svx_udp_v2_header_t header = {
        .type = (uint16_t)type,
        .client_id = client_id,
        .sequence = udp_sequence++
    };
    if (svx_udp_v2_header_encode(&header, packet, sizeof(packet)) != SVX_WIRE_OK) {
        return false;
    }
    if (payload_size != 0) {
        memcpy(packet + SVX_UDP_V2_HEADER_SIZE, payload, payload_size);
    }

    return sendto(udp_socket, packet, SVX_UDP_V2_HEADER_SIZE + payload_size, 0,
                  (struct sockaddr *)&reflector_udp_addr,
                  sizeof(reflector_udp_addr)) ==
           (int)(SVX_UDP_V2_HEADER_SIZE + payload_size);
}

void svx_reflector_send_audio(const uint8_t *opus, size_t size)
{
    if (authenticated) {
        send_udp_audio_or_type(UDP_TYPE_AUDIO, opus, size);
    }
}

static void handle_tcp_message(int tcp_socket, const svx_tcp_message_t *message)
{
    switch (message->type) {
        case TCP_TYPE_AUTH_CHALLENGE: {
            uint8_t challenge[20];
            if (svx_auth_challenge_decode(message->payload, message->payload_size,
                                          challenge) != SVX_WIRE_OK) {
                break;
            }
            uint8_t digest[20];
            if (!hmac_sha1(node_config.password, challenge, digest)) {
                break;
            }
            uint8_t payload[256];
            size_t payload_size = 0;
            if (svx_auth_response_payload_encode(
                    node_config.callsign, digest, payload, sizeof(payload),
                    &payload_size) == SVX_WIRE_OK) {
                tcp_send(tcp_socket, TCP_TYPE_AUTH_RESPONSE,
                         payload, payload_size);
            }
            break;
        }
        case TCP_TYPE_AUTH_OK:
            authenticated = true;
            ESP_LOGI(TAG, "Login successful");
            {
                uint8_t tg_payload[4] = {
                    (uint8_t)(node_config.talk_group >> 24),
                    (uint8_t)(node_config.talk_group >> 16),
                    (uint8_t)(node_config.talk_group >> 8),
                    (uint8_t)node_config.talk_group
                };
                tcp_send(tcp_socket, TCP_TYPE_SELECT_TG,
                         tg_payload, sizeof(tg_payload));

                static const char node_json[] =
                    "{\"qth\":[\"ESP32 SA818\"]}";
                uint8_t node_payload[
                    sizeof(node_json) + 2];
                size_t node_payload_size =
                    sizeof(node_json) - 1 + 2;
                node_payload[0] =
                    (uint8_t)((sizeof(node_json) - 1) >> 8);
                node_payload[1] =
                    (uint8_t)(sizeof(node_json) - 1);
                memcpy(node_payload + 2, node_json,
                       sizeof(node_json) - 1);
                tcp_send(tcp_socket, TCP_TYPE_NODE_INFO,
                         node_payload, node_payload_size);
            }
            break;
        case TCP_TYPE_SERVER_INFO:
            if (message->payload_size >= 6) {
                client_id = (uint16_t)((message->payload[2] << 8) |
                                       message->payload[3]);
                ESP_LOGI(TAG, "Authenticated client ID: %u", client_id);
            }
            break;
        case TCP_TYPE_TALKER_START:
            ESP_LOGI(TAG, "Reflector talker started");
            svx_radio_set_ptt(true);
            break;
        case TCP_TYPE_TALKER_STOP:
            ESP_LOGI(TAG, "Reflector talker stopped");
            svx_radio_set_ptt(false);
            break;
        case TCP_TYPE_ERROR:
            ESP_LOGE(TAG, "Reflector protocol error");
            authenticated = false;
            break;
        default:
            break;
    }
}

static void reflector_task(void *arg)
{
    (void)arg;
    for (;;) {
        struct addrinfo hints;
        struct addrinfo *resolved = NULL;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;

        char port_text[8];
        snprintf(port_text, sizeof(port_text), "%u", node_config.port);
        if (getaddrinfo(node_config.host, port_text, &hints, &resolved) != 0 ||
            resolved == NULL) {
            ESP_LOGW(TAG, "Cannot resolve %s", node_config.host);
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }

        int tcp_socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (tcp_socket < 0) {
            freeaddrinfo(resolved);
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }

        if (connect(tcp_socket, resolved->ai_addr, resolved->ai_addrlen) != 0) {
            ESP_LOGW(TAG, "Reflector TCP connection failed");
            close(tcp_socket);
            freeaddrinfo(resolved);
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }
        struct sockaddr_in *resolved_ipv4 =
            (struct sockaddr_in *)resolved->ai_addr;
        udp_socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        memset(&reflector_udp_addr, 0, sizeof(reflector_udp_addr));
        reflector_udp_addr.sin_family = AF_INET;
        reflector_udp_addr.sin_port = htons(node_config.port);
        reflector_udp_addr.sin_addr = resolved_ipv4->sin_addr;
        freeaddrinfo(resolved);

        authenticated = false;
        client_id = 0;
        udp_sequence = 0;

        uint8_t proto_payload[4] = {0, 2, 0, 0};
        tcp_send(tcp_socket, TCP_TYPE_PROTO_VER, proto_payload,
                 sizeof(proto_payload));

        uint8_t prefix[4];
        while (recv_exact(tcp_socket, prefix, sizeof(prefix))) {
            uint32_t frame_size =
                ((uint32_t)prefix[0] << 24) |
                ((uint32_t)prefix[1] << 16) |
                ((uint32_t)prefix[2] << 8) |
                (uint32_t)prefix[3];
            if (frame_size < 2 || frame_size > 32768) {
                break;
            }
            uint8_t *frame = calloc(1, 4 + frame_size);
            if (frame == NULL) {
                break;
            }
            memcpy(frame, prefix, 4);
            if (!recv_exact(tcp_socket, frame + 4, frame_size)) {
                free(frame);
                break;
            }
            svx_tcp_message_t message;
            if (svx_tcp_frame_decode(frame, 4 + frame_size, &message) ==
                SVX_WIRE_OK) {
                handle_tcp_message(tcp_socket, &message);
            }
            free(frame);
        }

        authenticated = false;
        if (udp_socket >= 0) {
            close(udp_socket);
            udp_socket = -1;
        }
        close(tcp_socket);
        vTaskDelay(pdMS_TO_TICKS(3000));
    }
}

void svx_reflector_start(const svx_reflector_config_t *config,
                         svx_opus_rx_cb_t opus_rx)
{
    memcpy(&node_config, config, sizeof(node_config));
    audio_rx_cb = opus_rx;
    authenticated = false;
    xTaskCreate(udp_listener_task, "reflector_udp", 4096,
                NULL, 5, NULL);
    xTaskCreate(reflector_task, "reflector", 6144,
                NULL, 5, NULL);
}

bool svx_reflector_is_authenticated(void)
{
    return authenticated;
}
