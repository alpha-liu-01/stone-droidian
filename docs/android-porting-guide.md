# Porting Android app support (Andromeda) to another Droidian device

A draft, written from bringing it up on stone (Halium 14, Qualcomm SM6375). Read `docs/android-support-packaging.md` first: it explains what is generic and what a device adds. This guide is how to work out the device's part, and how to check it.

## What a device needs

- A Halium vendor with a kernel that has binderfs (`CONFIG_ANDROID_BINDERFS`) and the usual Waydroid requirements (LXC, overlayfs, `ashmem` or memfd).
- The generic packages: `andromeda` (+stone13 or later, for `overlay.d`), `andromedafs`, `andromeda-images`, and the Droidian fixes listed in the packaging document.
- One package of its own, `andromeda-config-<device>`, with:
  - `/usr/lib/andromeda/overlay.d/<device>/vendor/…`: manifests, init scripts, links into `/vendor_extra` (the host's vendor partition, which Andromeda mounts in the container), and any library the vendor's services need from an older Android;
  - `/usr/lib/andromeda/props.d/<device>.prop`: properties.

  Use `rootfs/packages/andromeda-config-stone/` as the template.

## 1. Find what the host's vendor offers

On the phone, as root:
- `lxc-attach -n android -- /system/bin/lshal`: the HIDL HALs registered in Halium (camera provider, IR, Codec2 store, allocator, GNSS…).
- `lxc-attach -n android -- /system/bin/service list`: the AIDL ones (`android.hardware.vibrator.IVibrator/default`, `…camera.provider.ICameraProvider/vendor_qti/0` on newer vendors).
- `ls /vendor/etc/init/ /vendor/etc/vintf/manifest/` and `/vendor/etc/vintf/manifest.xml`: how each service is started and declared.

The image's `hosthals.xml` already lets Android look up 18 HAL families on the host (camera provider, allocator and mapper, IR, vibrator, power, thermal, Codec2 and others). What decides which ones Android uses is the manifests the config package adds.

## 2. HALs Android borrows from the host

For each HAL Android should take from the host, add the manifest fragment the stone image gets from its build switches. Copy the matching file from `rootfs/packages/andromeda-config-stone/overlay/vendor/etc/vintf/manifest/` and set the version and instance names to what `lshal` or `service list` showed:
- **Camera, HIDL provider** (`android.hardware.camera.provider@2.4::ICameraProvider/legacy/0`, as on stone): `manifest_host_hidl_camera.xml`.
- **Camera, AIDL provider** (`vendor_qti/0` and the like): Waydroid's AIDL host path. giuliac-ut's phone uses it; not done on stone.
- **IR emitter** (`android.hardware.ir@1.0::IConsumerIr/default`): `manifest_host_hidl_ir.xml`.
- **Vibrator** (AIDL): `manifest_host_vibrator.xml`.

**GNSS is not borrowed:** Android gets a GNSS HAL from Andromeda's `andromeda-gnss-bridge.py`, fed by geoclue. The image declares it already; nothing to add.

**Bluetooth and NFC are the host's.**

## 3. Hardware video codecs (Qualcomm)

Qualcomm's Codec2 store runs inside the container from `/vendor_extra`. Find out:
- **The binary:** `ls /vendor/bin/hw/ | grep c2`, for example `vendor.qti.media.c2@1.0-service`. `file` tells whether it is 32- or 64-bit. That decides the seccomp policy names (`codec2.vendor.base-arm.policy` or `-arm64`) and `/vendor/lib` or `/vendor/lib64`.
- **The HIDL version it declares:** its `.rc` and manifest in `/vendor/etc`. Stone's is `media.c2@1.0`; newer vendors declare 1.2. Use `manifest_host_qti_c2.xml` with that version.
- **The codec list:** `ls /vendor/etc/media_codecs_*.xml`. Link `media_codecs_c2.xml` to it, as stone's package does.
- **The target variant:** `getprop vendor.media.target_variant` in Halium (`lxc-attach -n android -- /system/bin/getprop …`). Put it in the `.prop` file, and link `media<variant>` into `/vendor_extra/etc`.
- **Missing libraries:** start the service in the container by hand and read the linker errors. The image's libraries are Android 16's; a vendor from an older Android may need an older one. Stone's needed Android 14's `libstagefright_bufferqueue_helper`, from the VNDK prebuilts, in `/vendor/lib/c2-compat`, with `LD_LIBRARY_PATH` set in the init script. Only take the library that is missing: putting a whole older VNDK on the path broke other symbols.

Check:
- `lxc-attach -P /var/lib/andromeda/lxc -n andromeda -- /system/bin/getprop init.svc.vendor.host-qti-media-c2` should say `running`.
- Play a video, for example in NewPipe. Its log should show `c2.qti.avc.decoder` (or `vp9`, `hevc`) being created.

## 4. Host-side checks

These came up on stone. They are likely elsewhere too:
- **Device permissions after Android starts.** Android's `ueventd` cold boot replays every device's "add" event through the host. Compare `ls -l /dev` before and after Andromeda starts. On stone, `/dev/ttyHS0` (the Bluetooth UART) went from `bluetooth:net_bt` to `root:net_bt`, and bluebinder spun until a `ueventd.rc` rule was added in the vendor overlay (`boot/vendor-fixups.py`).
- **The camera after phosh restarts** (Qualcomm CamX): the first camera open after the composer restarts aborts the provider. `stone-camera-provider-refresh.service` restarts it after each composer start. Set the provider's Halium init service name (`vendor.camera-provider-2-4` on stone; see `getprop | grep camera`).
- **mobile-power-saver:** Andromeda's services must be on its blacklists, or they are frozen with the screen off and Android hangs (the GNSS bridge, `waydroid-sensord`).
- **The disk scheduler:** stone's vendor sets BFQ, and the kernel's BFQ crashed under Android's I/O. If the vendor's init sets BFQ, try `mq-deadline`.

## 5. Feature checklist

With the screen on (starting and stopping Android with the screen off takes minutes under mobile-power-saver):
- [ ] Android starts from Settings → Android, the panel's switch, or the quick setting, and stops again.
- [ ] Apps open in windows of their own; closing a window ends the app's Android task.
- [ ] Notifications reach phosh.
- [ ] Clipboard both ways.
- [ ] Sound out, the microphone in (a recorder app).
- [ ] Location: an outdoor fix in a map in Android's browser (phosh asks for "Andromeda").
- [ ] Camera: Aperture's preview the right way up, a photo, a video; then the host's camera app, then Aperture again.
- [ ] Video playback with the hardware decoder.
- [ ] Sensors: rotation, and the compass in a compass app.
- [ ] Vibration, the IR emitter if there is one.
- [ ] Standby drain with Android running (`tools/stone-standby-test.sh`) against the same without.
