# Boot pieces

Stage 2 (`docs/roadmap-02-boot.md`): header v3 boot images for `boot_b`, with kernel `#21` and an init that builds Droidian's mount layout. `sh boot/build.sh` writes them to the build drive (`out/boot/`). It flashes nothing.

| File | What it is |
|---|---|
| `init` | The normal init. It mounts userdata (the Droidian root filesystem itself) and builds the layout Droidian's own initramfs leaves for systemd: the Halium image on `/var/lib/lxc/android/rootfs`, `/android` and `/android/data` binds, `super` mapped as `dynpart-*` for the booted slot, vendor on `/android/vendor`. It also writes the vendor fixups, installs the kernel's modules to `/lib/modules/stone`, grows the filesystem once and sets the clock, then `switch_root`s to systemd. It keeps stone-ut's recovery branch and USB serial failure report. Logs go to `/var/log/stone/`. |
| `vendor-fixups.py` | SHA-pinned crDroid 14 vendor fixes (CamX single camera, camera role-ID mapping off; `mq-deadline` instead of BFQ and a `ueventd.rc` rule for the Bluetooth UART, for Android apps), written to `/usr/lib/droid-vendor-overlay`. stone-ut's `vndservicemanager` patch is in the file but off: Droidian's `LD_PRELOAD` stub is tried first. |
| `init-trace` | `boot-droidian-trace.img`: PID 1 wrapper that snapshots logs to `/var/log/stone/live` and reboots to the bootloader after 20 minutes. |
| `init-logs` | `boot-droidian-logs.img`: report, dmesg and pstore over a USB serial gadget. |
| `init-disk` | `boot-droidian-disk.img`: journal dumped to text, then userdata as a read-only USB disk; ejecting it reboots to the bootloader. |
| `reboot-bootloader.c` | Static, no libc; used by the trace and disk images. |
| `build.sh` | Builds the four images from pinned stone-ut binaries: kernel `#21`, busybox, `hci_vhci.ko`, `ntsync.ko`, and the recovery ramdisk from stone-ut's flashed boot image. Reproducible. |
| `test.sh`, `test/` | Off-device check: boots the built ramdisk in debos' fakemachine VM against a GPT test disk (the stage 1 image as userdata, a liblp `super` with crDroid's real vendor and odm), then runs Droidian's `android-mount` step on the result. |

## from-stone-ut/

The Ubuntu Touch port's initramfs and image scripts, copied unchanged from `stone-ut` `boot/ut-init/` at `5dec13f`, for reference. `init`, `init-*`, `stone-init-wrapper` and `stone-vendor-fixups.py` above are derived from them; `stone-dynparts.py`'s liblp parsing now lives in `rootfs/overlay/usr/lib/stone/parse-android-dynparts`.

## droidian-api32-attempt/

The first, failed attempt (Droidian 101 api32 root filesystem on the crDroid 16 vendor), from `stone-ut` `archive/droidian-init/`. The Android 16 workarounds (`libapexsupport`, the HAL wrappers, the linkerconfig replacement) were left out: they do not apply on the Android 14 vendor.

Its init loop-mounted a `rootfs.img` and did none of the Android mounts Droidian's initramfs does, which is where several of its root filesystem problems came from (missing `/android/*`, the `libselinux_stubs.so` bind source). `init-patch` patched those inside the root filesystem. The USB NCM networking and offline openssh install that gave SSH on that attempt (`docs/roadmap-04-05.md` in stone-ut) are not in this archived copy.
