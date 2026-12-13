# Stage 2: the boot image

Stage 2 of the route in `docs/feasibility.md`. Build the `boot_b` image that starts the stage 1 root filesystem: kernel `#21` and an init. The stage ends with the images on disk and checked off the device. Nothing is flashed, nothing is rebooted, and the phone is not touched.

The sources are in `boot/` (`boot/README.md`). Outputs go to the build drive, `/run/media/alpha/YMTC/stone-droidian-build/out/boot/`, not to git.

## Decisions

- **Our own init, not Droidian's initramfs.** Upstream's boot ramdisk is `linux-initramfs-halium-generic` (source `initramfs-tools-halium`). We use stone-ut's init instead, and give it the mount layout that Droidian's initramfs leaves for systemd (item 1). Droidian's initramfs looks for the root filesystem as LVM or a `rootfs.img` inside userdata, but stage 1 made userdata the root filesystem itself, as on UT. It also loads `/lib/modules/modules.load`, which here would be the vendor ramdisk's modules for the stock GKI kernel, not for kernel `#21`. And it has no failure report a phone without a console can show. stone-ut's init has booted this kernel, vendor_boot and Halium image every day since November.
- **Kernel `#21` as built for stone-ut, unchanged.** It is the binary UT runs (`Image-21`, pinned by SHA256), with the same command line, so stage 3 changes nothing below the init. It is not rebuilt: the first Droidian attempt reached ssh with systemd 257 on this kernel family, and nothing found in item 1 needs a config change. Item 2 lists what might need one later.
- **vendor_boot, dtbo and vbmeta stay as they are.** They are crDroid 14's, as on UT.
- **Upstream first, here too.** Where Droidian already handles something, its way is tried before stone-ut's: `vndservicemanager` starts with Droidian's `LD_PRELOAD` stub, and stone-ut's binary patch stays in the fixups file, switched off.
- **Keep the debug images** (trace, logs, disk). They are how stage 3 and 4 failures get diagnosed without a console.
- **Test off the device first** (item 4). The init runs in debos' fakemachine VM, against a disk shaped like this phone's.

## 1. What the root filesystem expects from the boot stage

Goal: know exactly what Droidian's initramfs does before systemd starts, so that our init leaves the same state.

### Planned steps

1. Fetch `initramfs-tools-halium` from the 101 snapshot and read `scripts/halium`.
2. Read what runs after it in the root filesystem: `android-mount.service` (`/usr/lib/lxc-android/mount-android` and `mount-android.sh`), the container config, `pre-start.sh`.
3. Write down each step and what our init does in its place.

### Implementation notes

`initramfs-tools-halium` 2025.04.11.0+git20250411210410.e515727 (the 101 snapshot's, SHA256 `a1bbe7fe…12c4`). For a Halium 9+ `android-rootfs.img` its `mountroot` takes the "Normal boot" branch with the image in "rootfs" mode:

| Droidian's initramfs | stone's `boot/init` |
|---|---|
| Finds userdata by name, or `datapart=` | `PARTNAME=userdata` from sysfs, as on UT |
| `e2fsck -y`, then `resize_userdata_if_needed` (grows the filesystem when the partition is >10 MB larger) | No fsck: the ext4 journal replays at mount. Online `resize2fs` when the partition is >64 MiB larger than the filesystem: once, on the first boot |
| Root filesystem: the `droidian-rootfs` LV, or `rootfs.img` in userdata | userdata is the root filesystem |
| `/userdata` = the userdata partition | `/userdata` is a plain directory on the root filesystem, so still persistent |
| Halium image loop-mounted read-only on `/var/lib/lxc/android/rootfs` | same |
| `/android` = bind of that image | same |
| `/android/data` = bind of `/userdata/android-data`; `/data` → `/android/data` | same (the `/data` symlink is already in the image) |
| `/android/system` = bind of the image's `/system` | same |
| `super` mapped with Droidian's `parse-android-dynparts` (metadata slot 0) on a read-only loop | stone's `parse-android-dynparts` (booted slot; stage 1 item 3), the root filesystem's `dmsetup` through `chroot`, without udev |
| vendor and vendor_dlkm mounted read-only, then moved to `/android/vendor` and `/android/vendor_dlkm` | mounted there directly |
| `set_halium_version_properties`: legacy per-file `persist.halium.*` properties, all "unknown" without a `channel.ini` | skipped |
| `mount_android_partitions` on the image's `/fstab*` | nothing to do: the Halium 14 image has no fstab at its root |
| `process_bind_mounts` | nothing to do: Droidian has no `/etc/system-image/writable-paths` |
| Halium overlay, `70-<device>.rules`, `/lib/modules` from the image | none apply: no `/system/halium`, no `lxc-android-config`, no `/system/lib/modules` in this image |
| `load_kernel_modules` from the ramdisk's `modules.load` | not done, as on UT (the vendor ramdisk's modules are for the stock kernel) |
| Recovery: `/ramdisk-recovery.img` present and no `androidboot.force_normal_boot=1` | same, with stone-ut's recovery ramdisk |
| Charger mode: reboots (API ≥ 26) | boots normally, as on UT |

