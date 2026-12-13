#!/usr/bin/python3 -I
"""Keep a Bluetooth A2DP device's own volume at its maximum when it connects.

Ubuntu Touch's volume slider sets the per-role stream volume (multimedia,
alert, ...), and every sink is meant to stay at 100%. A Bluetooth A2DP sink
is different: with AVRCP absolute volume (module-bluez5-discover's default)
its volume is the device's own, and PulseAudio takes it from the device when
it connects (no module-device-restore is loaded). Earbuds that remember a
low volume then play everything that much quieter underneath the slider,
until a call's HFP speaker volume happens to reset them: music "quiet at
first, normal after a call" (docs/roadmap-hardware-2.md, item 13).

So: when an A2DP sink appears (and for those present at start), set it to
100%, which sends 127 to the device; the slider is then the only volume, as
on the speaker. The device's own buttons still change it while it stays
connected. HFP sinks are left alone: call_volume.py sets the headset's call
volume over ofono (+VGS) from the slider.

From giuliac-ut's bt-volume.py (commit 0cc342e1), limited to A2DP sinks.
"""
import re
import subprocess
import sys


def log(msg):
    print(msg, flush=True)


def a2dp_sinks():
    out = subprocess.run(["pactl", "list", "sinks", "short"],
                         capture_output=True, text=True).stdout
    sinks = {}
    for line in out.splitlines():
        f = line.split("\t")
        if (len(f) > 1 and f[1].startswith("bluez_sink.")
                and f[1].endswith(".a2dp_sink")):
            sinks[f[0]] = f[1]
    return sinks


def full_volume(name):
    r = subprocess.run(["pactl", "set-sink-volume", name, "100%"],
                       capture_output=True, text=True)
    # The sink name carries the device address; log only that a sink was set.
    if r.returncode == 0:
        log("A2DP sink: volume 100%")
    else:
        log("A2DP sink: could not set the volume: %s" % r.stderr.strip())


def main():
    for name in a2dp_sinks().values():
        full_volume(name)
    sub = subprocess.Popen(["pactl", "subscribe"], stdout=subprocess.PIPE,
                           text=True)
    new_sink = re.compile(r"Event 'new' on sink #(\d+)")
    for line in sub.stdout:
        m = new_sink.search(line)
        if not m:
            continue
        name = a2dp_sinks().get(m.group(1))
        if name:
            full_volume(name)
    # pactl exits when PulseAudio goes away; a non-zero status restarts us.
    return sub.wait() or 1


if __name__ == "__main__":
    sys.exit(main())
