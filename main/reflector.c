/*
 * OpenSVX - SvxReflector protocol v2 client
 *
 * Public protocol facts (see docs/PROTOCOL.md):
 *   TCP: 4-byte big-endian length, then u16 message type + body.
 *   UDP: u16 type, u16 client_id, u16 sequence, then body.
 *   Auth: server sends a 20-byte challenge, client answers with
 *         HMAC-SHA1(auth_key, challenge).
 *
 * The implementation below is our own; it is not derived from SvxLink code.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "lwip/netdb.h"
#include "lwip/sockets.h"

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mbedtls/md.h"

#include "opensvx.h"
#include "reflector.h"
#include "settings.h"
#include "talkgroup.h"

static const char *TAG = OSVX_TAG;

/* TCP message types */
enum {
    MSG_HEARTBEAT        = 1,
    MSG_PROTO_VER        = 5,
    MSG_PROTO_DOWNGRADE  = 6,
    MSG_AUTH_CHALLENGE   = 10,
    MSG_AUTH_RESPONSE    = 11,
    MSG_AUTH_OK          = 12,
    MSG_ERROR            = 13,
    MSG_START_ENCRYPT    = 14,
    MSG_SERVER_INFO      = 100,
    MSG_NODE_LIST        = 101,
    MSG_NODE_JOINED      = 102,
    MSG_NODE_LEFT        = 103,
    MSG_TALKER_START     = 104,
    MSG_TALKER_STOP      = 105,
    MSG_SELECT_TG        = 106,
    MSG_TG_MONITOR       = 107,
    MSG_NODE_INFO_V2     = 111,
    MSG_TX_STATUS        = 113,
};

/* UDP message types */
enum {
    UDP_HEARTBEAT        = 1,
    UDP_AUDIO            = 101,
    UDP_FLUSH            = 102,
    UDP_ALL_FLUSHED      = 103,
};

#define PROTO_MAJOR        2
#define PROTO_MINOR        0

#define TCP_RX_MAX         8192
#define TCP_MSG_MAX        32768
#define UDP_RX_MAX         2048
#define UDP_TX_MAX         512
#define CONNECT_TIMEOUT_S  6
#define HEARTBEAT_MS       4000

typedef enum {
    ST_IDLE = 0,
    ST_CONNECTING,
    ST_PROTO,
    ST_AUTH,
    ST_READY,
} reflector_state_t;

static volatile bool     s_enabled;
static volatile reflector_state_t s_state;
static int               s_tcp_fd = -1;
static int               s_udp_fd = -1;
static SemaphoreHandle_t s_io_lock;
static SemaphoreHandle_t s_tg_lock;
static TaskHandle_t      s_task;
static struct sockaddr_in s_server;
static bool              s_have_server;
static uint16_t          s_client_id;
static bool              s_have_client_id;
static uint16_t          s_udp_seq;
static int               s_backoff_s = 2;
static int64_t           s_last_hb_ms;
static int64_t           s_connect_at_ms;
static int               s_errno;
static volatile bool     s_remote_tx;
static uint32_t          s_remote_tg;
static talkgroup_t       s_tg;

static reflector_status_t s_status;
static reflector_rx_cb_t  s_rx_cb;
static void              *s_rx_arg;

static uint8_t s_rxbuf[TCP_RX_MAX];
static size_t  s_rxlen;

static bool is_local_talker(const char *callsign)
{
    const char *local_callsign = settings_get()->callsign;
    return callsign != NULL && local_callsign[0] != '\0' &&
           strcasecmp(callsign, local_callsign) == 0;
}

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

void reflector_note_activity(void)
{
    talkgroup_activity(&s_tg, (uint32_t)now_ms());
}

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

static uint32_t rd32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static void wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static bool read_str(const uint8_t *buf, size_t len, size_t *off, char *out,
                     size_t out_len)
{
    if (*off + 2 > len) {
        return false;
    }
    uint16_t n = rd16(buf + *off);
    *off += 2;
    if (*off + n > len) {
        return false;
    }
    size_t copy = n < out_len - 1 ? n : out_len - 1;
    memcpy(out, buf + *off, copy);
    out[copy] = '\0';
    *off += n;
    return true;
}

static bool skip_vector(const uint8_t *buf, size_t len, size_t *off, size_t elem)
{
    if (*off + 2 > len) {
        return false;
    }
    uint16_t n = rd16(buf + *off);
    *off += 2;
    if (*off + (size_t)n * elem > len) {
        return false;
    }
    *off += (size_t)n * elem;
    return true;
}

