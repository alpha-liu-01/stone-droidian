#!/usr/bin/python3 -I
"""A window that shows the phone's clock as a barcode, redrawn every frame,
for measuring the delay to a receiver (docs/desktop-convergence.md).

    WAYLAND_DISPLAY=wayland-1 GSK_RENDERER=cairo latency-clock.py

Fullscreen. Two rows of 26 squares (40x40 px) from (60, 120): a white start square, then
24 bits of CLOCK_REALTIME in milliseconds (modulo 2^24, most significant
first), then a black stop square. The second row repeats the first, so a
receiver can drop frames caught between two values. Black is 1.
latency-measure.py reads it.

A third row, in the same format one row-gap lower, counts the key presses the
window has received (modulo 2^24). pocketdesk-view -m -K sends a key now and then
and reads the count back from the stream: input -> screen on the PC's clock.
"""
import time

import gi
gi.require_version("Gtk", "4.0")
gi.require_version("Graphene", "1.0")
from gi.repository import Gdk, GLib, Graphene, Gtk

SQ = 40   # 26 squares: 1040 px, fits a 1366-px-wide desktop
X0, Y0 = 60, 120
BITS = 24

WHITE = Gdk.RGBA(); WHITE.parse("white")
BLACK = Gdk.RGBA(); BLACK.parse("black")
GREY = Gdk.RGBA(); GREY.parse("#808080")


class Clock(Gtk.Widget):
    def __init__(self):
        super().__init__()
        self.keys = 0
        self.add_tick_callback(lambda w, clock: (w.queue_draw(), GLib.SOURCE_CONTINUE)[1])

    def do_snapshot(self, snapshot):
        w, h = self.get_width(), self.get_height()
        snapshot.append_color(GREY, Graphene.Rect().init(0, 0, w, h))
        ms = (time.clock_gettime_ns(time.CLOCK_REALTIME) // 1000000) & ((1 << BITS) - 1)
        squares = [0] + [(ms >> (BITS - 1 - i)) & 1 for i in range(BITS)] + [1]
        keys = self.keys & ((1 << BITS) - 1)
        key_squares = [0] + [(keys >> (BITS - 1 - i)) & 1 for i in range(BITS)] + [1]
        for row, bits in ((0, squares), (1, squares), (2, key_squares)):
            for i, bit in enumerate(bits):
                snapshot.append_color(BLACK if bit else WHITE,
                                      Graphene.Rect().init(X0 + i * SQ, Y0 + row * SQ * 2, SQ, SQ))


def on_activate(app):
    win = Gtk.ApplicationWindow(application=app, title="latency clock")
    win.set_default_size(1800, 500)
    clock = Clock()
    win.set_child(clock)
    keys = Gtk.EventControllerKey()

    def on_key(controller, keyval, keycode, state):
        clock.keys += 1
        clock.queue_draw()
        return False
    keys.connect("key-pressed", on_key)
    win.add_controller(keys)
    # fullscreen: the barcode then sits at fixed coordinates of the monitor
    # (and so of the stream), and the overview closes
    win.fullscreen()
    win.present()


app = Gtk.Application(application_id="org.stone.LatencyClock")
app.connect("activate", on_activate)
app.run(None)
