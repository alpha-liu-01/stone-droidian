# Boot pieces

Nothing here builds a Droidian boot image yet. These are the two starting points.

## from-stone-ut/

The Ubuntu Touch port's initramfs and image scripts, copied unchanged from `stone-ut` `boot/ut-init/` at `5dec13f`. They boot Halium 14 on this phone today.

| File | Use for Droidian |
|---|---|
| `init` | Busybox init: finds userdata by `PARTNAME`, mounts it as the root filesystem, maps `super`, runs the vendor fixups, copies the overlay in, sets the clock, `switch_root`s. It carries the directory skeleton the Android 14 vendor ramdisk lacks, and the recovery branch. Reusable almost line for line. The UT-only parts are the `halium-overlay` path, the machine-info and sudoers clean-up, and the timekeeper file. |
| `stone-dynparts.py` | Reads liblp metadata for the booted slot and creates `/dev/mapper/<name><slot>` with `dmsetup`. Droidian's `mount-android` looks for `/dev/mapper/dynpart-vendor_b`, so either add the `dynpart-` prefix or let both names exist. Its own `parse-android-dynparts` reads metadata slot 0 only (seen in the api32 attempt). |
| `stone-vendor-fixups.py` | SHA-pinned patches of crDroid 14 vendor files: `vndservicemanager` without the SELinux aborts, CamX `MultiCameraEnable=FALSE`, `persist.vendor.camera.mapid=0`. Change its output directory to `/usr/lib/droid-vendor-overlay`. |
| `build-boot-image.sh` | Packs kernel `#21`, the initramfs, the overlay and UBports' recovery into a header v3 `boot.img`. The kernel command line it sets is the one this kernel needs: `rw splash selinux=0 security=apparmor apparmor=1 snd_usb_audio.index=-2,...`. |
| `init-disk`, `init-logs`, `stone-init-wrapper`, `reboot-bootloader.c` | Debug images: userdata as a USB disk, logs over USB serial, periodic log snapshots, reboot to the bootloader. Distribution-independent. |

## droidian-api32-attempt/

The first, failed attempt (Droidian 101 api32 root filesystem on the crDroid 16 vendor), from `stone-ut` `archive/droidian-init/`. The Android 16 workarounds (`libapexsupport`, the HAL wrappers, the linkerconfig replacement) were left out: they do not apply on the Android 14 vendor.

`init-patch` is still worth reading. It fixed generic Droidian root filesystem problems that will come back: `parse-android-dynparts` reading slot 0, missing `/android/*` directories, `lxc.arch = armhf`, the `libselinux_stubs.so` bind path, binder nodes inside the container `/dev`, volatile journald, and phosh only being pulled in by the hwcomposer unit. The USB NCM networking and offline openssh install that gave SSH on that attempt (`docs/roadmap-04-05.md` in stone-ut) are not in this archived copy; only the log filter still names `stone-usbnet`.
