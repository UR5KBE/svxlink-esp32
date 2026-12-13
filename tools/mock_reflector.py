#!/usr/bin/env python3
"""Minimal SvxReflector v2 mock server for OpenSVX development.

It implements just enough of the TCP control protocol and UDP framing to bring
up and debug a client without a real reflector:

  * protocol version negotiation (v2 only)
  * HMAC-SHA1 challenge/response authentication
  * server info, node list, talker start/stop
  * select/monitor talkgroup logging
  * TCP and UDP heartbeats, UDP audio header logging

Usage:
    ./mock_reflector.py --key secret --port 5300

Then point the device at this host with ``server <ip>`` and ``authkey secret``.
This tool is for development only; it is not a real reflector.
"""
import argparse
import hashlib
import hmac
import json
import os
import random
import socket
import struct
import threading
import time

# TCP message types
MSG_HEARTBEAT = 1
MSG_PROTO_VER = 5
MSG_PROTO_VER_DOWNGRADE = 6
MSG_AUTH_CHALLENGE = 10
MSG_AUTH_RESPONSE = 11
MSG_AUTH_OK = 12
MSG_SERVER_INFO = 100
MSG_NODE_LIST = 101
MSG_TALKER_START = 104
MSG_TALKER_STOP = 105
MSG_SELECT_TG = 106
MSG_TG_MONITOR = 107
MSG_NODE_INFO_V2 = 111

# UDP message types
UDP_HEARTBEAT = 1
UDP_AUDIO = 101


def log(*args):
    print(time.strftime("%H:%M:%S"), *args, flush=True)


def pack_str(text):
    data = text.encode("utf-8")
    return struct.pack(">H", len(data)) + data


def pack_strs(items):
    out = struct.pack(">H", len(items))
    for item in items:
        out += pack_str(item)
    return out


def unpack_str(body, off):
    (length,) = struct.unpack_from(">H", body, off)
    off += 2
    return body[off:off + length].decode("utf-8", "replace"), off + length


def send_frame(sock, msg_type, body=b""):
    payload = struct.pack(">H", msg_type) + body
    sock.sendall(struct.pack(">I", len(payload)) + payload)


def recv_exact(sock, count):
    buf = b""
    while len(buf) < count:
        chunk = sock.recv(count - len(buf))
        if not chunk:
            raise ConnectionError("closed")
        buf += chunk
    return buf


def recv_frame(sock):
    (length,) = struct.unpack(">I", recv_exact(sock, 4))
    payload = recv_exact(sock, length)
    (msg_type,) = struct.unpack_from(">H", payload)
    return msg_type, payload[2:]