/* ------------------------------------------------------------------ */
/* Sending                                                             */
/* ------------------------------------------------------------------ */

static int send_all(int fd, const uint8_t *data, size_t len)
{
    size_t done = 0;
    while (done < len) {
        int n = send(fd, data + done, len - done, 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -errno;
        }
        if (n == 0) {
            return -EIO;
        }
        done += (size_t)n;
    }
    return (int)done;
}

static int send_msg(uint16_t type, const uint8_t *body, size_t body_len)
{
    if (s_tcp_fd < 0) {
        return -ENOTCONN;
    }
    if (body_len + 2 > TCP_MSG_MAX) {
        return -EMSGSIZE;
    }

    static uint8_t frame[1024];
    uint32_t payload = (uint32_t)(body_len + 2);
    if (payload + 4 > sizeof(frame)) {
        return -EMSGSIZE;
    }

    int rc;
    if (xSemaphoreTake(s_io_lock, pdMS_TO_TICKS(1000)) != pdTRUE) {
        return -EBUSY;
    }
    if (s_tcp_fd < 0) {
        xSemaphoreGive(s_io_lock);
        return -ENOTCONN;
    }
    wr32(frame, payload);
    wr16(frame + 4, type);
    if (body_len > 0) {
        memcpy(frame + 6, body, body_len);
    }
    rc = send_all(s_tcp_fd, frame, payload + 4);
    xSemaphoreGive(s_io_lock);
    return rc;
}

static void send_proto_ver(void)
{
    uint8_t body[4];
    wr16(body, PROTO_MAJOR);
    wr16(body + 2, PROTO_MINOR);
    send_msg(MSG_PROTO_VER, body, sizeof(body));
}

static void send_auth_response(const uint8_t *challenge, size_t len)
{
    const osvx_config_t *cfg = settings_get();
    const char *key = cfg->auth_key;

    uint8_t digest[20];
    const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA1);
    if (md == NULL ||
        mbedtls_md_hmac(md, (const unsigned char *)key, strlen(key),
                        challenge, len, digest) != 0) {
        ESP_LOGE(TAG, "HMAC failed");
        return;
    }

    const char *cs = cfg->callsign;
    size_t cs_len = strlen(cs);
    uint8_t body[64];
    size_t off = 0;
    wr16(body + off, (uint16_t)cs_len);
    off += 2;
    memcpy(body + off, cs, cs_len);
    off += cs_len;
    wr16(body + off, sizeof(digest));
    off += 2;
    memcpy(body + off, digest, sizeof(digest));
    off += sizeof(digest);

    send_msg(MSG_AUTH_RESPONSE, body, off);
    ESP_LOGI(TAG, "auth response sent for %s", cs);
}

static void send_node_info(void)
{
    const osvx_config_t *cfg = settings_get();
    char json[192];
    snprintf(json, sizeof(json),
             "{\"callsign\":\"%s\",\"sw\":\"OpenSVX\",\"swVer\":\"%s\","
             "\"projVer\":\"%s\",\"qth\":\"%s\"}",
             cfg->callsign, OSVX_VERSION, OSVX_VERSION, cfg->qth);

    size_t n = strlen(json);
    uint8_t body[224];
    wr16(body, (uint16_t)n);
    memcpy(body + 2, json, n);
    send_msg(MSG_NODE_INFO_V2, body, n + 2);
}

static int send_select_tg(uint32_t tg, void *arg)
{
    (void)arg;
    uint8_t body[4];
    wr32(body, tg);
    return send_msg(MSG_SELECT_TG, body, sizeof(body));
}

static int send_tg_monitor(void)
{
    const osvx_config_t *cfg = settings_get();
    uint8_t body[2 + OSVX_MAX_MONITOR * 4];
    wr16(body, (uint16_t)cfg->monitor_count);
    size_t off = 2;
    for (int i = 0; i < cfg->monitor_count; i++) {
        wr32(body + off, cfg->monitor[i]);
        off += 4;
    }
    return send_msg(MSG_TG_MONITOR, body, off);
}

/* ------------------------------------------------------------------ */
/* UDP                                                                 */
/* ------------------------------------------------------------------ */

