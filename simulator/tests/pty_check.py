#!/usr/bin/env python3
"""Plays the host app against `deckpult-sim --pty` (docs/LINK.md, "USB"): opens the pseudo terminal the simulator
prints, sends Ping seq 1 and expects Hello, sends HelloAck and expects WifiStatus, sends Ping and expects Pong, and
checks that log lines arrive as text ended by 0x00 without breaking a frame. Usage: pty_check.py <deckpult-sim>"""
import os
import select
import subprocess
import sys
import time
import zlib


def cobs_encode(data):
    out, block = bytearray(), bytearray()
    for b in data:
        if b == 0:
            out += bytes([len(block) + 1]) + block
            block = bytearray()
        else:
            block.append(b)
            if len(block) == 254:
                out += b"\xff" + block
                block = bytearray()
    out += bytes([len(block) + 1]) + block
    return bytes(out)


def cobs_decode(data):
    out, i = bytearray(), 0
    while i < len(data):
        code = data[i]
        if code == 0 or i + code > len(data):
            return None
        out += data[i + 1:i + code]
        i += code
        if code < 0xFF and i < len(data):
            out.append(0)
    return bytes(out)


def frame(envelope):
    crc = zlib.crc32(envelope).to_bytes(4, "little")
    return b"\x00" + cobs_encode(envelope + crc) + b"\x00"


def varint(n):
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        out.append(b | (0x80 if n else 0))
        if not n:
            return bytes(out)


def field(num, wire, payload):
    key = varint(num << 3 | wire)
    return key + (varint(payload) if wire == 0 else varint(len(payload)) + payload)


def envelope(seq, body_field, body):
    return field(1, 0, seq) + field(body_field, 2, body)


def body_field_of(env):
    """Field number of the body (the first length-delimited field >= 10)."""
    i = 0
    while i < len(env):
        key, shift = 0, 0
        while True:
            b = env[i]
            i += 1
            key |= (b & 0x7F) << shift
            shift += 7
            if not b & 0x80:
                break
        num, wire = key >> 3, key & 7
        if wire == 0:
            while env[i] & 0x80:
                i += 1
            i += 1
        elif wire == 2:
            ln, shift = 0, 0
            while True:
                b = env[i]
                i += 1
                ln |= (b & 0x7F) << shift
                shift += 7
                if not b & 0x80:
                    break
            if num >= 10:
                return num
            i += ln
        else:
            return None
    return None


def main():
    sim = sys.argv[1]
    proc = subprocess.Popen([sim, "--board", "lcdwiki-es3c35p", "--pty"], stdout=subprocess.PIPE,
                            stderr=subprocess.DEVNULL)
    try:
        line = proc.stdout.readline().decode()
        if not line.startswith("pty: "):
            print("no pty path, got:", line)
            return 1
        path = line[5:].strip()
        import threading
        threading.Thread(target=lambda: proc.stdout.read(), daemon=True).start()  # never let the pipe fill up
        fd = os.open(path, os.O_RDWR | os.O_NOCTTY)
        import tty
        tty.setraw(fd)
        buf = bytearray()

        def read_for(seconds):
            end = time.time() + seconds
            while time.time() < end:
                r, _, _ = select.select([fd], [], [], 0.05)
                if r:
                    buf.extend(os.read(fd, 65536))

        def pieces():
            return [p for p in bytes(buf).split(b"\x00") if p]

        def envelopes():
            out = []
            for p in pieces():
                d = cobs_decode(p)
                if d and len(d) >= 4 and zlib.crc32(d[:-4]).to_bytes(4, "little") == d[-4:]:
                    out.append(d[:-4])
            return out

        ping = field(1, 0, 12345)
        os.write(fd, b"garbage\n" + frame(envelope(1, 12, ping)))
        read_for(1.0)
        bodies = [body_field_of(e) for e in envelopes()]
        if 10 not in bodies:
            print("no Hello after Ping seq 1; got bodies", bodies, "pieces", pieces()[:5])
            return 1
        texts = [p for p in pieces() if cobs_decode(p) is None or p.startswith(b"log: ")]
        if not any(t.startswith(b"log: ") and t.endswith(b"\n") for t in texts):
            print("no log line ended by newline + 0x00")
            return 1
        hello_ack = field(1, 0, 1) + field(2, 2, b"pty test") + field(5, 2, b"host-a")
        os.write(fd, frame(envelope(2, 11, hello_ack)) + frame(envelope(3, 12, ping)))
        read_for(1.0)
        bodies = [body_field_of(e) for e in envelopes()]
        if 22 not in bodies or 13 not in bodies:
            print("no WifiStatus / Pong after HelloAck; bodies", bodies)
            return 1
        print("pty session ok:", path, "bodies", bodies)
        os.close(fd)
        return 0
    finally:
        proc.kill()
        proc.wait()


if __name__ == "__main__":
    sys.exit(main())