class MockReflector:
    def __init__(self, args):
        self.args = args
        self.client_id = args.client_id
        self.seq = 0
        self.tcp_clients = []
        self.lock = threading.Lock()

    # -- UDP ----------------------------------------------------------
    def udp_loop(self):
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        sock.bind(("0.0.0.0", self.args.port))
        sock.settimeout(1.0)
        log(f"UDP listening on {self.args.port}")
        seen = 0
        while True:
            try:
                data, addr = sock.recvfrom(2048)
            except socket.timeout:
                continue
            except OSError:
                return
            if len(data) < 6:
                continue
            msg_type, client_id, seq = struct.unpack_from(">HHH", data)
            if msg_type == UDP_AUDIO:
                if seen % 100 == 0:
                    log(f"UDP audio from {addr} cid={client_id} seq={seq} "
                        f"len={len(data) - 6}")
            elif seen < 5:
                log(f"UDP type={msg_type} cid={client_id} seq={seq}")
            seen += 1

    def start_udp_heartbeat(self, addr):
        """Send server heartbeats to the client's UDP port."""
        def loop():
            sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            while True:
                with self.lock:
                    self.seq = (self.seq + 1) & 0xFFFF
                    seq = self.seq
                pkt = struct.pack(">HHH", UDP_HEARTBEAT, self.client_id, seq)
                try:
                    sock.sendto(pkt, addr)
                except OSError:
                    return
                time.sleep(1.0)
        threading.Thread(target=loop, daemon=True).start()

    # -- TCP ----------------------------------------------------------
    def tcp_loop(self):
        server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        server.bind(("0.0.0.0", self.args.port))
        server.listen(4)
        log(f"TCP listening on {self.args.port}")
        while True:
            conn, addr = server.accept()
            log(f"client connected from {addr}")
            threading.Thread(target=self.client_loop, args=(conn, addr),
                             daemon=True).start()

    def client_loop(self, conn, addr):
        challenge = os.urandom(20)
        authenticated = False
        client_callsign = "?"
        conn.settimeout(60)

        def heartbeat_sender():
            while True:
                time.sleep(5)
                try:
                    send_frame(conn, MSG_HEARTBEAT)
                except OSError:
                    return

        try:
            while True:
                msg_type, body = recv_frame(conn)
                if msg_type == MSG_PROTO_VER:
                    major, minor = struct.unpack_from(">HH", body)
                    log(f"proto ver {major}.{minor}")
                    if major > 2:
                        send_frame(conn, MSG_PROTO_VER_DOWNGRADE,
                                   struct.pack(">HH", 2, 0))
                        continue
                    # std::vector<uint8_t> is serialized as a u16 length
                    # followed by the bytes.
                    send_frame(conn, MSG_AUTH_CHALLENGE,
                               struct.pack(">H", len(challenge)) + challenge)
                elif msg_type == MSG_AUTH_RESPONSE:
                    callsign, off = unpack_str(body, 0)
                    digest, _ = unpack_str(body, off)
                    expected = hmac.new(self.args.key.encode(),
                                        challenge, hashlib.sha1).digest()
                    if hmac.compare_digest(digest, expected):
                        client_callsign = callsign
                        authenticated = True
                        log(f"auth OK for {callsign}")
                        send_frame(conn, MSG_AUTH_OK)
                        self.send_server_info(conn)
                        threading.Thread(target=heartbeat_sender,
                                         daemon=True).start()
                        if self.args.talker:
                            threading.Thread(
                                target=self.talker_demo, args=(conn,),
                                daemon=True).start()
                    else:
                        log(f"auth FAILED for {callsign} "
                            f"(got {digest.hex()} want {expected.hex()})")
                        conn.close()
                        return
                elif msg_type == MSG_NODE_INFO_V2:
                    text, _ = unpack_str(body, 0)
                    try:
                        info = json.loads(text)
                    except json.JSONDecodeError:
                        info = text
                    log(f"node info: {info}")
                elif msg_type == MSG_SELECT_TG:
                    (tg,) = struct.unpack_from(">I", body)
                    log(f"select TG {tg}")
                elif msg_type == MSG_TG_MONITOR:
                    (count,) = struct.unpack_from(">H", body)
                    tgs = list(struct.unpack_from(">" + "I" * count, body, 2))
                    log(f"monitor TGs {tgs}")
                elif msg_type == MSG_HEARTBEAT:
                    pass
                else:
                    log(f"unhandled TCP type {msg_type} len={len(body)}")
                if not authenticated:
                    continue
        except (ConnectionError, OSError, struct.error) as exc:
            log(f"client {client_callsign} disconnected: {exc}")
        finally:
            try:
                conn.close()
            except OSError:
                pass

    def send_server_info(self, conn):
        body = struct.pack(">HH", 0, self.client_id)
        body += pack_strs(["SM0SVX", "UR7ABC"])
        body += pack_strs(["OPUS"])
        send_frame(conn, MSG_SERVER_INFO, body)

    def talker_demo(self, conn):
        time.sleep(3)
        try:
            body = struct.pack(">I", self.args.talker)
            body += pack_str("SM0SVX")
            send_frame(conn, MSG_TALKER_START, body)
            log(f"sent talker start TG {self.args.talker}")
        except OSError:
            return


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=5300)
    ap.add_argument("--key", default="secret", help="reflector auth key")
    ap.add_argument("--client-id", type=int, default=1234,
                    help="UDP client id assigned to the device")
    ap.add_argument("--talker", type=int, default=0,
                    help="send a TalkerStart for this TG after login")
    args = ap.parse_args()

    mock = MockReflector(args)
    threading.Thread(target=mock.udp_loop, daemon=True).start()
    try:
        mock.tcp_loop()
    except KeyboardInterrupt:
        log("bye")


if __name__ == "__main__":
    main()