static int udp_send(const uint8_t *data, size_t len)
{
    if (s_udp_fd < 0 || !s_have_server) {
        return -ENOTCONN;
    }
    int rc;
    if (xSemaphoreTake(s_io_lock, pdMS_TO_TICKS(100)) != pdTRUE) {
        return -EBUSY;
    }
    if (s_udp_fd >= 0) {
        rc = sendto(s_udp_fd, data, len, 0,
                    (struct sockaddr *)&s_server, sizeof(s_server));
    } else {
        rc = -ENOTCONN;
    }
    xSemaphoreGive(s_io_lock);
    return rc;
}

static void udp_send_heartbeat(void)
{
    uint8_t pkt[6];
    wr16(pkt, UDP_HEARTBEAT);
    wr16(pkt + 2, s_client_id);
    wr16(pkt + 4, __atomic_fetch_add(&s_udp_seq, 1, __ATOMIC_RELAXED));
    udp_send(pkt, sizeof(pkt));
}

int reflector_send_audio(const uint8_t *opus, size_t len)
{
    if (opus == NULL || len == 0 || len + 8 > UDP_TX_MAX) {
        return -EINVAL;
    }
    if (!reflector_ready()) {
        return -ENOTCONN;
    }
    if (atomic_load(&s_tg.selected) == 0) {
        if (xSemaphoreTake(s_tg_lock, pdMS_TO_TICKS(1000)) != pdTRUE) {
            return -EBUSY;
        }
        int rc = talkgroup_local_start(&s_tg, settings_get()->tg,
                                       (uint32_t)now_ms(), send_select_tg, NULL);
        xSemaphoreGive(s_tg_lock);
        if (rc < 0) {
            return rc;
        }
    }
    uint8_t pkt[UDP_TX_MAX];
    wr16(pkt, UDP_AUDIO);
    wr16(pkt + 2, s_client_id);
    wr16(pkt + 4, __atomic_fetch_add(&s_udp_seq, 1, __ATOMIC_RELAXED));
    wr16(pkt + 6, (uint16_t)len);
    memcpy(pkt + 8, opus, len);
    int rc = udp_send(pkt, len + 8);
    if (rc >= 0) {
        reflector_note_activity();
    }
    return rc;
}

static int send_audio_control(uint16_t type)
{
    if (!reflector_ready()) {
        return -ENOTCONN;
    }
    uint8_t pkt[6];
    wr16(pkt, type);
    wr16(pkt + 2, s_client_id);
    wr16(pkt + 4, __atomic_fetch_add(&s_udp_seq, 1, __ATOMIC_RELAXED));
    return udp_send(pkt, sizeof(pkt));
}

int reflector_flush_audio(void)
{
    return send_audio_control(UDP_FLUSH);
}

int reflector_audio_flushed(void)
{
    return send_audio_control(UDP_ALL_FLUSHED);
}

/* ------------------------------------------------------------------ */
/* TCP message handling                                                */
/* ------------------------------------------------------------------ */