What runs later, in the root filesystem, is unchanged upstream code. `android-mount.service` (`mount-android.sh`, lxc-android 1:40):

- maps `super` again from `/dev/disk/by-partlabel/super`. Everything is already mapped, so stone's tool prints an empty table and `dmsetup` refuses it. That costs one error line in the journal; upstream devices get the same, because their initramfs maps first too.
- skips the vendor search, because `/vendor/build.prop` exists (`/vendor` → `/android/vendor`);
- binds `/vendor` into the container, then lays `/usr/lib/droid-vendor-overlay` over it;
- reads the vendor's `fstab.default`: `odm` (logical), `/metadata`, `/mnt/vendor/persist`, and `modem`, `dsp` and `bluetooth` into `/vendor/firmware_mnt`, `/vendor/dsp` and `/vendor/bt_firmware`. Its `find_partition_path` looks only under `/dev/disk/by-*`. So the init adds `/dev/disk/by-name/<name>` → `../../mapper/dynpart-<name>` for each mapped partition. These are plain symlinks in devtmpfs, so they survive `switch_root`, and udev does not remove links it did not create. The stage 1 udev rule (`61-stone-dynparts.rules`) stays: it covers `change` events later.
- mounts a tmpfs on `/apex` and runs `droidian-apex mount --all`.

The `ExecStartPost` from `droidian-quirks-api34` binds `/android/system/lib64/libselinux_stubs.so` (present in the Halium 14 image) over the container's vendor copy. On the first attempt this failed, because nothing had mounted `/android/system` (stage 1 item 3's list, "the `libselinux_stubs.so` bind path"). With this init it has a source.

Droidian ships UBports' `timekeeper` too (`timekeeper.service`, offset in Android's `/data/time/timekeep`). So stone-ut's early clock setting carries over, reading `/userdata/android-data/time/timekeep`.

**Correction to stage 1.** Stage 1's fixes 2 and 4 created `/android/*` directories in the root filesystem, and noted `/android/data` as persistent there. With this init, `/android` is a bind of the Halium image. Those directories are hidden under it and only matter if the image is missing. Android's `/data` is `/userdata/android-data`.

### Events

- Fetched and unpacked `initramfs-tools-halium` and `flash-bootimage` from the 101 snapshot, and read `scripts/halium` and the lxc-android scripts in the stage 1 image.
- Checked the Halium 14 image's root: `system`, `vendor`, `odm`, `vendor_dlkm`, `apex`, `metadata`, `data` and `cache` are directories, and `persist` → `/mnt/vendor/persist`. `/system/lib64/libselinux_stubs.so` exists. There is no `/system/halium` and no root `fstab`.
- Read crDroid 14's vendor `etc/fstab.default` from stone-ut's stock `vendor.img`.

