#!/usr/bin/python3 -I
"""Kernel autosleep trial on stone-droidian (docs/roadmap-05-hardware.md item 16).

Run on the phone as root, outside system.slice (mobile-power-saver freezes
system services with the screen off):

    systemd-run --slice=stone-test --unit=stone-autosleep-trial \
        python3 -I /root/stone-autosleep-trial.py

Droidian never suspends (its sleep.conf forbids it). This turns on the
kernel's opportunistic sleep (/sys/power/autosleep = mem): the kernel
suspends whenever no wakeup source is active. A wake lock, "stone-awake",
keeps it up while
  - the graphical session (seat0) is not idle: logind's IdleHint, which
    phosh sets when it blanks the display, or
  - ofono has a call, in any state.
Stopping the unit (SIGTERM) turns autosleep off and releases the lock. A
reboot leaves nothing behind.

Before it: the devices' wakeup flags that Droidian's android-cpuset turned
off (power key, volume keys, RTC, USB and charger events, the Bluetooth
UART) must be on, and Wi-Fi needs a Wake-on-WLAN trigger, or cfg80211
disconnects it at each suspend.
"""
import signal
import sys

import dbus
import dbus.mainloop.glib
from gi.repository import GLib

LOCK = "stone-awake"


def write(path, value):
    with open(path, "w") as f:
        f.write(value)


class Trial:
    def __init__(self, bus):
        self.bus = bus
        self.held = None
        self.idle = False
        self.calls = set()
        login = bus.get_object("org.freedesktop.login1", "/org/freedesktop/login1")
        mgr = dbus.Interface(login, "org.freedesktop.login1.Manager")
        path = None
        for sid, uid, user, seat, spath in mgr.ListSessions():
            if seat == "seat0":
                path = spath
        if path is None:
            sys.exit("no seat0 session")
        self.session = bus.get_object("org.freedesktop.login1", path)
        props = dbus.Interface(self.session, "org.freedesktop.DBus.Properties")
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
        self.update()
        write("/sys/power/autosleep", "mem")
        print("autosleep on; idle=%s calls=%d" % (self.idle, len(self.calls)), flush=True)

    def on_session(self, iface, changed, invalidated):
        if "IdleHint" in changed:
            self.idle = bool(changed["IdleHint"])
            self.update()

    def on_call_added(self, path, props):
        self.calls.add(str(path))
        self.update()

    def on_call_removed(self, path):
        self.calls.discard(str(path))
        self.update()

    def update(self):
        want = not self.idle or bool(self.calls)
        if want and not self.held:
            write("/sys/power/wake_lock", LOCK)
        elif not want and self.held:
            write("/sys/power/wake_unlock", LOCK)
        if want != self.held:
            print("wake lock %s (idle=%s calls=%d)" % (
                "held" if want else "released", self.idle, len(self.calls)), flush=True)
        self.held = want

    def stop(self):
        write("/sys/power/autosleep", "off")
        if self.held:
            write("/sys/power/wake_unlock", LOCK)
        print("autosleep off", flush=True)


def main():
    dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
    trial = Trial(dbus.SystemBus())
    loop = GLib.MainLoop()

    def stop():
        trial.stop()
        loop.quit()
        return GLib.SOURCE_REMOVE

    GLib.unix_signal_add(GLib.PRIORITY_DEFAULT, signal.SIGTERM, stop)
    GLib.unix_signal_add(GLib.PRIORITY_DEFAULT, signal.SIGINT, stop)
    try:
        loop.run()
    finally:
        if open("/sys/power/autosleep").read().strip() != "off":
            trial.stop()


main()