static void handle_frame(uint16_t type, const uint8_t *body, size_t len)
{
    size_t off = 0;

    switch (type) {
    case MSG_HEARTBEAT:
        send_msg(MSG_HEARTBEAT, NULL, 0);
        break;

    case MSG_PROTO_VER: {
        if (len >= 4) {
            ESP_LOGI(TAG, "server protocol %u.%u", rd16(body), rd16(body + 2));
        }
        break;
    }

    case MSG_PROTO_DOWNGRADE:
        if (len >= 4) {
            ESP_LOGW(TAG, "server asks for protocol %u.%u", rd16(body),
                     rd16(body + 2));
        }
        break;

    case MSG_AUTH_CHALLENGE: {
        if (s_state != ST_PROTO && s_state != ST_AUTH) {
            ESP_LOGW(TAG, "unexpected auth challenge");
            break;
        }
        if (!skip_vector(body, len, &off, 1)) {
            break;
        }
        /* skip_vector validated the size; re-read the challenge bytes. */
        if (len < 2) {
            break;
        }
        uint16_t n = rd16(body);
        if (n == 0 || n > len - 2) {
            break;
        }
        s_state = ST_AUTH;
        send_auth_response(body + 2, n);
        break;
    }

    case MSG_AUTH_OK:
        ESP_LOGI(TAG, "authenticated");
        s_state = ST_READY;
        s_backoff_s = 2;
        break;

    case MSG_ERROR: {
        char msg[96] = "";
        read_str(body, len, &off, msg, sizeof(msg));
        ESP_LOGE(TAG, "server error: %s", msg);
        s_errno = -EACCES;
        reflector_disconnect();
        break;
    }

    case MSG_SERVER_INFO: {
        if (len < 4) {
            break;
        }
        s_client_id = rd16(body + 2);
        s_have_client_id = true;
        off = 4;

        uint16_t n_nodes = 0;
        if (off + 2 <= len) {
            n_nodes = rd16(body + off);
            off += 2;
        }
        for (int i = 0; i < n_nodes && off + 2 <= len; i++) {
            char tmp[24];
            if (!read_str(body, len, &off, tmp, sizeof(tmp))) {
                break;
            }
        }

        uint16_t n_codecs = 0;
        if (off + 2 <= len) {
            n_codecs = rd16(body + off);
            off += 2;
        }
        for (int i = 0; i < n_codecs; i++) {
            char codec[24];
            if (!read_str(body, len, &off, codec, sizeof(codec))) {
                break;
            }
            ESP_LOGI(TAG, "codec: %s", codec);
        }

        s_status.nodes = n_nodes;
        s_status.client_id = s_client_id;
        ESP_LOGI(TAG, "server info: client_id=%u nodes=%u", s_client_id, n_nodes);

        /* The server enters the connected state right after sending
         * MsgServerInfo, so client-side informational messages are sent
         * from here, mirroring the reference client order. */
        send_node_info();
        {
            const osvx_config_t *cfg = settings_get();
            if (reflector_select_tg(cfg->tg) != ESP_OK) {
                ESP_LOGW(TAG, "failed to select initial talkgroup");
            }
            if (send_tg_monitor() < 0) {
                ESP_LOGW(TAG, "failed to send talkgroup monitor list");
            }
        }
        udp_send_heartbeat();
        break;
    }

    case MSG_NODE_LIST: {
        off = 0;
        if (len >= 2) {
            s_status.nodes = rd16(body);
        }
        break;
    }

    case MSG_NODE_JOINED: {
        char cs[24];
        if (read_str(body, len, &off, cs, sizeof(cs))) {
            s_status.nodes++;
            ESP_LOGI(TAG, "node joined: %s", cs);
        }
        break;
    }

    case MSG_NODE_LEFT: {
        char cs[24];
        if (read_str(body, len, &off, cs, sizeof(cs))) {
            if (s_status.nodes > 0) {
                s_status.nodes--;
            }
            ESP_LOGI(TAG, "node left: %s", cs);
        }
        break;
    }

    case MSG_TALKER_START: {
        if (len < 6) {
            break;
        }
        uint32_t tg = rd32(body);
        char callsign[sizeof(s_status.talker)];
        off = 4;
        if (!read_str(body, len, &off, callsign, sizeof(callsign))) {
            break;
        }
        if (!is_local_talker(callsign)) {
            if (xSemaphoreTake(s_tg_lock, pdMS_TO_TICKS(1000)) != pdTRUE) {
                ESP_LOGW(TAG, "cannot select monitored TG %u: lock busy", (unsigned)tg);
                break;
            }
            int rc = talkgroup_remote_start(&s_tg, tg, (uint32_t)now_ms(),
                                            send_select_tg, NULL);
            xSemaphoreGive(s_tg_lock);
            if (rc < 0) {
                ESP_LOGW(TAG, "failed to select monitored TG %u", (unsigned)tg);
                break;
            }
            if (rc == 0) {
                break;
            }
            s_remote_tg = tg;
            s_remote_tx = true;
            s_status.remote_tx = true;
        } else if (tg != atomic_load(&s_tg.selected)) {
            break;
        }
        snprintf(s_status.talker, sizeof(s_status.talker), "%s", callsign);
        ESP_LOGI(TAG, "talker start TG %u: %s", (unsigned)tg, s_status.talker);
        break;
    }

    case MSG_TALKER_STOP: {
        if (len < 6) {
            break;
        }
        uint32_t tg = rd32(body);
        char callsign[sizeof(s_status.talker)];
        off = 4;
        if (!read_str(body, len, &off, callsign, sizeof(callsign))) {
            break;
        }
        if (s_remote_tx && tg == s_remote_tg &&
            strcasecmp(callsign, s_status.talker) == 0) {
            s_remote_tx = false;
            s_status.remote_tx = false;
            s_remote_tg = 0;
            s_status.talker[0] = '\0';
            reflector_note_activity();
        } else if (is_local_talker(callsign) &&
                   strcasecmp(callsign, s_status.talker) == 0) {
            s_status.talker[0] = '\0';
            reflector_note_activity();
        }
        ESP_LOGI(TAG, "talker stop TG %u: %s", (unsigned)tg, callsign);
        break;
    }

    case MSG_START_ENCRYPT:
        ESP_LOGE(TAG, "server requires TCP encryption (not supported yet)");
        s_errno = -EPROTONOSUPPORT;
        reflector_disconnect();
        break;

    default:
        ESP_LOGD(TAG, "unhandled TCP message type %u (%u bytes)", type,
                 (unsigned)len);
        break;
    }
}

