#!/usr/bin/python3 -I
"""Measure the delay from a frame drawn on the phone to the same frame
decoded on this computer (docs/desktop-convergence.md, route C).

    latency-measure.py [HOST [SECONDS]]     (default 10.15.19.82, 20 s)

Needs on the phone: stone-cast (TCP 5600; with -m it also sends each
frame's drawn and encoded times), udp-time-echo.py (UDP 5601) and
latency-clock.py's window on the nested desktop. Here: ffmpeg.

1. The clock offset: 200 UDP round trips to udp-time-echo.py; the sample with
   the shortest round trip gives phone_time - local_time, within half of it.
2. ffmpeg decodes the stream (low-delay flags, software H.264) to grey raw
   frames on a pipe; for each frame this reads latency-clock.py's barcode
   and takes local_time_at_arrival + offset - barcode_time.

The figure covers drawing on the phone, compositing, the screencast pull,
conversion, encoding, the transfer and decoding here. It leaves out the
receiving display's own delay (on average half a refresh plus its
pipeline), and the barcode's millisecond rounding.
"""
import os
import socket
import struct
import subprocess
import sys
import threading
import time

HOST = sys.argv[1] if len(sys.argv) > 1 else "10.15.19.82"
SECONDS = float(sys.argv[2]) if len(sys.argv) > 2 else 20
SQ, X0, Y0, BITS = 40, 60, 120, 24
SEI_UUID = b"STONECAST-LATNCY"   # stone-cast -m's SEI
# ffmpeg crops to the barcode's strip, so this side keeps up with 60 fps
# (full 1920x1080 grey frames through the pipe managed about 43 fps, and the
# backlog showed up as delay)
CROP_Y = Y0 - 20
W, H = X0 + (BITS + 2) * SQ + 60, 3 * SQ + 40


def clock_offset_ns():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(0.5)
    best = None
    for i in range(200):
        t1 = time.clock_gettime_ns(time.CLOCK_REALTIME)
        s.sendto(struct.pack("<q", i), (HOST, 5601))
        try:
            data, _ = s.recvfrom(64)
        except socket.timeout:
            continue
        t2 = time.clock_gettime_ns(time.CLOCK_REALTIME)
        remote = struct.unpack("<qq", data[:16])[1]
        rtt = t2 - t1
        if best is None or rtt < best[0]:
            best = (rtt, remote - (t1 + t2) // 2)
        time.sleep(0.005)
    return best


def read_row(frame, y):
    bits = []
    for i in range(BITS + 2):
        x = X0 + i * SQ + SQ // 2
        # mean of a 5x5 patch at the square's centre
        v = sum(frame[(y + dy) * W + x + dx] for dy in range(-2, 3) for dx in range(-2, 3)) / 25
        bits.append(1 if v < 128 else 0)
    if bits[0] != 0 or bits[-1] != 1:
        return None
    value = 0
    for b in bits[1:-1]:
        value = (value << 1) | b
    return value


def main():
    rtt, offset = clock_offset_ns()
    print("clock offset phone - here: %.3f ms (best round trip %.3f ms)" % (offset / 1e6, rtt / 1e6))
    mask = (1 << BITS) - 1

    def phone_ms_now():
        return ((time.clock_gettime_ns(time.CLOCK_REALTIME) + offset) // 1000000) & mask

    # LM_DECODER_ARGS: extra ffmpeg input options, to compare decoder settings
    extra = os.environ.get("LM_DECODER_ARGS", "").split()
    cmd = ["ffmpeg", "-hide_banner", "-loglevel", "error",
           "-fflags", "nobuffer", "-flags", "low_delay", "-probesize", "32",
           "-analyzeduration", "0"] + extra + [
           "-f", "h264", "-i", "-",
           # a raw H.264 stream has no timestamps: pass every frame on
           # as it is decoded (the default constant-rate output keeps one
           # frame per timestamp, and they are all the same)
           "-fps_mode", "passthrough",
           "-vf", "crop=%d:%d:0:%d" % (W, H, CROP_Y),
           "-f", "rawvideo", "-pix_fmt", "gray", "-"]
    p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)

    # This side reads the TCP stream itself and passes it to ffmpeg, noting
    # when stone-cast -m's SEI (drawn and encoded times) arrives.
    arrived, encoded = [], []
    stop = threading.Event()

    def pump():
        sock = socket.create_connection((HOST, 5600))
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        pending = b""
        while not stop.is_set():
            data = sock.recv(1 << 16)
            if not data:
                break
            now = phone_ms_now()
            pending += data
            while True:
                i = pending.find(SEI_UUID)
                if i < 0 or len(pending) < i + 16 + 12:
                    break
                fields = pending[i + 16:i + 28]
                pending = pending[i + 28:]
                try:
                    drawn, enc = int(fields[:6], 16), int(fields[6:], 16)
                except ValueError:
                    continue
                if drawn != 0xffffff:
                    arrived.append((now - drawn) & mask)
                    encoded.append((enc - drawn) & mask)
            pending = pending[-64:]
            try:
                p.stdin.write(data)
            except BrokenPipeError:
                break
        sock.close()

    t = threading.Thread(target=pump, daemon=True)
    t.start()

    lat, bad, frames = [], 0, 0
    t_end = time.monotonic() + SECONDS
    size = W * H
    while time.monotonic() < t_end:
        buf = bytearray()
        while len(buf) < size:
            chunk = p.stdout.read(size - len(buf))
            if not chunk:
                break
            buf += chunk
        if len(buf) < size:
            break
        now = phone_ms_now()
        frames += 1
        a = read_row(buf, Y0 - CROP_Y + SQ // 2)
        b = read_row(buf, Y0 - CROP_Y + 2 * SQ + SQ // 2)
        if a is None or a != b:
            bad += 1
            continue
        d = (now - a) & mask
        if d < 5000:
            lat.append(d)
    stop.set()
    p.terminate()

    def stats(name, values):
        values = sorted(v for v in values if v < 5000)
        if not values:
            return
        n = len(values)
        print("%-34s min %3d p50 %3d p90 %3d p99 %3d max %3d (%d)" %
              (name, values[0], values[n // 2], values[n * 9 // 10],
               values[min(n - 1, n * 99 // 100)], values[-1], n))

    print("frames %d, read %d, unreadable %d" % (frames, len(lat), bad))
    print("ms:")
    stats("drawn -> encoded (phone)", encoded)
    stats("drawn -> arrived here", arrived)
    stats("drawn -> decoded here", lat)


if __name__ == "__main__":
    main()
