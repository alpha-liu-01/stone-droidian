#!/bin/sh
# Standby drain on stone-droidian with the screen off and the cable out
# (docs/roadmap-05-hardware.md item 16). Run on the phone as root.
# After stone-ut's tools/phone-debug/stone-suspend-test.sh.
#
#   sh stone-standby-test.sh start    (cable in; then unplug, screen off, leave it alone)
#   sh stone-standby-test.sh report   (cable back in: the log and what was busy)
#
# start: snapshots the counters to /root/stone-standby/start.txt and runs a
# logger (transient unit stone-standby-log) that appends a line every 10 s:
# seconds suspended so far (CLOCK_BOOTTIME minus CLOCK_MONOTONIC), suspend
# successes, the SoC's vmin and vlow counts (its deepest sleep states, which
# Qualcomm's idle power collapse reaches without a suspend), the battery's
# capacity, current and voltage, the cable, the display, and Wi-Fi. The
# logger runs in its own slice: mobile-power-saver freezes system.slice's
# services with the screen off, and thaws them only for 30 s every 5.5 min.
#
# report: the drain while unplugged (average current, capacity, charge
# counter), the vmin rate, and what changed most between start and end:
# interrupts, wakeup sources, CPU time per cgroup (services, apps, the
# Android container) and per process.
D=/root/stone-standby
B=/sys/class/power_supply/battery

snap() {
    python3 -I - <<'PY'
import glob, os, re, time
print("asleep_s %.1f" % (time.clock_gettime(time.CLOCK_BOOTTIME) - time.clock_gettime(time.CLOCK_MONOTONIC)))
print("mono_s %.1f" % time.clock_gettime(time.CLOCK_MONOTONIC))
for f in "success fail".split():
    print(f, open("/sys/power/suspend_stats/" + f).read().strip())
name = None
for line in open("/sys/power/soc_sleep/stats"):
    if re.match(r"^[a-z]", line):
        name = line.split()[0]
    m = re.match(r"\s*Count\s*:\s*(\d+)", line)
    if m and name:
        print("soc_%s_count %s" % (name, m.group(1)))
    m = re.match(r"\s*Accumulated Duration\(sec\)\s*:\s*(\d+)", line)
    if m and name:
        print("soc_%s_sec %s" % (name, m.group(1)))
for f in "capacity charge_counter voltage_now".split():
    print("bat_" + f, open("/sys/class/power_supply/battery/" + f).read().strip())
for w in sorted(glob.glob("/sys/class/wakeup/wakeup*")):
    try:
        print("wakeup\t%s\t%s" % (open(w + "/event_count").read().strip(), open(w + "/name").read().strip()))
    except OSError:
        pass
for line in open("/proc/interrupts").read().splitlines()[1:]:
    parts = line.split()
    if not parts:
        continue
    n = sum(int(p) for p in parts[1:] if p.isdigit())
    print("irq\t%d\t%s %s" % (n, parts[0].rstrip(":"), " ".join(p for p in parts[1:] if not p.isdigit())[-48:]))
for f in glob.glob("/sys/fs/cgroup/**/cpu.stat", recursive=True):
    rel = os.path.dirname(f)[len("/sys/fs/cgroup/"):]
    if rel.count("/") > 5:
        continue
    try:
        for line in open(f):
            if line.startswith("usage_usec"):
                print("cg\t%s\t%s" % (line.split()[1], rel or "/"))
    except OSError:
        pass
hz = os.sysconf("SC_CLK_TCK")
for p in glob.glob("/proc/[0-9]*/stat"):
    try:
        s = open(p).read()
    except OSError:
        continue
    comm = s[s.index("(") + 1:s.rindex(")")]
    f = s[s.rindex(")") + 2:].split()
    ticks = int(f[11]) + int(f[12])
    print("proc\t%d\t%s %s" % (ticks * 1000 // hz, p.split("/")[2], comm))
PY
}

case "${1:-}" in
start)
    rm -rf "$D"; mkdir -p "$D"
    snap > "$D/start.txt"
    systemctl stop stone-standby-log 2>/dev/null; systemctl reset-failed stone-standby-log 2>/dev/null
    systemd-run --slice=stone-test --unit=stone-standby-log --property=Restart=no /bin/sh -c "while :; do
        a=\$(python3 -c 'import time; print(\"%.0f\" % (time.clock_gettime(time.CLOCK_BOOTTIME) - time.clock_gettime(time.CLOCK_MONOTONIC)))')
        echo \"\$(date +%T) asleep_s=\$a success=\$(cat /sys/power/suspend_stats/success) vmin=\$(awk '/^vmin/ {f=1} f && /Count/ {sub(/.*:/, \"\"); print; exit}' /sys/power/soc_sleep/stats) vlow=\$(awk '/^vlow/ {f=1} f && /Count/ {sub(/.*:/, \"\"); print; exit}' /sys/power/soc_sleep/stats) cap=\$(cat $B/capacity) mA=\$(cat $B/current_now) cc=\$(cat $B/charge_counter) uV=\$(cat $B/voltage_now) status=\$(cat $B/status) usb=\$(cat /sys/class/power_supply/usb/online) dpms=\$(cat /sys/class/drm/card0-DSI-1/dpms) wlan0=\$(cat /sys/class/net/wlan0/operstate 2>/dev/null)\" >> $D/log.txt
        sleep 10
    done" >/dev/null
    echo "logging to $D/log.txt; now unplug the cable, turn the screen off and leave the phone alone"
    ;;
report)
    systemctl stop stone-standby-log 2>/dev/null
    snap > "$D/end.txt"
    python3 -I - "$D" <<'PY'
