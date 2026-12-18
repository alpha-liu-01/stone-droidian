#!/usr/bin/python3 -I
"""Grab frames from a nested GNOME Shell through FuriLabs' screencast API
(io.furios.Mutter.ScreenCast, memfd backend; docs/desktop-convergence.md).

    furios-screencast-grab.py OUT.ppm [WIDTH HEIGHT [FRAMES]]

Creates a session and a memfd stream, starts it, polls RequestFrame at about
60 Hz for FRAMES rounds (default 10), and writes the last frame as a binary
PPM. Prints when the header's frame counter changed, the FrameReady signals
seen, and the stream's header. Run as the session user, with the
session bus (DBUS_SESSION_BUS_ADDRESS) the nested GNOME Shell is on.
"""
import mmap
import os
import struct
import sys
import time

from gi.repository import Gio, GLib

BUS = "io.furios.Mutter.ScreenCast"
PATH = "/io/furios/Mutter/ScreenCast"
IFACE = "io.furios.Mutter.ScreenCast"
SESSION_IFACE = IFACE + ".Session"
STREAM_IFACE = IFACE + ".Stream"

# MetaFuriosMemfdHeader (meta-furios-screen-cast-memfd-protocol.h), packed
HEADER = struct.Struct("<IIIIIIIIIIIIQQ")
MAGIC = 0x46555249
FORMATS = {1: "RGBA8888", 2: "BGRA8888", 3: "BGRX8888"}


def call(bus, path, iface, method, args=None, out=None, fd_list=None):
    reply, out_fds = bus.call_with_unix_fd_list_sync(
        BUS, path, iface, method, args,
        GLib.VariantType(out) if out else None,
        Gio.DBusCallFlags.NONE, 5000, fd_list, None)
    return reply, out_fds


def main():
    if len(sys.argv) < 2:
        print(__doc__.split("\n\n")[1])
        return 2
    out_path = sys.argv[1]
    width = int(sys.argv[2]) if len(sys.argv) > 3 else 1920
    height = int(sys.argv[3]) if len(sys.argv) > 3 else 1080
    frames = int(sys.argv[4]) if len(sys.argv) > 4 else 10

    bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
    reply, _ = call(bus, PATH, IFACE, "CreateSession",
                    GLib.Variant("(a{sv})", ({},)), "(o)")
    session = reply.unpack()[0]
    props = {
        "backend": GLib.Variant("s", "memfd"),
        "width": GLib.Variant("u", width),
        "height": GLib.Variant("u", height),
    }
    reply, _ = call(bus, session, SESSION_IFACE, "CreateStream",
                    GLib.Variant("(a{sv})", (props,)), "(o)")
    stream = reply.unpack()[0]
    print("session", session, "stream", stream)

    ready = []
    loop = GLib.MainLoop()

    def on_signal(conn, sender, path, iface, signal, params, data):
        if path == stream and signal.startswith("FrameReady"):
            seq, slot = params.unpack()[:2]
            ready.append((time.monotonic(), seq, slot))
            loop.quit()

    sub = bus.signal_subscribe(BUS, STREAM_IFACE, None, stream, None,
                               Gio.DBusSignalFlags.NONE, on_signal, None)
    call(bus, session, SESSION_IFACE, "Start")

    info, _ = call(bus, stream, STREAM_IFACE, "GetInfo", None, "(a{sv})")
    print("info", info.unpack()[0])
    reply, fds = call(bus, stream, STREAM_IFACE, "GetMemfd", None, "(h)")
    fd = fds.get(reply.unpack()[0])
    size = os.fstat(fd).st_size
    mem = mmap.mmap(fd, size, mmap.MAP_SHARED, mmap.PROT_READ)

    # Pull model (as FuriLabs' streamer uses it): RequestFrame returns at
    # once and starts a frame if the stage has damage; FrameReady for a new
    # frame comes with a later RequestFrame. Poll at about 60 Hz and watch
    # the header's frame counter.
    seqs = []
    t_start = time.monotonic()
    for _ in range(frames):
        call(bus, stream, STREAM_IFACE, "RequestFrame")
        ctx = GLib.MainContext.default()
        deadline = time.monotonic() + 1 / 60
        while time.monotonic() < deadline:
            ctx.iteration(False)
            time.sleep(0.002)
        seq = HEADER.unpack_from(mem, 0)[11]
        if not seqs or seqs[-1][1] != seq:
            seqs.append((time.monotonic() - t_start, seq))
    print("frame counter changes (s, seq):",
          ", ".join("%.3f:%d" % c for c in seqs[:20]))
    print("FrameReady signals seen:", len(ready))

    hdr = HEADER.unpack_from(mem, 0)
    (magic, version, w, h, stride, fmt, n_slots, slot_bytes, header_bytes,
     _r0, last_slot, seq, pts_ns, _r1) = hdr
    print("header: magic %#x version %d %dx%d stride %d format %s slots %d "
          "slot_bytes %d header %d last_slot %d seq %d" %
          (magic, version, w, h, stride, FORMATS.get(fmt, fmt), n_slots,
           slot_bytes, header_bytes, last_slot, seq))
    if magic != MAGIC:
        print("bad magic")
        return 1

    base = header_bytes + last_slot * slot_bytes
    with open(out_path, "wb") as f:
        f.write(b"P6\n%d %d\n255\n" % (w, h))
        for y in range(h):
            row = mem[base + y * stride: base + y * stride + w * 4]
            if FORMATS.get(fmt) == "RGBA8888":
                rgb = bytes(b for i in range(0, len(row), 4) for b in row[i:i + 3])
            else:  # BGRA/BGRX
                rgb = bytes(b for i in range(0, len(row), 4)
                            for b in (row[i + 2], row[i + 1], row[i]))
            f.write(rgb)
    print("wrote", out_path)

    bus.signal_unsubscribe(sub)
    call(bus, session, SESSION_IFACE, "Stop")
    return 0


if __name__ == "__main__":
    sys.exit(main())
