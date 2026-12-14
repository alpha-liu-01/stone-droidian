#!/usr/bin/python3 -I
"""Keep MMS traffic on the cellular data call while Wi-Fi is connected.

mmsd-tng (Chatty's MMS daemon) runs as the user. It resolves the MMS proxy
and MMSC through the carrier's DNS servers and asks curl and c-ares to bind to
the cellular interface, but binding to an interface needs CAP_NET_RAW, so as
a user the packets follow the routing table. With Wi-Fi up the default route
is wlan0: the carrier DNS servers (private addresses) never answer ("Timeout
while contacting DNS servers"), and the proxy would be reached over Wi-Fi too.
With Wi-Fi off, MMS works (docs/roadmap-05-hardware.md item 10).

For each user's mmsd-tng settings (~/.mms/modemmanager/mms) and each connected
ModemManager bearer on its MMS_APN, this service:
  1. adds host routes over the bearer's interface for its DNS servers,
  2. resolves the CarrierMMSProxy and CarrierMMSC hosts through them,
  3. adds host routes over the bearer's interface for those addresses.
It re-checks on ModemManager and NetworkManager changes, when a settings file
changes, and every 10 minutes; every 15 s it checks that its routes are still
there (NetworkManager drops them when it reconfigures the cellular interface)
and removes them when the bearer goes away.

From stone-ut's mms-route.py (giuliac-ut's before it), which took the same
data from ofono contexts for nuntium; here ModemManager (ofono2mm) and
mmsd-tng are the sources, and no hosts file is needed. IPv4 only.
"""
import configparser
import glob
import ipaddress
import os
import random
import re
import socket
import struct
import subprocess
import sys
import time
import urllib.parse

import dbus
import dbus.mainloop.glib
from gi.repository import GLib

MM = "org.freedesktop.ModemManager1"
MM_PATH = "/org/freedesktop/ModemManager1"
SETTINGS_GLOB = "/home/*/.mms/modemmanager/mms"
REFRESH_S = 600
ROUTE_CHECK_S = 15
DNS_TIMEOUT_S = 2.0
HOSTNAME_RE = re.compile(
    r"^(?=.{1,253}$)[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?"
    r"(?:\.[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?)*$")

bus = None
installed_routes = {}   # "a.b.c.d" -> (gateway or "", interface)
resolved_cache = {}     # hostname -> ([addresses], monotonic time of the lookup)
settings_mtimes = None
pending = None


def log(msg):
    print(msg, flush=True)


def ipv4(text):
    try:
        return str(ipaddress.IPv4Address(text))
    except ValueError:
        return None


def skip_name(data, i):
    while True:
        n = data[i]
        if n == 0:
            return i + 1
        if n & 0xC0 == 0xC0:
            return i + 2
        i += 1 + n


def resolve_a(name, servers):
    """A records for name, asked directly of the given DNS servers."""
    labels = name.rstrip(".").split(".")
    for server in servers:
        qid = random.getrandbits(16)
        query = struct.pack(">HHHHHH", qid, 0x0100, 1, 0, 0, 0)
        for label in labels:
            query += bytes([len(label)]) + label.encode("ascii")
        query += b"\0" + struct.pack(">HH", 1, 1)
        try:
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
                s.settimeout(DNS_TIMEOUT_S)
                s.connect((server, 53))
                s.send(query)
                data = s.recv(4096)
            rid, flags, qd, an = struct.unpack(">HHHH", data[:8])
            if rid != qid or not flags & 0x8000 or flags & 0x000F:
                continue
            i = 12
            for _ in range(qd):
                i = skip_name(data, i) + 4
            addrs = []
            for _ in range(an):
                i = skip_name(data, i)
                rtype, rclass, _ttl, rdlen = struct.unpack(">HHIH", data[i:i + 10])
                i += 10
                if rtype == 1 and rclass == 1 and rdlen == 4:
                    addrs.append(socket.inet_ntoa(data[i:i + 4]))
                i += rdlen
            if addrs:
                return addrs
        except (OSError, IndexError, struct.error) as e:
            log("dns %s via %s: %s" % (name, server, e))
    return []


def ip(*args):
    r = subprocess.run(["/usr/sbin/ip", *args], capture_output=True, text=True)
    if r.returncode:
        log("ip %s: %s" % (" ".join(args), r.stderr.strip()))
    return r.returncode == 0


def route_present(dst, gw, iface):
    r = subprocess.run(["/usr/sbin/ip", "-4", "route", "show", "exact", dst + "/32"],
                       capture_output=True, text=True)
    want = "dev %s" % iface
    return any(want in line and (not gw or ("via %s" % gw) in line)
               for line in r.stdout.splitlines())


def apply_routes(routes, remove=True):
    if remove:
        for dst, (gw, iface) in list(installed_routes.items()):
            if routes.get(dst) != (gw, iface):
                ip("-4", "route", "del", dst + "/32", "dev", iface)
                del installed_routes[dst]
                log("route %s via %s removed" % (dst, iface))
    for dst, (gw, iface) in routes.items():
        # NetworkManager or the kernel (interface gone) can drop them.
        if installed_routes.get(dst) == (gw, iface) and route_present(dst, gw, iface):
            continue
        args = ["-4", "route", "replace", dst + "/32"]
        if gw:
            args += ["via", gw]
        args += ["dev", iface]
        if ip(*args):
            installed_routes[dst] = (gw, iface)
            log("route %s via %s %s" % (dst, iface, gw))