## 2. Inputs

Goal: every binary in the image comes from a known build.

### Planned steps

1. Take kernel `#21`, busybox and the two out-of-tree modules from the stone-ut checkout, and pin each one's SHA256.
2. Take the recovery ramdisk out of the stone-ut boot image that is flashed on the phone now.
3. Check what the kernel offers systemd 257.

### Implementation notes

All of these come from `$STONE_UT` (default `~/Documents/GitHub/stone-ut`), checked by `boot/build.sh`:

| Input | Path in stone-ut | SHA256 |
|---|---|---|
| Kernel `#21` (5.4.283, clang 21, `Sat Dec 12 23:10:50 EST 2026`) | `out/halium14/Image-21` | `cb6a301d…5c18` |
| busybox 1.37.0 (Alpine `busybox-static`, aarch64) | `third_party/busybox-aarch64/busybox` | `999cb969…6d22` |
| `hci_vhci.ko` (bluebinder) | `kernel/build-14/drivers/bluetooth/hci_vhci.ko` | `570d6044…2d2b` |
| `ntsync.ko` | `kernel/build-14/ntsync/ntsync.ko` | `b8da8586…5f35` |
| stone-ut's flashed boot image, kernel `#21` (stone-ut `docs/roadmap-release.md` item 21) | `out/halium14/boot-ut-b9d58a69.img` | `b9d58a69…94ed` |
| its `/ramdisk-recovery.img`: UBports' unified recovery with stone-ut's `ut-recovery` merged | extracted at build time | `cd3d7536…b2ef` |

- The kernel inside `boot-ut-b9d58a69.img` is byte-identical to `Image-21`, and its init to `boot/from-stone-ut/init`.
- Both modules carry vermagic `5.4.283~positron/42e99ef7 SMP preempt mod_unload modversions aarch64`, the kernel's own release string. UT runs them with this kernel.
- The recovery ramdisk does not mount userdata (`ro.ubuntu.recovery.fakecache=false`), so it is as safe for a Droidian userdata as for a UT one.
- `reboot-bootloader` is built with stone-ut's `gcc-13.3.0-nolibc` aarch64 toolchain, as before.

The kernel against systemd 257: cgroup v2, `DEVTMPFS`, `FHANDLE`, `NAMESPACES`/`USER_NS`, `SECCOMP_FILTER`, `BPF_SYSCALL`, `CGROUP_BPF`, `INOTIFY_USER`, `BINDERFS`, `OVERLAY_FS`, `EROFS_FS`, `BLK_DEV_DM` and `BLK_DEV_LOOP` are all built in. Missing: `AUTOFS4_FS`, `TMPFS_POSIX_ACL` and `TMPFS_XATTR`. systemd boots without them. Without tmpfs ACLs, udev's `uaccess` cannot add ACLs to `/dev` nodes. phoc gets input devices from logind, and the Android nodes get their modes from lxc-android's udev rules, so this should not matter. If stage 4 shows a device the user session cannot open, `TMPFS_POSIX_ACL` is the first candidate for a kernel `#22`.

### Events

- Extracted `ramdisk-recovery.img` from `boot-ut-b9d58a69.img` and compared the kernel and init with the pinned copies.

## 3. The init and the debug images

Goal: `boot/init` builds item 1's layout, and the debug images work with a Droidian root filesystem.

### Planned steps

1. Start from stone-ut's `init` and keep what is distribution-independent: the mount points the Android 14 vendor ramdisk lacks, the recovery branch, the USB serial failure report, the boot-mode log, the clock.
2. Drop what is UT-only: the `halium-overlay` copy, the overlay file list, the machine-info clean-up, the sudoers file.
3. Add item 1's layout, the vendor fixups, the filesystem resize and the module install.
4. Adapt `init-disk`, `init-logs` and the trace wrapper.
5. Write `boot/build.sh`.