import re, sys
D = sys.argv[1]
rows = []
for line in open(D + "/log.txt"):
    t = line.split()[0]
    kv = dict(p.split("=", 1) for p in line.split()[1:] if "=" in p)
    rows.append((t, kv))
off = [kv for t, kv in rows if kv.get("usb") == "0"]
offt = [t for t, kv in rows if kv.get("usb") == "0"]
print("== log: %d lines, %d unplugged (%s to %s)" % (len(rows), len(off), offt[0] if offt else "-", offt[-1] if offt else "-"))
if off:
    ua = [int(kv["mA"]) for kv in off]
    # kernel #21 reported current_now in mA and charge_counter in mAh;
    # #23 and later in µA and µAh, as the ABI says
    unit = 1000 if any(abs(u) > 5000 for u in ua) else 1
    print("current samples while unplugged (only while awake): average %d mA, min %d, max %d" % (
        sum(ua) / len(ua) / unit, min(ua) / unit, max(ua) / unit))
    if "cc" in off[0]:
        def secs(t):
            h, m, s_ = (int(x) for x in t.split(":"))
            return h * 3600 + m * 60 + s_
        wall = (secs(offt[-1]) - secs(offt[0])) % 86400
        dcc = int(off[0]["cc"]) - int(off[-1]["cc"])
        ccunit = 1000 if int(off[0]["cc"]) > 100000 else 1
        if wall:
            print("from the charge counter: %.1f mAh in %d s, %.1f mA on average (counter step 1 mAh)" % (
                dcc / ccunit, wall, dcc / ccunit * 3600 / wall))
    print("capacity %s%% -> %s%%, voltage %d -> %d mV" % (off[0]["cap"], off[-1]["cap"], int(off[0]["uV"]) / 1000, int(off[-1]["uV"]) / 1000))
    secs = 10 * (len(off) - 1)
    if secs:
        for k in ("vmin", "vlow", "asleep_s", "success"):
            print("%s: %s -> %s (%.2f per second)" % (k, off[0][k], off[-1][k], (int(off[-1][k]) - int(off[0][k])) / secs))
    dpms = sorted(set(kv["dpms"] for kv in off)); wl = sorted(set(kv["wlan0"] for kv in off))
    print("display while unplugged: %s; wlan0: %s" % (", ".join(dpms), ", ".join(wl)))

def load(p):
    kv, tabs = {}, {}
    for line in open(p):
        line = line.rstrip("\n")
        if "\t" in line:
            k, n, name = line.split("\t", 2)
            tabs.setdefault(k, {})[name] = int(n)
        else:
            k, v = line.split(" ", 1)
            kv[k] = v
    return kv, tabs
a, ta = load(D + "/start.txt")
b, tb = load(D + "/end.txt")
span = float(b["mono_s"]) - float(a["mono_s"])
print("== counters over the whole run (%.0f s, cable in and out)" % span)
for k in sorted(b):
    if k != "mono_s" and k in a and a[k] != b[k]:
        print("%s: %s -> %s" % (k, a[k], b[k]))
for k, title, unit in (("irq", "interrupts", ""), ("wakeup", "wakeup sources", ""),
                       ("cg", "CPU time per cgroup", "ms"), ("proc", "CPU time per process", "ms")):
    x, y = ta.get(k, {}), tb.get(k, {})
    if k == "proc":
        # by pid: a kernel worker's name changes with the work it runs
        x = {n.split(" ", 1)[0]: v for n, v in x.items()}
        names = {n.split(" ", 1)[0]: n for n in y}
        y = {names[pid]: v for pid, v in ((n.split(" ", 1)[0], v) for n, v in y.items())}
        x = {names[pid]: v for pid, v in x.items() if pid in names}
    div = 1000 if k == "cg" else 1
    d = sorted(((y[n] - x.get(n, 0)) // div, n) for n in y if y[n] > x.get(n, 0))
    if k == "cg":
        # leaves only: a cgroup's time includes its children's
        names = [n for _, n in d]
        d = [(v, n) for v, n in d if not any(m.startswith(n + "/") for m in names)]
    print("== %s (top 15%s)" % (title, ", " + unit if unit else ""))
    for v, n in sorted(d, reverse=True)[:15]:
        print("%8d  %s" % (v, n))
PY
    ;;
*)
    sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//'; exit 1 ;;
esac
