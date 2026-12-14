#!/usr/bin/python3 -I
"""Suspend trial 2 on stone-droidian (docs/roadmap-05-hardware.md item 16).

Run on the phone as root, outside system.slice (mobile-power-saver freezes
system services with the screen off):

    systemd-run --slice=stone-test --unit=stone-suspend-trial \
        python3 -I /root/stone-suspend-trial.py

Trial 1 used the kernel's autosleep, which retries at once after an abort:
608 aborted attempts in 23 minutes, all of userspace frozen and thawed every
2 s, and phoc lost its input devices. This drives suspend itself, as
Android's system_suspend does: read /sys/power/wakeup_count, write it back,
write "mem" to /sys/power/state. It suspends only while
  - the graphical session (seat0) is idle (logind's IdleHint, which phosh
    sets when it blanks the display),
  - ofono has no call,
  - the USB cable is out,
and waits after every resume (GRACE_S) so that whatever woke the phone (a
call, an SMS, the power key) is handled before the next attempt. After an
aborted attempt it backs off (BACKOFF_MIN_S doubling to BACKOFF_MAX_S), and
after MAX_FAILURES aborts in a row it stops suspending for good.

On each abort it logs the soonest alarm timer (/proc/timer_list) and the
timerfds of alarm clocks due within 2 s with their processes: the kernel
refuses to suspend when an alarm is that close.

Stopping the unit (SIGTERM) stops it; it changes nothing persistent.
"""
import glob
import re
import signal
import sys
import threading
import time

import dbus
import dbus.mainloop.glib
from gi.repository import GLib

GRACE_S = 5
BACKOFF_MIN_S = 2
BACKOFF_MAX_S = 60
MAX_FAILURES = 20


def log(msg):
    print("%s %s" % (time.strftime("%T"), msg), flush=True)


def read(path):
    try:
        with open(path) as f:
            return f.read().strip()
    except OSError:
        return ""


def soonest_alarm():
    """Seconds until the alarm bases' soonest timer, or None."""
    soon = None
    lines = read("/proc/timer_list").splitlines()
    for i, line in enumerate(lines):
        if "alarmtimer_fired" in line and i + 1 < len(lines):
            m = re.search(r"\[in (-?\d+) to", lines[i + 1])
            if m:
                s = int(m.group(1)) / 1e9
                soon = s if soon is None else min(soon, s)
    return soon


def alarm_timerfds(within_s=2.0):
    found = []
    for fd in glob.glob("/proc/[0-9]*/fdinfo/*"):
        info = read(fd)
        m = re.search(r"^clockid:\s*(\d+)", info, re.M)
        if not m or m.group(1) not in ("8", "9"):
            continue
        v = re.search(r"^it_value: \((\d+), (\d+)\)", info, re.M)
        i = re.search(r"^it_interval: \((\d+), (\d+)\)", info, re.M)
        if v:
            due = int(v.group(1)) + int(v.group(2)) / 1e9
            if due <= within_s:
                pid = fd.split("/")[2]
                found.append("%s[%s] due %.2fs every %ss" % (
                    read("/proc/%s/comm" % pid), pid, due, i.group(1) if i else "?"))
    return found


def wakeup_counts():
    d = {}
    for w in glob.glob("/sys/class/wakeup/wakeup*"):
        n = read(w + "/event_count")
        if n.isdigit():
            d[read(w + "/name")] = int(n)
    return d