### Implementation notes

`boot/init`, in order:

1. Mounts `/proc`, `/sys`, devtmpfs and devpts.
2. Recovery branch, unchanged from stone-ut.
3. Finds `userdata` and `super` by `PARTNAME`, and reads `androidboot.slot_suffix`. Mounts userdata on `/newroot`. Missing userdata, a missing `/sbin/init` or a missing `python3` is fatal.
4. Appends to `/var/log/stone/boot-modes.log`: boot mode, slot, PMIC power-on reason; 50 lines kept.
5. Moves `/proc`, `/sys` and `/dev` into `/newroot`. From here on, the work runs in the root filesystem through `chroot`, with util-linux `mount`, `dmsetup`, e2fsprogs and python3, and the same paths Droidian uses. `log` and `fail` follow the move. A failure still produces the USB serial report.
6. Grows the filesystem online with `resize2fs` if the partition is more than 64 MiB larger (log: `/var/log/stone/resize2fs.txt`).
7. Item 1's layout. The `dmsetup` output goes to `/var/log/stone/dynparts.txt`.
8. Runs `vendor-fixups.py` (piped to `python3 -I -`, so nothing is copied into the root filesystem). Its log goes to `/var/log/stone/vendor-fixups.txt`.
9. Copies the two modules to `/usr/lib/modules/stone/` if they differ. `carryover/`'s `stone-vhci.service` and `stone-ntsync.service` load them from `/lib/modules/stone`.
10. For the trace image: installs busybox, `init-trace` and `reboot-bootloader` in `/stone`, and switches to `/stone/init-trace`. Otherwise it removes `/stone`.
11. Sets the clock to RTC + timekeeper offset, if the result is after 2020.
12. Saves its report and dmesg to `/var/log/stone/initramfs-{report,dmesg}.txt`, then `switch_root /newroot /sbin/init`.

`boot/vendor-fixups.py` is stone-ut's script with the vendor directory as an argument and `/usr/lib/droid-vendor-overlay` as its output. Each run first deletes what it wrote before, so a vendor update leaves no stale patched copy. Active: CamX `MultiCameraEnable=FALSE` and `persist.vendor.camera.mapid=0`. Off: the `vndservicemanager` NOPs (see Decisions).

The debug images:

- `init-disk`: dumps the journal to `/var/log/stone/disk-boot/`, then exports userdata read-only as a USB disk.
- `init-logs`: report, dmesg and pstore over USB serial.
- `init-trace`: snapshots to `/var/log/stone/live`. It adds the mount table, the `/dev/disk/by-name` links, and the status of `android-mount`, `lxc@android`, the hwcomposer service and `phosh`.

USB IDs and serial markers are unchanged from stone-ut, apart from the names (`stone-droidian`, `STONE-DROIDIAN-…`).

`boot/build.sh [boot|trace|logs|disk|all]`:

- checks the pinned inputs;
- builds the ramdisk with fakeroot: `/dev/console` and `/dev/null`, root-owned, fixed times, `cpio --reproducible`, legacy LZ4;
- packs header v3 with stone-ut's offsets: base 0, kernel 0x8000, ramdisk 0x01000000, tags 0x100, page 4096, OS 14.0.0 / 2024-12;
- refuses anything over the 128 MiB `boot_b`.

The command line is UT's: `rw splash selinux=0 security=apparmor apparmor=1 snd_usb_audio.index=-2,…`, plus `printk.devkmsg=on` for the trace image. AppArmor stays enabled in the kernel, but Droidian masks `apparmor.service` and `droidian-quirks-device` disables it for LXC, so no profiles load. Two builds give byte-identical images.

### Events

- Wrote `boot/init`, `boot/vendor-fixups.py`, `boot/init-{disk,logs,trace}` and `boot/build.sh`, and built all four images.
- The first two builds differed. The cause was file times and inode numbers in the cpio. Fixed with `touch -d @SOURCE_DATE_EPOCH` and `cpio --reproducible`, then checked that two builds match.

