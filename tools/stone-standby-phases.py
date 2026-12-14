#!/usr/bin/python3 -I
"""Standby drain by phase on stone-droidian (docs/roadmap-05-hardware.md item 16).

Run on the phone as root, outside system.slice so that mobile-power-saver
does not freeze it:

    systemd-run --slice=stone-test --unit=stone-standby-phases \
        python3 -I /root/stone-standby-phases.py [SECONDS_PER_PHASE [PHASE,...]]

PHASE,... picks phases from the list below (base,nofp for example); the
restored phase always ends the run.

It waits for the USB cable to come out, then runs the phases one after the
other, each adding to the one before, and puts everything back at the end
(also when the cable comes back in early):
  base      as the phone is
  nofp      fpd-unlockd stopped (no fingerprint identification)
  noradio   the modem offline (ofono Online false)
  nobt      Bluetooth blocked (rfkill)
  restored  everything back on

Every 10 s it logs the SoC's vmin/vlow counts, the subsystems' sleep counts
(rpmh master_stats), the battery current, and a few interrupt counts; at the
end of a phase, its averages and the five busiest processes. The result is
/root/stone-standby/phases.txt.
"""
import glob
import os
import re
import subprocess
import sys
import time

OUT = "/root/stone-standby/phases.txt"
PHASE_S = int(sys.argv[1]) if len(sys.argv) > 1 else 240
ONLY = sys.argv[2].split(",") if len(sys.argv) > 2 else None
USER = ["setpriv", "--reuid=droidian", "--regid=droidian", "--init-groups", "env",
        "XDG_RUNTIME_DIR=/run/user/32011",
        "DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/32011/bus"]
IRQS = ("i2c_geni", "fpc1020", "ipcc_0", "WLAN_CE_2", "arch_timer", "ufshcd")


def log(msg):
    with open(OUT, "a") as f:
        f.write(msg + "\n")


def read(path):
    try:
        with open(path) as f:
            return f.read().strip()
    except OSError:
        return ""


def soc():
    d, name = {}, None
    for line in read("/sys/power/soc_sleep/stats").splitlines():
        if re.match(r"^[a-z]", line):
            name = line.split()[0]
        m = re.match(r"\s*Count\s*:\s*(\d+)", line)
        if m and name:
            d[name] = int(m.group(1))
    name = None
    for line in read("/sys/power/rpmh_stats/master_stats").splitlines():
        if re.match(r"^[A-Z]", line):
            name = line.strip()
        m = re.match(r"\s*Sleep Count:(0x[0-9a-f]+)", line)
        if m and name:
            d[name] = int(m.group(1), 16)
    return d


def irqs():
    d = {}
    for line in read("/proc/interrupts").splitlines()[1:]:
        p = line.split()
        for k in IRQS:
            if p and k in line:
                d[k] = d.get(k, 0) + sum(int(x) for x in p[1:] if x.isdigit())
    return d


def procs():
    hz = os.sysconf("SC_CLK_TCK")
    d = {}
    for p in glob.glob("/proc/[0-9]*/stat"):
        s = read(p)
        if not s:
            continue
        f = s[s.rindex(")") + 2:].split()
        d[p.split("/")[2]] = ((int(f[11]) + int(f[12])) * 1000 // hz, s[s.index("(") + 1:s.rindex(")")])
    return d


def usb():
    return read("/sys/class/power_supply/usb/online") == "1"


def run(cmd):
    subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=30)


def ofono(iface, prop, value):
    run(["dbus-send", "--system", "--print-reply", "--dest=org.ofono", "/ril_0",
         "org.ofono.%s.SetProperty" % iface, "string:" + prop, "variant:boolean:" + value])


def restore():
    run(["rfkill", "unblock", "bluetooth"])
    ofono("Modem", "Online", "true")
    time.sleep(5)
    ofono("ConnectionManager", "Powered", "true")
    run(USER + ["systemctl", "--user", "start", "fpd-unlockd.service"])


PHASES = [
    ("base", None),
    ("nofp", lambda: run(USER + ["systemctl", "--user", "stop", "fpd-unlockd.service"])),
    ("noradio", lambda: ofono("Modem", "Online", "false")),
    ("nobt", lambda: run(["rfkill", "block", "bluetooth"])),
    ("restored", restore),
]


def main():
    phases = [p for p in PHASES if ONLY is None or p[0] in ONLY or p[0] == "restored"]
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    open(OUT, "w").close()
    log("waiting for the cable to come out")
    while usb():
        time.sleep(5)
    time.sleep(20)  # let the unplug settle
    changed = False
    try:
        for name, action in phases:
            if usb():
                log("cable back in: stopping")
                break
            if action:
                action()
                changed = name != "restored"
            length = PHASE_S if name != "restored" else PHASE_S // 2
            log("== %s (%s)" % (name, time.strftime("%T")))
            s0, i0, p0, t0 = soc(), irqs(), procs(), time.monotonic()
            cur = []
            while time.monotonic() - t0 < length and not usb():
                time.sleep(10)
                c = read("/sys/class/power_supply/battery/current_now")
                cur.append(int(c) if c.lstrip("-").isdigit() else 0)
                s = soc()
                log("%s mA=%s vmin=%d vlow=%d MPSS=%d APSS=%d dpms=%s" % (
                    time.strftime("%T"), c, s.get("vmin", 0), s.get("vlow", 0),
                    s.get("MPSS", 0), s.get("APSS", 0), read("/sys/class/drm/card0-DSI-1/dpms")))
            s1, i1, p1, dt = soc(), irqs(), procs(), time.monotonic() - t0
            log("-- %s: %.0f s, current average %.0f (min %d, max %d)" % (
                name, dt, sum(cur) / max(len(cur), 1), min(cur or [0]), max(cur or [0])))
            log("   sleep counts per second: " + ", ".join(
                "%s %.2f" % (k, (s1[k] - s0.get(k, 0)) / dt) for k in sorted(s1)))
            log("   interrupts per second: " + ", ".join(
                "%s %.1f" % (k, (i1.get(k, 0) - i0.get(k, 0)) / dt) for k in IRQS))
            busy = sorted(((v[0] - p0.get(pid, (0, ""))[0], v[1]) for pid, v in p1.items()), reverse=True)[:6]
            log("   CPU ms: " + ", ".join("%s %d" % (n, ms) for ms, n in busy))
    finally:
        if changed:
            restore()
            log("restored after stopping early")
        log("done %s" % time.strftime("%T"))


main()