def mms_settings():
    """(apn, [hosts]) from every user's mmsd-tng settings."""
    out = []
    for path in sorted(glob.glob(SETTINGS_GLOB)):
        cp = configparser.ConfigParser(interpolation=None)
        try:
            cp.read(path)
            sec = cp["Modem Manager"]
        except (configparser.Error, KeyError, OSError):
            continue
        apn = sec.get("MMS_APN", "").strip()
        hosts = []
        proxy = sec.get("CarrierMMSProxy", "").strip()
        if proxy and proxy != "NULL":
            hosts.append(proxy.rsplit(":", 1)[0] if proxy.count(":") == 1 else proxy)
        mmsc = sec.get("CarrierMMSC", "").strip()
        if mmsc and mmsc != "NULL":
            if "://" not in mmsc:
                mmsc = "http://" + mmsc
            try:
                host = urllib.parse.urlsplit(mmsc).hostname
            except ValueError:
                host = None
            if host:
                hosts.append(host)
        if apn and hosts:
            out.append((apn, hosts))
    return out


def connected_bearers():
    """[(apn, iface, gateway, [dns])] of ModemManager's connected bearers."""
    out = []
    om = dbus.Interface(bus.get_object(MM, MM_PATH),
                        "org.freedesktop.DBus.ObjectManager")
    for path, ifaces in om.GetManagedObjects().items():
        modem = ifaces.get("org.freedesktop.ModemManager1.Modem")
        if not modem:
            continue
        for bpath in modem.get("Bearers", []):
            props = dbus.Interface(bus.get_object(MM, bpath),
                                   dbus.PROPERTIES_IFACE).GetAll(
                                       "org.freedesktop.ModemManager1.Bearer")
            if not bool(props.get("Connected", False)):
                continue
            iface = str(props.get("Interface", ""))
            if not iface:
                continue
            ip4 = props.get("Ip4Config", {})
            gw = ipv4(str(ip4.get("gateway", ""))) or ""
            dns = [a for a in (ipv4(str(ip4.get(k, ""))) for k in ("dns1", "dns2", "dns3")) if a]
            apn = str(props.get("Properties", {}).get("apn", ""))
            out.append((apn, iface, gw, dns))
    return out


def wanted_state():
    routes = {}
    settings = mms_settings()
    if not settings:
        return routes
    bearers = connected_bearers()
    for apn, hosts in settings:
        for bapn, iface, gw, servers in bearers:
            if bapn != apn:
                continue
            for a in servers:
                routes[a] = (gw, iface)
            for host in hosts:
                addr = ipv4(host)
                if addr:
                    routes[addr] = (gw, iface)
                    continue
                if not HOSTNAME_RE.match(host):
                    log("ignoring odd MMS host %r" % host)
                    continue
                # ModemManager signals often (signal strength): look names
                # up again only every REFRESH_S, or while none is known.
                cached, at = resolved_cache.get(host, ([], -1e9))
                if cached and time.monotonic() - at < REFRESH_S:
                    addrs = cached
                else:
                    # The DNS server routes must exist before asking them.
                    apply_routes({**installed_routes, **routes}, remove=False)
                    addrs = resolve_a(host, servers)
                    if addrs:
                        resolved_cache[host] = (addrs, time.monotonic())
                        log("%s: %s" % (host, ", ".join(addrs)))
                    else:
                        addrs = cached
                        log("could not resolve %s, using %s" % (host, addrs))
                for a in addrs:
                    routes[a] = (gw, iface)
            break   # one bearer per APN (ofono2mm may list the call twice)
    return routes


def current_mtimes():
    mt = {}
    for path in glob.glob(SETTINGS_GLOB):
        try:
            mt[path] = os.stat(path).st_mtime
        except OSError:
            pass
    return mt


def resync():
    global pending, settings_mtimes
    pending = None
    settings_mtimes = current_mtimes()
    try:
        routes = wanted_state()
    except dbus.exceptions.DBusException as e:
        log("ModemManager not available: %s" % e.get_dbus_name())
        routes = {}
    apply_routes(routes)
    return False


def schedule(*_args, **_kwargs):
    global pending
    if pending is None:
        pending = GLib.timeout_add(700, resync)


def periodic():
    resync()
    return True


def check_routes():
    """Cheap check: routes still there, settings unchanged? No DNS here."""
    if pending is None and (
            current_mtimes() != settings_mtimes or
            any(not route_present(dst, gw, iface)
                for dst, (gw, iface) in installed_routes.items())):
        log("routes missing or MMS settings changed, checking again")
        schedule()
    return True


def stop():
    apply_routes({})
    loop.quit()
    return False


if __name__ == "__main__":
    dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
    bus = dbus.SystemBus()
    # Bearer connected/disconnected, interface or address changes
    bus.add_signal_receiver(schedule, signal_name="PropertiesChanged",
                            dbus_interface="org.freedesktop.DBus.Properties",
                            bus_name=MM)
    bus.add_signal_receiver(schedule, signal_name="NameOwnerChanged",
                            dbus_interface="org.freedesktop.DBus", arg0=MM)
    # NetworkManager reconfiguring a device (Wi-Fi on or off) can remove the routes
    for iface in ("org.freedesktop.NetworkManager", "org.freedesktop.NetworkManager.Device"):
        bus.add_signal_receiver(schedule, signal_name="StateChanged", dbus_interface=iface)
    loop = GLib.MainLoop()
    GLib.unix_signal_add(GLib.PRIORITY_DEFAULT, 15, stop)
    GLib.unix_signal_add(GLib.PRIORITY_DEFAULT, 2, stop)
    GLib.timeout_add_seconds(REFRESH_S, periodic)
    GLib.timeout_add_seconds(ROUTE_CHECK_S, check_routes)
    resync()
    loop.run()
    sys.exit(0)