## 4. Off-device test

Goal: run `boot/init`, as it is in the built image, as far as `switch_root` against a disk shaped like this phone's. Then run Droidian's `android-mount` step on the result. Find what breaks before the phone does.

### Planned steps

1. Make a GPT test disk with `super` and `userdata` partitions. `userdata` is the stage 1 image with free space after it. `super` is liblp metadata with crDroid 14's real vendor and odm in slot `_b`, plus decoys.
2. Boot the ramdisk in an x86_64 VM, with arm64 code through qemu-user. No root on the host, and no change to the host's binfmt.
3. Normal boot twice (the second boot sees the first one's state), then a recovery boot.
4. After each normal boot, run `/usr/lib/lxc-android/mount-android` and the `libselinux_stubs.so` bind as systemd would, and record the mounts.

### Implementation notes

`sh boot/test.sh` (about 45 s once the disk exists). Files: `boot/test/make-disk.py`, `boot/test/vm-test.sh`, `boot/test/boot-test.yaml`. Results go to `$STONE_BUILD/boot-test/results/`.

- **The test disk** (`make-disk.py`): `super` 1016 MiB and `userdata` (the image plus 2 GiB), copied with `copy_file_range`, so the 4.8 GiB image is reflinked on btrfs, not written. Metadata slot 0 is a stale `_a` layout. Slot 1 has `system_b`, `vendor_b` (crDroid 14's `vendor.img`, from stone-ut's `out/halium14/stock/`), `odm_b`, a `vendor_b-cow` snapshot and an empty `product_b`.
- **The VM**: debos' fakemachine (`godebos/debos`, kernel 6.12), with a recipe made of a single host-side `run` action. `vm-test.sh` registers `qemu-aarch64` from the image's own `binfmt.d` entry, inside the VM only. It attaches the disk with `losetup -P`; the partitions get their GPT names as `PARTNAME`, as on the phone.
- **The init under test**: the ramdisk from `out/boot/boot-droidian.img`, unpacked into a tmpfs and run with `unshare -m chroot`. Three lines differ: a bind of a fake `/proc/cmdline`, and the two `exec switch_root` lines replaced by a script that records the state. The fake command line is `androidboot.force_normal_boot=1 androidboot.slot_suffix=_b androidboot.mode=normal`; the recovery run leaves out `force_normal_boot`.
- Differences from the phone: the VM kernel (6.12, no `cpuset` cgroup v1, so `mount-android`'s `/dev/cpuset` mount fails in the test only); no `metadata`, `persist`, `modem`, `dsp` or `bluetooth` partitions on the test disk, so those fstab entries are skipped; no SELinux, no binder.

### Results

The last run is 2026-12-13, about 37 s, with the stage 1 image rebuilt with e2fsprogs (SHA256 `27ecd3b7…`). Its results are in `boot-test/results/`.

**normal1** (first boot):
- The init exits as far as `switch_root /sbin/init`. It found `userdata` and `super` by `PARTNAME`, slot `_b`.
- `parse-android-dynparts` read metadata slot 1 and mapped `dynpart-system_b`, `dynpart-vendor_b` and `dynpart-odm_b`. It skipped `vendor_a`, the `-cow` and the empty `product_b`. `/dev/disk/by-name/{system_b,vendor_b,odm_b}` link to them.
- vendor came from `dynpart-vendor_b`. `vendor_dlkm` was not mounted, because the test `super` has none.
- The vendor fixups found the camx file with the expected SHA, which shows the stock `vendor.img` is the phone's build. They wrote `MultiCameraEnable=FALSE` and `persist.vendor.camera.mapid=0` into `/usr/lib/droid-vendor-overlay`. The container's `/vendor` shows the overlay's camx file.
- `hci_vhci.ko` and `ntsync.ko` were installed to `/usr/lib/modules/stone/`. The clock was set from the RTC plus the timekeep offset (0).
- Mounts, as designed: userdata rw on `/`; the Halium image ro on `/var/lib/lxc/android/rootfs`; its bind on `/android`, plus `/android/system`; `/userdata/android-data` on `/android/data`; vendor ro on `/android/vendor`.

**Resize.** The partition is 2 GiB larger than the filesystem, so the init ran `resize2fs`. It failed with "Kernel does not support online resizing". That is the test, not the init: the arm64 `resize2fs` runs under qemu-user here, and qemu-user doesn't pass ext4's resize ioctls on. To show this, `vm-test.sh` runs the same arm64 binary on the mounted filesystem (same error), then the VM's own x86 `resize2fs` 1.47.2. The second one grew it online from 1238528 to 1762816 blocks.
- On the phone the binary runs natively, and 5.4 has had `EXT4_IOC_RESIZE_FS` since 3.3.
- The image has 302 reserved GDT blocks. That is room for about 4.8 TiB, far more than userdata.
- A failed resize is logged and the boot goes on.

**`mount-android`**, as `android-mount.service` runs it, with systemd's `PATH`:
- vendor bind and the vendor overlay are in place.
- From the vendor `fstab.default`, `odm` was mounted from `/dev/disk/by-name/odm_b`. This is the partition the first attempt never mounted. The fstab lists `odm` twice (erofs and ext4), so the second mount fails with "Can't open blockdev"; that is harmless. `metadata`, `persist`, `modem`, `dsp` and `bluetooth` were skipped because the test disk doesn't have them.
- tmpfs on `/apex` and `droidian-apex mount --all`. In the root filesystem `/apex` is a symlink to `/android/apex` (inside the Halium image bind), so the tmpfs lands there.
  - 10 APEXes, 20 mounts (each as its name and its `name@version`): adbd, conscrypt, hardware.cas, i18n, media, media.swcodec, mediaprovider, os.statsd, runtime, vndk.v34.
  - `com.android.vndk.v34/lib64` has 120 files.
- `mount-android` maps `super` again. The stone wrapper skips partitions that are already mapped and prints an empty table, so nothing changes. `/dev/cpuset` fails because the VM kernel has no cpuset cgroup v1; this happens only in the test.
- The `libselinux_stubs.so` bind (droidian-quirks-api34's `ExecStartPost`) exits 0.

**normal2** (second boot, after normal1's state and the resize): the same mounts as normal1, line for line. No resize (no gap). The fixups ran again from scratch and gave the same output.

**recovery** (no `force_normal_boot`): it unpacked `/ramdisk-recovery.img` and would `switch_root /recovery /init` (→ `/system/bin/init`, 2553528 bytes, 235 lines of `prop.default`).

**After all three:** `e2fsck -fn` on userdata is clean (82065/440640 files, 1023303/1762816 blocks).

### Events

- First run: the test disk script failed three times before running. miniforge's Python has no `os.copy_file_range`, so it now uses `/usr/bin/python3`. A copy across filesystems gives `EXDEV`, so there is now a sparse fallback. debos wanted the script executable.
- First full run: everything above, except that the resize was skipped with an empty `dumpe2fs` result. Droidian's root filesystem has no e2fsprogs at all; Droidian keeps it in its initramfs, which we don't use. Fixed in stage 1: `setup-stone.sh` installs `e2fsprogs`, and the image was rebuilt (`roadmap-01-rootfs.md`, item 5 update). That rebuild took 93 min, nearly all of it downloading from `releases.droidian.org` at 120–240 kB/s. Rootfs builds now go through a local apt-cacher-ng (`rootfs/apt-cache.sh`, stage 1 item 1 update).
- The first run also showed three test-only problems, now fixed in `vm-test.sh`:
  - the init's `PATH=/bin` hid `parse-android-dynparts` and `dmsetup` from `mount-android`; the test now passes systemd's `PATH`;
  - `date` isn't a busybox applet;
  - the `/apex` listing followed the absolute symlink outside the chroot.
- Second run: the resize ran and failed under qemu-user. The two extra `resize2fs` runs above show why.
- Reading `flash-bootimage` for the risks below led to a new stage 1 overlay file, `/etc/flash-bootimage/99-stone-no-flash` (`FLASH_BOOTIMAGE=no`). It is in `rootfs/overlay/`, so it goes into the next rootfs build; the current image doesn't have it.

## 5. The images

Goal: the images stage 3 flashes, with what is known and what isn't.

`/run/media/alpha/YMTC/stone-droidian-build/out/boot/`, built by `sh boot/build.sh all` (`SOURCE_DATE_EPOCH` 1797120000). Two builds gave the same bytes, and the e2fsprogs change didn't touch them.

| Image | Bytes | SHA256 | Use |
|---|---|---|---|
| `boot-droidian.img` | 65232896 | `3971221e4da74bb30e4944710f4c29354038a05db1e11ee51c1c2bca618bc37c` | normal boot |
| `boot-droidian-trace.img` | 65236992 | `d940237c5c1ea1734b49315ce2828c1bcc4487f194e342577a6573b96b309f20` | normal boot, with `/stone/init-trace` logging systemd's progress to `/var/log/stone/live` |
| `boot-droidian-logs.img` | 48885760 | `112ea0f97231707ab7ff3cfee07a9a781bd0b68c2da8566c7a7e5322e1fcbd1b` | one-shot: tries the userdata mount, then sends that result, this boot's kernel log and the previous boot's pstore over USB serial (`boot-log`), every 3 s |
| `boot-droidian-disk.img` | 48885760 | `f2a42313e166185edd50312681e26abd9bb22c8889ad0e771bc381b55b63ad4b` | one-shot: replays the journal, writes the systemd journal as text to `/var/log/stone/disk-boot`, then exports userdata read-only as a USB disk; ejecting it reboots to the bootloader |

The root filesystem these go with is `out/stone-droidian-rootfs.img`, SHA256 `27ecd3b7b5dfd40c27843a9a21081fcac3d2a65efad078252e7b1b3847df05ec`. Nothing was flashed, and the phone was not touched.

**Not tested here, only on the phone (stages 3 and 4):**
- kernel `#21` with this init and crDroid's vendor_boot, on the real `super` and userdata;
- a native online `resize2fs` from 4.8 GiB to the full partition;
- udev, systemd 257 and everything after `switch_root`: lxc and the Android container, binder, SELinux stubs, hwcomposer, phosh;
- the vendor fstab's `metadata`, `persist`, `modem`, `dsp` and `bluetooth` mounts;
- the USB failure report (`fail()`), which only shows when something is wrong.

**Risks to keep in mind:**
- **flash-bootimage.** It is installed (Droidian's base pulls it in). It writes `boot`, `dtbo` and `vbmeta` with `dd` and switches slots, if a kernel package supplies `/lib/flash-bootimage/<version>.conf` with `FLASH_BOOTIMAGE=yes`. Droidian's build sets `FLASH_BOOTIMAGE=no` while it builds and removes that setting in `polish.yaml`, so the current image has no guard.
  - Until the next rootfs build carries `99-stone-no-flash`, never install a `linux-*` kernel or bootimage package on the phone.
  - After it, still don't.
- **droidian-encryption-service** ships an initramfs-tools hook. It only matters to Droidian's initramfs, which isn't used, so it is harmless here.
- **Slot.** The init reads `androidboot.slot_suffix` and maps that slot. These images are for `boot_b` on a phone booting slot `_b`, as on UT. Flashed to `boot_a`, the init would look for `_a` partitions.
- **Clock.** If the RTC reads before 2020 and timekeep has no offset, the clock isn't set. Then TLS and apt fail until NTP corrects it.