class Trial:
    def __init__(self, bus):
        self.lock = threading.Condition()
        self.idle = False
        self.calls = set()
        self.stopping = False
        login = bus.get_object("org.freedesktop.login1", "/org/freedesktop/login1")
        mgr = dbus.Interface(login, "org.freedesktop.login1.Manager")
        path = None
        for sid, uid, user, seat, spath in mgr.ListSessions():
            if seat == "seat0":
                path = spath
        if path is None:
            sys.exit("no seat0 session")
        props = dbus.Interface(bus.get_object("org.freedesktop.login1", path),
                               "org.freedesktop.DBus.Properties")
        self.idle = bool(props.Get("org.freedesktop.login1.Session", "IdleHint"))
        bus.add_signal_receiver(self.on_session, "PropertiesChanged",
                                "org.freedesktop.DBus.Properties",
                                "org.freedesktop.login1", path)
        bus.add_signal_receiver(self.on_call_added, "CallAdded",
                                "org.ofono.VoiceCallManager", "org.ofono")
        bus.add_signal_receiver(self.on_call_removed, "CallRemoved",
                                "org.ofono.VoiceCallManager", "org.ofono")
        try:
            ofono = dbus.Interface(bus.get_object("org.ofono", "/ril_0"),
                                   "org.ofono.VoiceCallManager")
            self.calls = {str(p) for p, _ in ofono.GetCalls()}
        except dbus.DBusException:
            pass
        log("start; idle=%s calls=%d" % (self.idle, len(self.calls)))

    def on_session(self, iface, changed, invalidated):
        if "IdleHint" in changed:
            with self.lock:
                self.idle = bool(changed["IdleHint"])
                log("idle=%s" % self.idle)
                self.lock.notify_all()

    def on_call_added(self, path, props):
        with self.lock:
            self.calls.add(str(path))
            log("call added")
            self.lock.notify_all()

    def on_call_removed(self, path):
        with self.lock:
            self.calls.discard(str(path))
            log("call removed")
            self.lock.notify_all()

    def allowed(self):
        return (self.idle and not self.calls and not self.stopping
                and read("/sys/class/power_supply/usb/online") != "1")

    def wait(self, seconds):
        """Sleep, waking early on a state change; False when stopping."""
        with self.lock:
            self.lock.wait(seconds)
            return not self.stopping

    def run(self):
        backoff, failures, ok = BACKOFF_MIN_S, 0, 0
        while not self.stopping:
            with self.lock:
                while not self.allowed() and not self.stopping:
                    self.lock.wait(10)
            if self.stopping:
                break
            # Blocks while wakeup events are in progress
            count = read("/sys/power/wakeup_count")
            if not self.allowed():
                continue
            before = wakeup_counts()
            t0 = time.monotonic()
            b0 = time.clock_gettime(time.CLOCK_BOOTTIME)
            try:
                with open("/sys/power/wakeup_count", "w") as f:
                    f.write(count)
                with open("/sys/power/state", "w") as f:
                    f.write("mem")
                slept = time.clock_gettime(time.CLOCK_BOOTTIME) - b0 - (time.monotonic() - t0)
                ok += 1
                failures, backoff = 0, BACKOFF_MIN_S
                after = wakeup_counts()
                woke = sorted(((after[n] - before.get(n, 0), n) for n in after
                               if after[n] > before.get(n, 0)), reverse=True)[:4]
                log("suspend %d: asleep %.1f s; woken by %s" % (
                    ok, slept, ", ".join("%s %d" % (n, c) for c, n in woke) or "?"))
                self.wait(GRACE_S)
            except OSError as e:
                failures += 1
                after = wakeup_counts()
                active = sorted(((after[n] - before.get(n, 0), n) for n in after
                                 if after[n] > before.get(n, 0)), reverse=True)[:4]
                soon = soonest_alarm()
                log("abort %d (%s): sources %s; soonest alarm %s; alarm timerfds due: %s; retry in %d s" % (
                    failures, e.strerror,
                    ", ".join("%s %d" % (n, c) for c, n in active) or "-",
                    "%.2f s" % soon if soon is not None else "-",
                    "; ".join(alarm_timerfds()) or "-", backoff))
                if failures >= MAX_FAILURES:
                    log("%d aborts in a row: no more suspend attempts" % failures)
                    return
                if not self.wait(backoff):
                    break
                backoff = min(backoff * 2, BACKOFF_MAX_S)
        log("stop")

    def stop(self):
        with self.lock:
            self.stopping = True
            self.lock.notify_all()


def main():
    dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
    trial = Trial(dbus.SystemBus())
    worker = threading.Thread(target=trial.run, daemon=True)
    worker.start()
    loop = GLib.MainLoop()

    def stop():
        trial.stop()
        loop.quit()
        return GLib.SOURCE_REMOVE

    GLib.unix_signal_add(GLib.PRIORITY_DEFAULT, signal.SIGTERM, stop)
    GLib.unix_signal_add(GLib.PRIORITY_DEFAULT, signal.SIGINT, stop)
    loop.run()


main()
