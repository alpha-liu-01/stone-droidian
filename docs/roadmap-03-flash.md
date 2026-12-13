# Stage 3: flash and first boot

Stage 3 of the route in `docs/feasibility.md`: put the stage 1 root filesystem on `userdata` and the stage 2 boot image on `boot_b`, and boot it. Nothing in `super`, `vendor_boot`, `dtbo` or `vbmeta` changes.

## Decisions

- **No backup of the Ubuntu Touch userdata.** The user decided this (2026-12-13). UT had 82 GB in `/home/phablet`. To get back to UT, flash `stone-ut/out/halium14/userdata-ut.img` (the 2026-11-09 image) and a `boot-ut` image. That gives a fresh UT, not the previous state.
- **Flash `boot_b` by name**, not `boot`. These images are made for slot `_b`. The phone booted `_b` under UT (`androidboot.slot_suffix=_b`, kernel `5.4.283~positron/42e99ef7`, checked over adb before flashing).
- **The trace image first** (`boot-droidian-trace.img`). It boots the same as the normal image, and it also:
  - saves snapshots to `/var/log/stone/live`;
  - reboots into the bootloader after about 20 minutes.

  So a hang still ends in fastboot without the buttons. Once ssh works, the normal image replaces it.

## 1. Flash

Goal: the phone in fastboot, checked, and the two partitions written.

### Planned steps

1. The user puts the phone into the bootloader's fastboot: power off, then Volume Down + Power. (`adb reboot fastboot` doesn't work under UT.)
2. Check `fastboot getvar product`, `current-slot` (`b`) and `unlocked` (`yes`). Stop if any of them differs.
3. Check the images' SHA256 against stage 1 and stage 2:
   - `stone-droidian-rootfs.img` `27ecd3b7…`
   - `boot-droidian-trace.img` `d940237c…`
4. `fastboot flash userdata out/stone-droidian-rootfs.img`. This is a raw 4.8 GiB image; on UT, fastboot reported "Invalid sparse file format" and then sent it in chunks, which is expected.
5. `fastboot flash boot_b out/boot/boot-droidian-trace.img`.
6. `fastboot reboot`.

### Implementation notes

2026-12-13, 10:01. fastboot reported `product: sunstone`, `current-slot: b`, `unlocked: yes` and `is-userspace: no`. `boot_b` is 0x8000000 (128 MiB); `userdata` is 0x19E0FD3000 (111148871680 bytes, 103.5 GiB). The SHA256s matched.

- `fastboot flash userdata stone-droidian-rootfs.img`: 5 chunks, 114 s.
- `fastboot flash boot_b boot-droidian-trace.img`: 5 s.
- `fastboot boot` (booting from RAM without writing) is not supported: "unknown command". So the debug images also have to be flashed to `boot_b`.

### Events

- Flashed as planned. Then reflashed once with the patched userdata (item 2).

## 2. First boot

Goal: reach ssh over USB, or know why not.

### Planned steps

1. Wait for the USB network (NCM `1d6b:0104`, host profile `stone-usb`) and `tools/phone`.
2. If ssh works, stop the trace loop's reboot, then read:
   - `/var/log/stone/` (the initramfs report, resize2fs, dynparts and fixups);
   - `systemctl --failed` and the journal;
   - `lxc-info`, the composer and phosh.
3. If ssh doesn't come up:
   - the init's failure gadget (`0525:a4a7`, `boot-fail`) appears as `/dev/ttyACM*` when the init itself failed;
   - otherwise the phone returns to fastboot after about 20 minutes. Then `boot-droidian-disk.img` exports userdata read-only, to read `/var/log/stone/live` and the journal.
4. Then flash `boot-droidian.img` to `boot_b`.

### Implementation notes

**Boot 1** (10:05, built image `27ecd3b7…`, trace boot image). Read afterwards through `boot-droidian-disk.img`, with userdata mounted read-only on the computer. The logs are in `phone-logs/boot1-20261213/` on the build drive.
- **The init:**
  - userdata `/dev/sda19` and super `/dev/sda8`, slot `_b`;
  - `resize2fs` grew the filesystem online from 5073010688 to 111148871680 bytes (27135955 blocks): the native resize the off-device test couldn't run;
  - dynparts from metadata slot 1: `odm_b product_b system_b system_ext_b vendor_b`;
  - vendor from `dynpart-vendor_b`, and both camera fixups applied;
  - "clock not set": `/dev/rtc0` exists, but a fresh userdata has no timekeep offset.
