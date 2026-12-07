#!/usr/bin/env python3
"""Tiny fake MQTT broker for tests: accepts user "meshdev"/"large4cats", echoes every
PUBLISH back to the publisher, and after the first one also sends an oversized publish
(must be skipped) followed by a small one, dribbling the bytes out one at a time.
usage: mqtt_broker.py PORT [LOGFILE] [--replay]
Logs topic and hex payload of what it receives. With --replay it keeps every publish and
sends them all to each later subscriber, so two clients can talk one after the other."""
import socket, sys, time

def rd_len(c):
    n = shift = 0
    while True:
        b = c.recv(1)
        if not b: raise EOFError
        n |= (b[0] & 0x7F) << shift; shift += 7
        if not b[0] & 0x80: return n

def enc_len(n):
    out = bytearray()
    while True:
        b = n & 0x7F; n >>= 7
        out.append(b | (0x80 if n else 0))
        if not n: return bytes(out)

def pub(topic, payload):
    body = len(topic).to_bytes(2, "big") + topic + payload
    return b"\x30" + enc_len(len(body)) + body

def rd(c, n):
    b = b""
    while len(b) < n:
        x = c.recv(n - len(b))
        if not x: raise EOFError
        b += x
    return b

srv = socket.socket(); srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
srv.bind(("127.0.0.1", int(sys.argv[1]))); srv.listen(4)
replay = "--replay" in sys.argv
args = [a for a in sys.argv[1:] if a != "--replay"]
log = open(args[1], "a") if len(args) > 1 else None
kept = []
while True:
    c, _ = srv.accept(); first = True
    try:
        while True:
            h = rd(c, 1)[0]; body = rd(c, rd_len(c)); t = h >> 4
            if t == 1:
                ok = b"meshdev" in body and b"large4cats" in body
                c.sendall(b"\x20\x02\x00" + (b"\x00" if ok else b"\x05"))
            elif t == 8:
                c.sendall(b"\x90\x03" + body[:2] + b"\x00")
                for k in kept: c.sendall(k)
            elif t == 12: c.sendall(b"\xd0\x00")
            elif t == 3:
                tl = int.from_bytes(body[:2], "big"); topic, payload = body[2:2 + tl], body[2 + tl:]
                if log: log.write("%s %s\n" % (topic.decode(), payload.hex())); log.flush()
                if replay: kept.append(pub(topic, payload)); continue
                c.sendall(pub(topic, payload))
                if first:
                    first = False
                    for b in pub(b"t/big", b"x" * 3000) + pub(b"t/after", b"small"):
                        c.sendall(bytes([b]))
            elif t == 14: break
    except (EOFError, OSError):
        pass
    c.close()
