#!/usr/bin/python3
"""Fixups for the booted slot's vendor partition (docs/roadmap-02-boot.md).

boot/init runs this every boot, chrooted in the Droidian root filesystem, as

    python3 -I - /android/vendor < vendor-fixups.py

after it has mounted dynpart-vendor<slot> on /android/vendor. The results go
to /usr/lib/droid-vendor-overlay, which lxc-android's mount-android.sh lays
over the container's /vendor (overlayfs, this directory on top).

Every patch is pinned to the SHA256 of the original file, so a different
vendor build is left alone. Each run first removes what an earlier run wrote,
so a vendor update cannot leave a stale patched copy behind. The patches are
stone-ut's boot/ut-init/stone-vendor-fixups.py, for crDroid 10.11
(Android 14).
"""
import hashlib
import os
import sys

OVERLAY = "/usr/lib/droid-vendor-overlay"
NOP = bytes.fromhex("1f2003d5")

# Binary patches. Off: Droidian handles this one its own way, and that is
# tried first. crDroid's vndservicemanager aborts in Access::Access() on
# CHECK(selinux_status_open(true) >= 0) and CHECK(getcon(...) == 0) when the
# kernel runs with selinux=0. droidian-quirks-api34 starts it with
# LD_PRELOAD=/vendor/lib64/libselinux_stubs.so (overlay
# etc/init/vndservicemanager.rc), which should make both calls succeed.
# stone-ut, which has no such .rc, NOPs the two checks instead. If
# vndservicemanager still aborts at stage 4, move this entry into PATCHES.
PATCHES_OFF = {
    "bin/vndservicemanager": {
        "sha256": "bf6653db5e1384920732aa2f64a0de2abc297341d4b7775f950d0556b21b4a4f",
        "nops": [
            (0x6128, "8001f837"),  # tbnz w0, #31 -> CHECK(selinux_status_open)
            (0x6134, "c0030035"),  # cbnz w0      -> CHECK(getcon)
        ],
    },
}
PATCHES = {}

# Text edits. CamX's logical multi-sensor cameras cannot work here: camera 0
# became wide + depth (real-time bokeh, Xiaomi AlgoControl aborts) or, with
# Xiaomi's role-ID mapping off, a wide + depth session whose preview showed
# the monochrome depth sensor. With MultiCameraEnable=FALSE the rear camera
# is the wide sensor alone. persist.vendor.camera.mapid=0 turns off Xiaomi's
# camera role-ID remapping (chxcameraidxiaomi.cpp, default "1"); tested
# together on Ubuntu Touch. build.prop only gives the default, a persisted
# value wins.
EDITS = {
    "etc/camera/camxoverridesettings.txt": {
        "sha256": "ee6e420d6aead61f34d9288d395bdbe92f041abdf487e7560cc58bf71bc5db6d",
        "replace": [("MultiCameraEnable=TRUE\n", "MultiCameraEnable=FALSE\n")],
    },
    "build.prop": {
        "append_if_missing": [("persist.vendor.camera.mapid=",
                               "persist.vendor.camera.mapid=0\n")],
    },
    # The Bluetooth UART. init.qcom.rc gives /dev/ttyHS0 to the HAL's user once,
    # at boot (chown bluetooth net_bt); no ueventd rule names it. Any later "add"
    # uevent for it (Andromeda's Android cold-booting, udevadm trigger) made
    # ueventd reset the owner to root, keeping group and mode. The HAL keeps the
    # port open, so nothing showed until Bluetooth was next turned on: the HAL got
    # "Permission denied" on ttyHS0, killed itself, and bluebinder spun at 100% of
    # a core in a restart loop (docs/roadmap-05-hardware.md, the Bluetooth switch).
    # The I/O scheduler. The vendor sets BFQ on every UFS LUN at boot. This kernel's BFQ
    # (5.4, CONFIG_BFQ_GROUP_IOSCHED) panicked the phone in bfq_bfqq_served() -> rb_next()
    # on a bad pointer during an fdatasync, while Andromeda's Android started (its per-
    # process cgroups come and go; BFQ's group handling in 5.4 has known use-after-free
    # bugs). mq-deadline instead. The slice_idle writes after it, BFQ-only, then fail
    # harmlessly.
    "etc/init/hw/init.qti.kernel.rc": {
        "sha256": "0c81eb3dd3052c3700ac4b17ac985204098adca9186f675718fb622aadde9957",
        "replace": [("/queue/scheduler bfq\n", "/queue/scheduler mq-deadline\n")],
    },
    "etc/ueventd.rc": {
        "sha256": "0c4efe443d0c57e192a5b3c0ee00843dc6a46bf62c9532122a60bfc3ca209fbc",
        "append_if_missing": [("/dev/ttyHS0 ",
                               "/dev/ttyHS0               0660   bluetooth  net_bt\n")],
    },
}

# Everything this script has ever written. None of these paths belongs to a
# package (droidian-quirks-api34 owns etc/init/*.rc and lib*/ there).
OUTPUTS = list(PATCHES_OFF) + list(PATCHES) + list(EDITS)


def write_overlay(rel, data, mode):
    out = os.path.join(OVERLAY, rel)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "wb") as f:
        f.write(data)
    os.chmod(out, mode)
    return out


def edit(rel, spec, vendor):
    src = os.path.join(vendor, rel)
    try:
        data = open(src, "rb").read()
    except OSError as e:
        print(f"{rel}: {e}, skipped")
        return
    if "sha256" in spec:
        digest = hashlib.sha256(data).hexdigest()
        if digest != spec["sha256"]:
            print(f"{rel}: sha256 {digest} is not the known build, skipped")
            return
    text = data.decode()
    for old, new in spec.get("replace", []):
        if old not in text:
            print(f"{rel}: {old.strip()!r} not found, skipped")
            return
        text = text.replace(old, new)
    for key, line in spec.get("append_if_missing", []):
        if not any(l.startswith(key) for l in text.splitlines()):
            text += ("" if text.endswith("\n") else "\n") + line
    out = write_overlay(rel, text.encode(), os.stat(src).st_mode & 0o7777)
    print(f"{rel}: edited -> {out}")


def patch(rel, spec, vendor):
    data = bytearray(open(os.path.join(vendor, rel), "rb").read())
    digest = hashlib.sha256(data).hexdigest()
    if digest != spec["sha256"]:
        print(f"{rel}: sha256 {digest} is not the known build, skipped")
        return
    for off, orig in spec["nops"]:
        if data[off:off + 4] != bytes.fromhex(orig):
            print(f"{rel}: unexpected bytes at {off:#x}, skipped")
            return
        data[off:off + 4] = NOP
    out = write_overlay(rel, bytes(data), 0o755)
    print(f"{rel}: patched {len(spec['nops'])} sites -> {out}")


def main():
    vendor = sys.argv[1] if len(sys.argv) > 1 else "/android/vendor"
    if not os.path.exists(os.path.join(vendor, "build.prop")):
        print(f"{vendor} has no build.prop; vendor left alone")
        return 1
    for rel in OUTPUTS:
        try:
            os.unlink(os.path.join(OVERLAY, rel))
        except FileNotFoundError:
            pass
    for rel, spec in PATCHES.items():
        patch(rel, spec, vendor)
    for rel, spec in EDITS.items():
        edit(rel, spec, vendor)
    return 0


if __name__ == "__main__":
    sys.exit(main())