- **systemd:**
  - Plymouth showed the Droidian logo at about 10 s;
  - `stone-usbnet` bound the gadget at 9.5 s;
  - `android-mount` mounted the vendor fstab's `odm`, `modem`, `dsp` and `bluetooth` from `by-partlabel`/`by-name`, and the APEXes;
  - `lxc@android` was ready at 47 s, and the job queue was empty well before the 8-minute mark.
  - Failed units: `bluebinder`, `iio-sensor-proxy` and `lxc-net`. lxc-net fails because the kernel has no ip6tables `nat` table.
- **Black screen.** `phosh.service` crashed 72 times in 8 minutes. On each start, phoc's hwcomposer backend loads `/android/system/lib64/libgui.so`. libhybris' linker reports `cannot locate symbol _ZN7android15PermissionCache15checkPermissionERKNS_8String16Eij` and then aborts: `linker_tls.cpp:93: unregister_tls_module CHECK 'mod.static_offset == SIZE_MAX' failed`. Each crash makes `android-service@hwcomposer` stop and restart the composer. `libminisf.so` is also missing (phoc's fake SurfaceFlinger). This is stage 4's work: the feasibility study's "static TLS for hybris".
- **No ssh.** The computer saw the gadget (`stone-droidian`/`usbnet`) but never got a carrier. Two causes:
  - NetworkManager's own `85-nm-unmanaged.rules` sets `NM_UNMANAGED=1` for `DEVTYPE=gadget`, so the phone's `stone-usb` profile never applied to `usb0`.
  - The writes to `host_addr` and `dev_addr` failed (`I/O error`). Kernel #21's `u_ether_configfs.h` has a Qualcomm change that returns `ENODEV` before the function is bound, and upstream's check returns `EBUSY` after. So both MACs are random on every boot, and the computer's profile, which matched the MAC, never applied.
- **The end of boot 1.** The journal stops at 480.9 s with no shutdown in it. This was about when the user briefly pressed the power button, and the phone was in the bootloader's fastboot 20 s later. pstore was overwritten by the disk-image boot, so the cause is unknown. Check it again with ssh working.

**Fixes** (sources and a patched image):
- `rootfs/overlay/usr/lib/stone/usbnet.sh` no longer writes the MACs, and it sets `10.15.19.82/24` on `usb0` and brings it up itself. The phone's NetworkManager profile is removed.
- `tools/phone` finds the computer's interface by the gadget's USB strings and brings up the computer's `stone-usb` profile on it. That profile no longer matches a MAC and doesn't autoconnect.
- `setup-stone.sh` now makes `/etc/flash-bootimage` root-owned too. Overlay files arrive with the build user's ids.
- `out/stone-droidian-rootfs-p1.img`, SHA256 `8a0a1471379f89bc0a761e4183c1ae38cd4493e9547025c097c51ff5d8d18b65`. It is a reflink copy of `27ecd3b7…` patched with `debugfs -w`:
  - the new `usbnet.sh` (root, 0755);
  - `stone-usb.nmconnection` removed;
  - `/etc/flash-bootimage/99-stone-no-flash` added (root, 0644).

  `e2fsck -fn` is clean. The next rootfs build gives the same content from the sources.

**Boot 2** (10:32, `p1` and the trace boot image):
- The computer saw a carrier at 10 s, and `stone-usb` came up on the gadget's interface. The phone answered ping at 12 s, and `tools/phone` (root over ssh) worked about 30 s into the boot.
- The init's report is the same as boot 1's, including the resize.
- `lxc@android` is RUNNING, the only failed unit is `lxc-net`, and phosh keeps crashing as in boot 1.
- The trace loop (`/stone/init-trace`, PID 578) was killed over ssh, so it won't reboot into the bootloader after 20 minutes. Its snapshots up to then are in `/var/log/stone/live`.
- The clock was set from the computer over ssh (`date -s`). There is no timekeep file yet (`/userdata/android-data/time/` doesn't exist).

### Events

- Boot 1: the system started, but there was no network and no display. Read through the disk image; the USB network fixed as above.
- Boot 2: ssh over USB works. Stage 3's goal is reached.

## Result

Droidian boots on the phone from `boot_b` and userdata, and stays up. ssh as root works over USB. What doesn't work yet, for stage 4:
- the display: phoc crashes in libhybris (TLS, `libgui.so`);
- the clock after a reboot: no timekeep offset yet;
- `lxc-net`: ip6tables `nat`;
- bluebinder and iio-sensor-proxy;
- the brief power-button press that ended boot 1, still unexplained.

`boot_b` still holds the trace image. It is useful for stage 4; `boot-droidian.img` replaces it once the display works.