static bool process_rx(void)
{
    while (s_rxlen >= 4) {
        uint32_t flen = rd32(s_rxbuf);
        if (flen < 2 || flen > TCP_MSG_MAX) {
            ESP_LOGE(TAG, "bad frame length %u", (unsigned)flen);
            return false;
        }
        if (s_rxlen < flen + 4) {
            return true;
        }
        uint16_t type = rd16(s_rxbuf + 4);
        handle_frame(type, s_rxbuf + 6, flen - 2);
        if (s_state == ST_IDLE) {
            return true;
        }
        memmove(s_rxbuf, s_rxbuf + 4 + flen, s_rxlen - 4 - flen);
        s_rxlen -= 4 + flen;
    }
    return true;
}

static void handle_udp(const uint8_t *pkt, size_t len)
{
    if (len < 6) {
        return;
    }
    uint16_t type = rd16(pkt);
    uint16_t cid = rd16(pkt + 2);

    if (cid != 0 && s_have_client_id && cid != s_client_id) {
        return;
    }

    switch (type) {
    case UDP_AUDIO: {
        if (len < 8) {
            break;
        }
        uint16_t n = rd16(pkt + 6);
        if (8 + n > len) {
            break;
        }
        reflector_note_activity();
        if (s_rx_cb) {
            s_rx_cb(pkt + 8, n, s_rx_arg);
        }
        break;
    }
    case UDP_FLUSH:
        if (s_rx_cb) {
            s_rx_cb(NULL, 0, s_rx_arg);
        }
        break;
    case UDP_HEARTBEAT:
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Connection lifecycle                                                */
/* ------------------------------------------------------------------ */

void reflector_disconnect(void)
{
    if (xSemaphoreTake(s_io_lock, pdMS_TO_TICKS(200)) == pdTRUE) {
        if (s_tcp_fd >= 0) {
            close(s_tcp_fd);
            s_tcp_fd = -1;
        }
        if (s_udp_fd >= 0) {
            close(s_udp_fd);
            s_udp_fd = -1;
        }
        xSemaphoreGive(s_io_lock);
    }
    s_state = ST_IDLE;
    s_rxlen = 0;
    s_have_client_id = false;
    s_status.connected = false;
    s_status.authenticated = false;
    s_status.remote_tx = false;
    s_remote_tx = false;
    s_remote_tg = 0;
    s_status.talker[0] = '\0';
    s_connect_at_ms = now_ms() + (int64_t)s_backoff_s * 1000;
    if (s_backoff_s < 30) {
        s_backoff_s *= 2;
    }
    ESP_LOGW(TAG, "disconnected, retry in %d s", s_backoff_s);
}

static bool resolve_server(void)
{
    const osvx_config_t *cfg = settings_get();
    if (cfg->server[0] == '\0') {
        return false;
    }

    struct addrinfo hints = {0};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = NULL;
    char port[8];
    snprintf(port, sizeof(port), "%u", cfg->port);

    int rc = getaddrinfo(cfg->server, port, &hints, &res);
    if (rc != 0 || res == NULL) {
        ESP_LOGW(TAG, "cannot resolve %s: %d", cfg->server, rc);
        return false;
    }
    memcpy(&s_server, res->ai_addr, sizeof(struct sockaddr_in));
    s_have_server = true;
    freeaddrinfo(res);
    return true;
}

static void close_udp(void)
{
    if (xSemaphoreTake(s_io_lock, pdMS_TO_TICKS(200)) == pdTRUE) {
        if (s_udp_fd >= 0) {
            close(s_udp_fd);
            s_udp_fd = -1;
        }
        xSemaphoreGive(s_io_lock);
    }
}

static bool open_udp(void)
{
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) {
        return false;
    }
    struct sockaddr_in local = {0};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    local.sin_port = 0;
    if (bind(fd, (struct sockaddr *)&local, sizeof(local)) < 0) {
        close(fd);
        return false;
    }
    if (xSemaphoreTake(s_io_lock, pdMS_TO_TICKS(200)) == pdTRUE) {
        s_udp_fd = fd;
        xSemaphoreGive(s_io_lock);
    } else {
        close(fd);
        return false;
    }
    s_udp_seq = (uint16_t)(esp_random() & 0xFFFF);
    return true;
}

static bool open_tcp(void)
{
    if (!s_have_server && !resolve_server()) {
        return false;
    }

    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) {
        return false;
    }

    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    struct timeval tv = { .tv_sec = 5, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    int rc = connect(fd, (struct sockaddr *)&s_server, sizeof(s_server));
    if (rc < 0 && errno != EINPROGRESS) {
        close(fd);
        return false;
    }
    if (rc < 0) {
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(fd, &wfds);
        struct timeval to = { .tv_sec = CONNECT_TIMEOUT_S, .tv_usec = 0 };
        rc = select(fd + 1, NULL, &wfds, NULL, &to);
        if (rc <= 0) {
            close(fd);
            return false;
        }
        int err = 0;
        socklen_t elen = sizeof(err);
        getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &elen);
        if (err != 0) {
            close(fd);
            return false;
        }
    }

    s_tcp_fd = fd;
    /* Back to blocking mode: select() gates all reads. */
    fcntl(fd, F_SETFL, flags);
    return true;
}

