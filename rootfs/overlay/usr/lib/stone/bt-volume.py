#!/usr/bin/python3 -I
"""Set a Bluetooth headset's own volume to its maximum when it connects.

Droidian's PulseAudio 14 has no AVRCP absolute volume (PulseAudio 15 added
it): Phosh's slider attenuates the A2DP stream in software, on top of the
volume the earbuds keep themselves (their last one from another phone, often
low). Music then needed about 75% of the slider for the loudness Android and
Ubuntu Touch gave at 25% (docs/roadmap-05-hardware.md item 7).

So when an A2DP transport appears, set BlueZ's MediaTransport1.Volume to 127,
which BlueZ sends to the headset as AVRCP SetAbsoluteVolume. The slider is
then the only volume, as on the speaker, and module-device-restore brings
back its last value for this headset. The headset's own buttons still change
its volume while it stays connected.

Same idea as stone-ut's bt-volume.py (commit 8d87991), which did it through
PulseAudio's absolute-volume sink there.
"""
import dbus
import dbus.mainloop.glib
from gi.repository import GLib

TRANSPORT = "org.bluez.MediaTransport1"
# A transport carries the local endpoint's UUID: the phone streams, so its
# A2DP Source (110a). 110b (A2DP Sink) for the reverse case is left alone.
A2DP_SOURCE_UUID = "0000110a-0000-1000-8000-00805f9b34fb"
MAX = dbus.UInt16(127)


def log(msg):
    print(msg, flush=True)


def full_volume(bus, path, props):
    if str(props.get("UUID", "")).lower() != A2DP_SOURCE_UUID:
        return
    if "Volume" not in props:
        log("A2DP transport without a volume (no absolute volume): left alone")
        return
    try:
        dbus.Interface(bus.get_object("org.bluez", path),
                       dbus.PROPERTIES_IFACE).Set(TRANSPORT, "Volume", MAX)
        log("A2DP headset volume: %d -> 127" % int(props["Volume"]))
    except dbus.DBusException as e:
        log("A2DP headset volume not set: %s" % e.get_dbus_message())


def main():
    dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
    bus = dbus.SystemBus()

    def added(path, ifaces):
        if TRANSPORT in ifaces:
            full_volume(bus, path, ifaces[TRANSPORT])

    bus.add_signal_receiver(added, "InterfacesAdded",
                            "org.freedesktop.DBus.ObjectManager", "org.bluez")
    try:
        objs = dbus.Interface(bus.get_object("org.bluez", "/"),
                              "org.freedesktop.DBus.ObjectManager").GetManagedObjects()
        for path, ifaces in objs.items():
            added(path, ifaces)
    except dbus.DBusException:
        pass  # bluetoothd not running yet; InterfacesAdded covers it
    GLib.MainLoop().run()


if __name__ == "__main__":
    main()