static void start_connection(void)
{
    s_status.connected = false;
    s_status.authenticated = false;
    s_status.last_error = 0;
    s_rxlen = 0;

    if (!resolve_server()) {
        s_connect_at_ms = now_ms() + 10000;
        return;
    }
    if (!open_udp()) {
        ESP_LOGW(TAG, "cannot open UDP socket");
    }
    if (!open_tcp()) {
        ESP_LOGW(TAG, "cannot connect to %s:%u", settings_get()->server,
                 settings_get()->port);
        close_udp();
        s_connect_at_ms = now_ms() + (int64_t)s_backoff_s * 1000;
        if (s_backoff_s < 30) {
            s_backoff_s *= 2;
        }
        return;
    }

    s_state = ST_PROTO;
    s_status.connected = true;
    s_last_hb_ms = now_ms();
    ESP_LOGI(TAG, "TCP connected, sending protocol version");
    send_proto_ver();
}

/* ------------------------------------------------------------------ */
/* Task                                                                */
/* ------------------------------------------------------------------ */

static void reflector_task(void *arg)
{
    (void)arg;
    uint8_t udp_buf[UDP_RX_MAX];

    for (;;) {
        if (!s_enabled) {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }

        if (s_state == ST_IDLE) {
            if (now_ms() >= s_connect_at_ms) {
                start_connection();
            } else {
                vTaskDelay(pdMS_TO_TICKS(200));
            }
            continue;
        }

        fd_set rfds;
        FD_ZERO(&rfds);
        int maxfd = -1;
        if (s_tcp_fd >= 0) {
            FD_SET(s_tcp_fd, &rfds);
            maxfd = s_tcp_fd;
        }
        if (s_udp_fd >= 0) {
            FD_SET(s_udp_fd, &rfds);
            if (s_udp_fd > maxfd) {
                maxfd = s_udp_fd;
            }
        }

        struct timeval to = { .tv_sec = 0, .tv_usec = 100000 };
        int rc = select(maxfd + 1, &rfds, NULL, NULL, &to);
        if (rc < 0) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        if (s_udp_fd >= 0 && FD_ISSET(s_udp_fd, &rfds)) {
            struct sockaddr_in from;
            socklen_t flen = sizeof(from);
            int n = recvfrom(s_udp_fd, udp_buf, sizeof(udp_buf), 0,
                             (struct sockaddr *)&from, &flen);
            if (n > 0) {
                handle_udp(udp_buf, (size_t)n);
            }
        }

        if (s_tcp_fd >= 0 && FD_ISSET(s_tcp_fd, &rfds)) {
            int space = (int)sizeof(s_rxbuf) - (int)s_rxlen;
            int n = 0;
            if (space > 0) {
                n = recv(s_tcp_fd, s_rxbuf + s_rxlen, space, 0);
            }
            if (n > 0) {
                s_rxlen += (size_t)n;
                if (!process_rx()) {
                    s_errno = -EBADMSG;
                    reflector_disconnect();
                }
            } else if (n == 0) {
                ESP_LOGW(TAG, "server closed connection");
                reflector_disconnect();
            } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                ESP_LOGW(TAG, "recv error %d", errno);
                reflector_disconnect();
            }
        }

        if (s_state != ST_IDLE && now_ms() - s_last_hb_ms >= HEARTBEAT_MS) {
            s_last_hb_ms = now_ms();
            udp_send_heartbeat();
            send_msg(MSG_HEARTBEAT, NULL, 0);
        }

        if (s_state == ST_READY && atomic_load(&s_tg.selected) != 0 &&
            xSemaphoreTake(s_tg_lock, pdMS_TO_TICKS(20)) == pdTRUE) {
            int result = talkgroup_timeout(&s_tg, (uint32_t)now_ms(),
                                           send_select_tg, NULL);
            xSemaphoreGive(s_tg_lock);
            if (result > 0) {
                s_remote_tx = false;
                s_status.remote_tx = false;
                s_remote_tg = 0;
                s_status.talker[0] = '\0';
                ESP_LOGI(TAG, "idle for 60 seconds; switched to TG 0 monitoring");
            } else if (result < 0) {
                ESP_LOGW(TAG, "failed to switch to TG 0; will retry");
            }
        }

        s_status.authenticated = (s_state == ST_READY);
        s_status.client_id = s_client_id;
        s_status.last_error = s_errno;
        snprintf(s_status.state, sizeof(s_status.state), "%s",
                 s_state == ST_READY ? "ready" :
                 s_state == ST_AUTH ? "auth" :
                 s_state == ST_PROTO ? "proto" :
                 s_state == ST_CONNECTING ? "connecting" : "idle");
    }
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

esp_err_t reflector_init(void)
{
    if (s_io_lock == NULL) {
        s_io_lock = xSemaphoreCreateMutex();
        if (s_io_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    if (s_tg_lock == NULL) {
        s_tg_lock = xSemaphoreCreateMutex();
        if (s_tg_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    if (s_task == NULL) {
        BaseType_t ok = xTaskCreate(reflector_task, "reflector", 7168, NULL, 6,
                                    &s_task);
        if (ok != pdPASS) {
            return ESP_ERR_NO_MEM;
        }
    }
    s_status.state[0] = '\0';
    return ESP_OK;
}

esp_err_t reflector_connect(void)
{
    s_enabled = true;
    s_state = ST_IDLE;
    s_connect_at_ms = 0;
    s_backoff_s = 2;
    return ESP_OK;
}

esp_err_t reflector_restart(void)
{
    reflector_disconnect();
    s_enabled = true;
    s_connect_at_ms = 0;
    s_backoff_s = 2;
    return ESP_OK;
}

esp_err_t reflector_select_tg(uint32_t tg)
{
    if (s_state == ST_READY) {
        if (xSemaphoreTake(s_tg_lock, pdMS_TO_TICKS(1000)) != pdTRUE) {
            return ESP_ERR_TIMEOUT;
        }
        int rc = talkgroup_select(&s_tg, tg, (uint32_t)now_ms(),
                                  send_select_tg, NULL);
        xSemaphoreGive(s_tg_lock);
        if (rc < 0) {
            return ESP_FAIL;
        }
    }
    return ESP_OK;
}

esp_err_t reflector_set_monitor(const uint32_t *tgs, int count)
{
    (void)tgs;
    (void)count;
    if (s_state == ST_READY) {
        return send_tg_monitor() < 0 ? ESP_FAIL : ESP_OK;
    }
    return ESP_OK;
}

void reflector_get_status(reflector_status_t *st)
{
    if (st == NULL) {
        return;
    }
    *st = s_status;
    st->tg = atomic_load(&s_tg.selected);
}

bool reflector_ready(void)
{
    return s_state == ST_READY && s_have_client_id && s_udp_fd >= 0;
}

bool reflector_remote_tx(void)
{
    return s_remote_tx;
}

void reflector_set_rx_cb(reflector_rx_cb_t cb, void *arg)
{
    s_rx_cb = cb;
    s_rx_arg = arg;
}
