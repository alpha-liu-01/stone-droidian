# Feasibility of Droidian on the Redmi Note 12 5G (sunstone), on the stone-ut Halium 14 base

Date: 2026-12-13. Desk study only: nothing was flashed and the phone was not touched.

Sources:
- The working Ubuntu Touch port `stone-ut` (commit `5dec13f`, release `ut24-4`) and its development log. Section numbers below such as "hardware-2 item 11" refer to `stone-ut/docs/`.
- The first Droidian attempt, `stone-ut/docs/roadmap-04-05.md`.
- The Droidian 101 api32 root filesystem (`droidian-OFFICIAL-phosh-phone-rootfs-api32-arm64-101.20261023_20261022.zip`) and the UBports Halium 14 system image (`halium_halium_arm64.tar.xz`, SHA256 `1b1b4213…`), both read offline with `debugfs`.
- Droidian's public repositories, apt indexes and documentation, read 2026-12-13 (section "What Droidian upstream offers").

## Conclusion

Droidian on this phone is feasible, and the odds are much better than the first attempt suggested. The first attempt failed for one reason, which is now gone. A Halium 12 system image ran on an Android 16 vendor, and vendor HALs died on missing LL-NDK libraries before libhybris was ever reached. The phone now runs a crDroid 14 vendor with the UBports Halium 14 system image. Ubuntu Touch has shown that every hardware block works through that pair.

Droidian publishes no api34 image and has no api34 device. It does have the api34 packages, in its development (`next`) suite since 2026-06-30:
- `android-system-gsi-34`, which is the same UBports Halium 14 CI artifact this phone already runs;
- `adaptation-hybris-api34`;
- `droidian-quirks-api34`.

Android 14 APEX support reached `lxc-android` in August 2026. In Droidian, the API level is little more than that: the Halium system image, one libgbinder setting, a library path, and a two-file vendor overlay for `vndservicemanager`. Everything else is the same package at every level. The Halium 14 image carries what Droidian's userspace calls into: `libdroidmedia.so`, `minimediaservice`, `camera_service`, the hybris compat layers including `libhwc2_compat_layer.so`, `libbiometry_fp_api.so` and `libselinux_stubs.so`.

This vendor also suits Droidian well. Its HALs are HIDL in every block Droidian talks to through its own code: composer 2.4, radio 1.5, Bluetooth 1.0, fingerprint 2.3, GNSS 2.1, camera provider 2.4 and NFC 1.2. Droidian's published components do not support AIDL-only HALs. On this phone that limit hits only one block, sensors, the one AIDL-only HAL.

Everything below the root filesystem carries over unchanged: kernel `#21` with its 15 patches, the boot image layout, the `super` mapping, the vendor fixups, and the device-node rules. So do the Android-side helpers: the netd stub, the Wi-Fi switch-on, and the Bluetooth address. The audio approach transfers because Droidian also runs PulseAudio, and so do the ofono binder config and the NetworkManager settings.

What Droidian does not get for free:

| Gap | Why | Size of the work |
|---|---|---|
| Sensors (rotation, proximity, light) | Droidian's sensorfw 0.14.8 speaks only HIDL sensors 1.0–2.1. This vendor has only the AIDL multihal. UT needed sensorfw 0.15.1 for that, plus libgbinder speaking `aidl3` to Android 14's servicemanager. | Package sensorfw 0.15 for Debian. Configure `aidl3` per device in `gbinder.conf` (libgbinder 1.1.33 in 101 has no API 33/34 preset; the stone image uses 1.1.45 from `next` and sets `aidl3` explicitly anyway). |
| VoLTE | The published 101 archive has no `ofono-binder-plugin-ext-qti` and an old ofono-binder-plugin (1.1.15; UT has 1.1.33). **Update (stage 1):** Droidian's `next` snapshot (102-devel) now has ext-qti with libgbinder 1.1.45, libgbinder-radio 1.6.1 and ofono-binder-plugin 1.1.25; the stone image installs them (`docs/roadmap-01-rootfs.md` item 2). | Configure and test ext-qti |
| Live 60/120 Hz switch | Droidian's wlroots hwcomposer backend and libhybris `libhwc2` can read the active config but not set one. | The panel can be switched from outside (`display-mode.py`), but phoc must restart to follow. The OnePlus 9 Droidian port does the same with its `fpsctl`. A live switch means patching libhybris and wlroots. |
| Call audio wiring | UT dropped the Android audio HAL path (the `module-droid-card` segfaults on this vendor) and drives the DSP from ALSA UCM. Droidian's default is `pulseaudio-modules-droid`, with callaudiod switching profiles for GNOME Calls. | Install the UCM card, then make callaudiod and the call-audio router agree |
| Python helpers | The netd stub, GNSS, torch and display-mode helpers use python3-gbinder. The netd stub is needed for any call or data connection. **Correction (stage 1):** python3-gbinder is in Droidian's archive; the 101 image just does not install it. The stone image does. | None beyond porting the helpers |
| Suspend | Droidian turns off systemd sleep (`AllowSuspend=no`). The image ships `mobile-power-saver`; batman is packaged but not the default. UT found this kernel suspends only through `/sys/power/autosleep` (`PM_AUTOSLEEP`, kernel `#21`). | Find out what puts a Droidian Phosh phone to sleep, point it at autosleep, then measure |
| USB (adb, MTP, networking), offline charging | UT used usb-moded and lxc-android-config's charger target. The Droidian image has neither. | Small: a configfs gadget script. MTP can use FunctionFS (`umtp-responder`). |

The main technical risk is still the first one: does phoc's hwcomposer backend draw on this Qualcomm composer? UT's Mir uses the same HWC 2.4 path through libhybris and works. Mir's open issues were frame pacing and the active-config limit, not a black screen. The closest Droidian precedent is a community port to the OnePlus 9 (SM8350, kernel 5.4, crDroid Android 13 vendor, api33). It reports display at 60/120 Hz, audio, calls, data, Bluetooth and GNSS working. When this phone was probed under crDroid 16, its composer manifest named `hardware/qcom-caf/sm8350/display` as the source; the crDroid 14 vendor was not re-checked. If phoc fails, the first attempt already proved a fallback: Phosh straight on kernel DRM, with software rendering (`roadmap-04-05.md`, the first Phosh desktop).

Expected result with the work above: Phosh with GPU composition and touch; Wi-Fi, Bluetooth with audio, calls and SMS on both SIMs, mobile data; speaker, earpiece, 3.5 mm and USB headsets; GNSS; camera and flashlight; fingerprint; sensors once sensorfw is updated; suspend. That is "most features." It covers about what UT has, minus the live refresh switch, until those patches exist.

Effort: if phoc draws on the first try, about one to two weeks to a daily-usable Phosh with calls, data, Wi-Fi, Bluetooth and audio. That estimate leans on the existing stone-ut tooling and debug images. Add one to three weeks for sensors, VoLTE, suspend, camera and USB. A black screen from phoc adds an open-ended display stage, the same kind UT went through with Mir.

## Why the first attempt failed, and what changed

| | First attempt (2026-11-09) | Now |
|---|---|---|
| Vendor | crDroid 16, Android 16 vendor | crDroid 14 v10.11, Android 14 vendor (`post-sdk-level=34`) |
| Android system image in the container | Droidian's api32 GSI: Halium 12, `SQ3A.220705.004` | UBports Halium 14: `AP2A.240905.003`, SDK 34 |
| Kernel | crDroid 16 tree, Halium config only | crDroid 14 `sm6375` tree at `42e99ef7` plus 15 patches (kernel `#21`) |
| Result | Vendor HALs exited before init. Missing `libapexsupport`, a newer `libc++`, VINTF 9.0. Patching libraries one by one did not converge. | Ubuntu Touch: display at 120 Hz, calls, VoLTE, Wi-Fi, Bluetooth, camera, GNSS, fingerprint, suspend |

Treble only guarantees that system is not older than vendor. Halium 12 on an Android 16 vendor broke that rule, and Halium 14 on an Android 14 vendor keeps it.

The first attempt also hit Droidian root filesystem problems that had nothing to do with the vendor. They will come back, and each already has a known fix (`boot/droidian-api32-attempt/init-patch`):

1. `parse-android-dynparts` reads `super` metadata slot 0 only, so on slot `_b` it maps the wrong partitions. The stone-ut initramfs maps the booted slot itself (`stone-dynparts.py`).
2. `/vendor` is a symlink to `/android/vendor`, and the `/android/*` directories do not exist in the image.
3. `lxc.arch = armhf` in the container config, while the Halium `init` is aarch64.
4. The container config binds `/android/data`, which does not exist.
5. The container's `/dev` is a fresh tmpfs with no `vndbinder`.
6. `journald` is volatile, so a failed boot leaves no log.
7. `phosh.service` has no `[Install]` section. Only the hwcomposer unit's `BindsTo=` pulls it in.
8. The 4.3 GB root filesystem image was full. This goes away when the image fills the whole userdata partition, as UT's does after `resize2fs`.

## What Droidian's API level actually is

Read from the dpkg database of the Droidian 101 api32 root filesystem:

| Package | Contents |
|---|---|
| `android-system-gsi-32` | Only `/var/lib/lxc/android/android-rootfs.img`, the Halium 12 image |
| `adaptation-hybris-api32`, `adaptation-hybris-api32-phone` | Empty metapackages |
| `droidian-quirks-api32` | `/etc/gbinder.d/12-android-s.conf` (`ApiLevel=31`); `vndservicemanager.rc` with `LD_PRELOAD=/vendor/lib64/libselinux_stubs.so`; an `android-mount` drop-in that binds `libselinux_stubs.so` into the vendor; `eglSubDriverAndroid.so`, `libandroidicu.so`, `libicu.so` and `libmediaformatshaper.so` in the vendor overlay; a Waydroid apt pin |

Everything else (libhybris, libgbinder, ofono, bluebinder, PulseAudio, phoc, droidian-camera, droidian-fpd, geoclue, sensorfw) is the same package at every API level. libhybris is a single build against `android-headers-30` for all of them.

Upstream's api34 set (`next` suite, 2026-06-30, read from the repositories):
- `android-system-gsi-34` downloads UBports CI `halium-14.0` generic_arm64, build 460. The phone runs build 586 of the same job.
- `droidian-quirks-api34` differs from api33 in three ways. It sets `ApiLevel=34`. It adds `/etc/profile.d/zz-hybris-ld.sh` with `HYBRIS_LD_LIBRARY_PATH=/system/lib64:/apex/com.android.vndk.v34/lib64:/vendor/lib64/hw`. It drops the Waydroid pin. The `libselinux_stubs` overlay, the `vndservicemanager` preload and the `time_daemon` disable stay.
- `lxc-android` PR #15 (merged 2026-08-17) mounts non-flattened APEXs, through the new `droidian-apex-manager`. Android 14 dropped flattened APEXs, and the VNDK `libc.so` now lives in an APEX. The 101 api32 image has `lxc-android` `1:39` from 2025-09, which predates this.

So an api34 Droidian on this phone is:
- a Droidian root filesystem from `next` (Debian sid), with `adaptation-hybris-api34-phone-dual-sim`, `droidian-quirks-api34`, `android-system-gsi-34` and an `lxc-android` that has PR #15;
- optionally, the exact Halium 14 image UT runs (build 586) in place of build 460. `mount-android` accepts an override at `/userdata/android-rootfs.img`;
- libgbinder speaking `aidl3`/`aidl3` on `/dev/binder` for AIDL clients. Android 14's servicemanager answers nothing else (UT measured this, hardware-2 item 1). The HIDL users (ofono, bluebinder, droidian-fpd's bridge, geoclue) are unaffected;
- `vndservicemanager` without its SELinux aborts. Use either Droidian's `libselinux_stubs.so` preload, which is in the Halium 14 image, or the UT binary patch (`stone-vendor-fixups.py`).

### The two Halium images compared

| In the image | Droidian api32 GSI | UBports Halium 14 |
|---|---|---|
| Build | `lineage_halium_arm64-userdebug 12 SQ3A.220705.004`, SDK 32 | `lineage_halium_arm64-userdebug 14 AP2A.240905.003`, SDK 34 |
| `libdroidmedia.so`, `minimediaservice` (gst-droid, droidian-camera, flashlightd) | yes | yes |
| `camera_service`, `libcamera_compat_layer.so`, `libmedia_compat_layer.so`, `libui_compat_layer.so` | yes | yes |
| `libbiometry_fp_api.so` (droidian-fpd) | yes | yes |
| `libselinux_stubs.so` | yes | yes |
| `android.system.net.netd@1.1` service | yes (`android.system.net.netd@1.1-service.rc`) | **no**: needs the stub |
| `libhwc2_compat_layer.so` (what libhybris `libhwc2` loads, for Mir and phoc alike) | yes | yes |
| `android.hardware.graphics.composer@2.2`–`2.4` client libraries | no (2.1 only) | yes |
| AIDL sensors, gnss, health, power client libraries | partial | yes |

The netd difference matters. The vendor `netmgrd` waits for `INetd` and qcril never brings up data or calls without it. UT solved this with `netd-stub.py` (hardware item 5). That stub has to come along.

## Below the root filesystem: carries over unchanged

All of this is Droidian-independent, already exists, and is copied into this repository (`kernel/`, `boot/from-stone-ut/`, `tools/`):

- **Kernel `#21`.** crDroid `android_kernel_xiaomi_sm6375` `14.0` at `42e99ef7`, `moonstone_defconfig` plus `kernel/config/halium-sunstone.fragment`, clang 21. Patches:
  - 0001: panel brightness byte order.
  - 0002: binder without a security context under `selinux=0`. Without it no vendor HAL registers on vndbinder.
  - 0003: headset jack card.
  - 0004: USB audio offload.
  - 0005: camera shared GPIO.
  - 0006: ALSA no-rewinds for PulseAudio.
  - 0007: `f_mtp`.
  - 0008: panel refresh command on the first frame.
  - 0009: mSBC SCO offload.
  - 0010: Bluetooth disconnect before rfkill.
  - 0011–0015: Ubuntu AppArmor mediation.
  - ntsync, as a module.
  - `PM_AUTOSLEEP=y`.

  Droidian needs only Halium's options from this list. The AppArmor patches are harmless there. `selinux=0` stays, so 0002 stays.
- **Boot image.** Header v3. `vendor_boot`, `dtbo` and `vbmeta` are crDroid 14's own and stay as flashed. Only `boot_b` and userdata change between distributions. Switching from UT to Droidian, and back, never touches `super`.
- **Initramfs** (`boot/from-stone-ut/init`). It provides the directory skeleton the Android 14 vendor ramdisk lacks, finds userdata by `PARTNAME`, maps `super` for the booted slot, applies the vendor fixups, copies the overlay, sets the clock from the RTC offset, and `switch_root`s. Droidian's `rootfs.img` is itself an ext4 image. It can be written straight to userdata and grown with `resize2fs`, exactly as UT's `userdata-ut.img` was, so no loop mount is needed.
- **Vendor fixups.** `vndservicemanager` (SELinux checks), CamX `MultiCameraEnable=FALSE`, `persist.vendor.camera.mapid=0`. Their output directory moves from UT's `halium-overlay` to Droidian's `/usr/lib/droid-vendor-overlay`, which `mount-android` overlays onto `/vendor`.
- **Device nodes.** `70-sunstone.rules`, generated from `ueventd.rc` by `tools/ueventd-to-udev.py`. Without it, a non-root EGL client crashes in Android `libEGL` (`/dev/kgsl-3d0` is root-only). Lomiri hit exactly that (halium14 item 7), and Phosh runs as a user too.
- **Android-side helpers delivered as rootfs units:**
  - `netd-stub.py`.
  - `/dev/wlan ON`.
  - `hci_vhci.ko` for bluebinder.
  - The Bluetooth address before bluebinder.
  - XTRA and network state for GNSS.
  - The Android log levels.
  - `clock-guard.py` against the vendor `time_daemon`.
  - The patched `libaudioclient.so` for MediaRecorder release (`tools/patch-libaudioclient.py`).

## Hardware, block by block

The Android interfaces in this table are what UT measured on this vendor. "Droidian component" is what the 101 image ships, read from its packages and binaries.

| Block | Android interface on stone | UT component and state | Droidian component | Expected on Droidian |
|---|---|---|---|---|
| Display, GPU | HIDL `composer@2.4` + QTI `composer@3.0`, mapper 4.0, Adreno 619 GLES 3.2, Vulkan 1.1 | Mir `graphics-android2` through libhybris `hwc2`: works, 120 Hz | phoc 0.47 with wlroots 0.17 `hwcomposer` backend → libhybris `libhwc2` → `hwc2_compat_*`; EGL via `libEGL_libhybris` | **Likely, main risk.** Below phoc the path is the one Mir uses today: libhybris `libhwc2` → `libhwc2_compat_layer.so` in the same Halium 14 image → the QTI composer. Needs the udev rules and `GLIBC_TUNABLES=glibc.rtld.optional_static_tls=…` (UT found static TLS too small for hybris `q.so`). Fallback: phoc on kernel DRM with pixman (proven in the first attempt). |
| Refresh rate | Composer starts in config #0, 120 Hz. `vendor.display.config@2.0::IDisplayConfig` switches modes. Kernel 0008. | Live switch (Mir patched, D-Bus service) | wlroots backend calls only `hwc2_compat_display_get_active_config`. libhybris `libhwc2` exports no setter. | Runs at 120 Hz from boot. 60 Hz means `display-mode.py set 60` and then restarting phosh, as the OnePlus 9 port does with `fpsctl`. Live switching needs new libhybris and wlroots code. Frame pacing (UT's present-fence wait, fixes-for-other-ports §2) has to be measured again. |
| Touch, keys | `fts_ts` evdev, `qpnp_pon`, `gpio-keys` | works | libinput | Works: it did on the first attempt |
| Brightness | `/sys/class/backlight/panel0-backlight`, kernel 0001 | works | gnome-settings-daemon via the backlight class | Works. Automatic brightness needs sensors. |
| Wi-Fi | built-in qcacld, `/dev/wlan` | works, kept across suspend | NetworkManager | Works with `stone-wlan-on` and the two NetworkManager files |
| Bluetooth | HIDL `bluetooth@1.0-impl-qti` | works: audio, mSBC calls, LE keyboards | bluebinder 1.0.17 (UT has 1.0.20) | Likely. vhci, address and udev pieces carry over. Check the bluebinder fixes between 1.0.17 and 1.0.20. |
| Calls, SMS, data | HIDL `radio@1.5` ×2 (DSDS), `radio.config@1.1`; `netmgrd` needs `INetd` | ofono-sailfish + ofono-binder-plugin 1.1.33: works on both SIMs | ofono 1.29 + ofono-binder-plugin 1.1.15 + libgbinder-radio 1.5.5, ofono2mm → ModemManager API for GNOME Calls and Chatty | **Likely, with the netd stub.** The published plugin speaks HIDL IRadio 1.0–1.5, which is what this vendor serves. Copy `binder.conf` (`radioInterface = 1.5`, both slots) and check NR. |
| VoLTE | `vendor.qti.hardware.radio.ims@1.7::IImsRadio` | `ofono-binder-plugin-ext-qti`: works | `ofono-binder-plugin-ext-qti` on a Droidian branch, not published | **Gap.** Build it against the published plugin, which ships the ext API (`libofonobinderpluginext`), or build the `upgrade-gbinder` branch. |
| MMS | via ofono | nuntium plus a route helper: works | mmsd-tng via ModemManager (ofono2mm) | Unknown. The UT route helper is nuntium-specific. |
| Call audio | Primary HAL is 32-bit `audio.primary.holi.so`; DSP sessions VoiceMMode1/2; no ACDB | UCM card plus `call-audio-router.py`, driven by ofono signals: works on both SIMs and over Bluetooth | `pulseaudio-modules-droid-modern` and `-hidl` (droid card) + callaudiod | **Work.** The droid card path failed in UT on this vendor. Use the UCM card. callaudiod looks for a UCM `Voice Call` verb, which UT's `HiFi.conf` already names. The router and callaudiod must not both drive the switch. |
| Speaker, mic, headsets | ALSA MultiMedia5, `StoneJack` card (kernel 0003), USB audio offload (0004) | works | PulseAudio 14.2 | Works with the UCM files and udev rules. Kernel 0006 avoids PulseAudio rewind clicks. |
| Camera | HIDL `camera.provider@2.4`, CamX, kernel 0005 + CamX fixups | `minimediaservice` + `camera_service` + `libdroidmedia` in the container: works | droidian-camera → gst-droid `droidcamsrc` → `libdroidmedia` | **Likely.** The same droidmedia in the same image already drives this camera for UT. Risk: gst-droid (2022 snapshot) against the Halium 14 droidmedia ABI. |
| Flashlight | Camera HAL `setTorchMode`; no LED class device | `torch.py` bridge | flashlightd: sysfs LEDs, then `droidcamsrc video-torch=true` | Likely, through the droidcamsrc fallback |
| Fingerprint | HIDL `biometrics.fingerprint@2.3` (serves 2.1), gatekeeper 1.0 | biometryd main over gbinder: works | droidian-fpd → `libbiometry_fp_api.so` via libhybris → HIDL 2.1; fpd-unlock | Likely. UT's original biometryd 0.4.0 used the same bridge. Its failure was a D-Bus caller check, not the HAL. |
| Sensors | AIDL `android.hardware.sensors.ISensors/default` (xiaomi multihal) only; Android 14 servicemanager speaks `aidl3` | sensorfw 0.15.1 with libgbinder `ApiLevel = 34`: works | sensorfw-qt6 0.14.8: the hybris adaptor contains only `android.hardware.sensors@1.0/2.0/2.1::ISensors` | **Gap.** Package sensorfw 0.15 with its AIDL adaptor, then `hadess-sensorfw-proxy` feeds iio-sensor-proxy clients. libgbinder 1.1.33 has no API 33/34 preset but knows `aidl3`, so set it per device. |
| GNSS | HIDL `gnss@2.1-service-qti` (serves 1.0) | lomiri-location-service + `gnss-netstate.py`: about 30 s indoor fix | geoclue 2.7 Droidian build with a gbinder `gnss@1.0` backend (`IGnss`, `IAGnssRil`, `IGnssXtra`) | Likely. Keep `gnss-netstate.py` unless geoclue already reports the network state. |
| Haptics | vendor vibrator | works | feedbackd → libdroid: HIDL and AIDL vibrator | Likely |
| Battery, charging | kernel power_supply | works | upower | Works |
| Suspend | kernel `PM_AUTOSLEEP` | repowerd via libsuspend autosleep: 83 % asleep, Wi-Fi kept | systemd sleep disabled (`10-droidian-sleep.conf`); `mobile-power-saver` by default | **Work.** See "Suspend" below. |
| USB | configfs; kernel `f_mtp` (0007) | usb-moded: MTP, adb, RNDIS | none in the generic image | Small work: a gadget script for NCM/RNDIS plus ssh; adbd or MTP if wanted |
| microSD | `4784000.sdhci` | udisks2 | udisks2 | Works; copy the mount options |
| NFC | none on `sunstone_cn` | nfcd gated | nfcd | Same as UT |
| IR | `/dev/lirc0` | `stone-ir` | — | Same tool |
| Video decode | Codec2 `c2.qti.*` | gst `amcviddec` via `libmedia_compat_layer`: works | gst-droid `droidvdec` via droidmedia | Plausible for GStreamer players. Browsers decode in software on both. |
| Offline charging, recovery | `androidboot.mode=charger`; recovery-as-boot | lxc-android-config charger target; UBports recovery | — | The initramfs recovery branch carries over. Charger mode needs a target of its own. |

## Suspend

UT spent a whole item on this (release item 21, fixes-for-other-ports §22). Its findings hold for any distribution on this kernel:

- With `PM_WAKELOCKS=y` and no autosleep, nothing suspended: 0 suspends in 11 minutes. Kernel `#21` adds `PM_AUTOSLEEP=y`. `Module.symvers` stayed identical.
- Through `/sys/power/autosleep`, the phone was asleep about 83 % of the time with Bluetooth off and about 46 % with an LE keyboard connected. Wi-Fi stayed up, with Wake-on-WLAN through NetworkManager.

Droidian sets `AllowSuspend=no` in systemd. The 101 image installs `mobile-power-saver` (with a `-droidian-phosh` flavour); `batman` is packaged but not the default. No `droidian-sleep` package exists. This study could not tell which of them writes to `/sys/power/autosleep` or `/sys/power/state` on a Droidian phone, so that is the first thing to read on the running system. If neither uses autosleep, a small unit that enables autosleep while the screen is off (wakelocks from the Android container gate it) gives what UT measured.

## Recommended route

The stages are written so that each one is recoverable with the debug images stone-ut already has (`boot/from-stone-ut/init-disk`, `init-logs`, `stone-init-wrapper`).

1. **Root filesystem image.** Build an api34 phone image with Droidian's own `rootfs-templates` (`apilevel: 34`; the templates only substitute `adaptation-hybris-api{{apilevel}}` and `android-system-gsi-{{apilevel}}`) from the `next` suite. Or take the 101 api33 image and switch it to the api34 packages plus a current `lxc-android` and `droidian-apex-manager`. Then:
   - set libgbinder to `aidl3` on `/dev/binder`;
   - apply the eight root filesystem fixes from the first attempt;
   - enable persistent journald;
   - add an ssh server and a USB network gadget, as in the first attempt.

   A community report (unverified) says `next` was not cleanly installable in December 2026 because of Debian sid package renames. If that holds, fall back to the 101 image with the api34 packages pinned.
2. **Boot image.** Use stone-ut's `init` and `build-boot-image.sh` with kernel `#21`. Map `super` under the names `mount-android` looks for (`dynpart-vendor_b`). Droidian's `find_partition_path` does not look in `/dev/mapper/dynpart-*`, so `odm` needs the plain `/dev/mapper/odm_b` name as well, which `stone-dynparts.py` already creates. Point the vendor fixups at `/usr/lib/droid-vendor-overlay`. Keep the command line: `selinux=0 security=apparmor apparmor=1 snd_usb_audio.index=-2,…` (AppArmor is optional for Droidian). **Done (stage 2,** `docs/roadmap-02-boot.md`**):** the init builds the mount layout Droidian's own initramfs leaves for systemd. **Correction:** a plain `/dev/mapper/odm_b` would not have helped `odm`, because `find_partition_path` looks only under `/dev/disk/by-*`. The init adds `/dev/disk/by-name/<name>` links instead.
3. **Flash.** `userdata` and `boot_b` only. Grow the filesystem (stage 2's init does this on the first boot, with the root filesystem's `resize2fs`). Nothing in `super`, `vendor_boot`, `dtbo` or `vbmeta` changes. The way back to UT is `userdata-ut.img` plus `boot-ut.img`. This wipes the current UT userdata, so copy off anything wanted first.
4. **Container and display.** Get `lxc@android` running and the composer registered. Check `vndservicemanager`, the netd stub, `70-sunstone.rules` and static TLS for hybris. Then phoc on hwcomposer. If phoc is black, read the composer and phoc logs before anything else. The fallback is phoc on DRM.
5. **Carry-over.** Install the `carryover/` files: Wi-Fi, Bluetooth, ofono, the UCM audio card, the call router, GNSS. Adjust each unit's ordering to Droidian's names.
6. **Droidian-specific work.** In order of value: call audio with callaudiod, sensorfw 0.15, suspend, VoLTE (ext-qti), USB, refresh-rate switching.

## Risks

1. **phoc on this composer.** It shares libhybris' HWC2 compat with Mir, but phoc's buffer, fence and layer handling is its own code. UBWC buffers and present-fence handling are the usual failure points (the original `feasibility.md` in stone-ut, risk 4).
2. **Package age.** Several Droidian 101 Halium components are 2023–2024 snapshots: libgbinder 1.1.33 (UT has 1.1.52), ofono-binder-plugin 1.1.15 (UT 1.1.33), bluebinder 1.0.17 (UT 1.0.20), nfcd 2023, pulseaudio-modules-droid-hidl 1.4.0 (UT 1.5.1). The fixes between those versions were made for newer Android releases. Some of them are what made UT work on Android 14.
3. **Upstream pace and base.** Droidian's api34 packages are in `next` only, with no image or device using them, so this port would be their first real user. Droidian follows Debian sid (101 is "Debian sid as of 2025-08-08"; 102 moves the snapshot to 2026-11-15), so a rebuild can break on package renames.
4. **Two audio managers.** callaudiod expects to own the voice-call profile switch, and UT's router does the DSP session work callaudiod cannot do. Splitting that responsibility is new work.
5. **apt and the image.** A Droidian upgrade can bring back `android-system-gsi-3x`, the api33 quirks, or `parse-android-dynparts` behaviour. The overlay copied in by the initramfs on every boot (UT's mechanism) protects the port's own files, but not files owned by packages.

## What Droidian upstream offers

Read on 2026-12-13 from GitHub (droidian, droidian-images, droidian-releng, FuriLabs, Halium), the signed apt indexes and the porting documentation.

- **Release.** Droidian 101 is current. The last GitHub release has patch level 2026-10-23. A tag `droidian/101.20261116` exists without a release. Branch 102 is open. The base is Debian sid.
- **Images.** `devices.yml` builds generic root filesystems for API 28, 29, 30, 32 and 33 only. The 2026-11-15 nightly has no api34 assets.
- **api34 packages.** `android-system-gsi-34`, `adaptation-hybris-api34(-phone, -phone-dual-sim)` and `droidian-quirks-api34`, added 2026-06-30 ("treewide: Adapt for api34"), in the production pool with `.next.production` versions. There is also a clang toolchain repository for api34.
- **Android 14 plumbing.** `lxc-android` PR #15 ("Support non-flattened APEXs", 2026-08-17) and `droidian-apex-manager`.
- **The GSI.** Droidian repackages UBports' CI artifact; it does not build its own. A switch to Droidian's own Jenkins in 2024 was reverted in April 2025. The Halium 14 manifest includes droidmedia (tag 0.20250807.0), audioflingerglue, biometryd's Android side, platform-api and selinux_stubs. `halium.mk` installs `libdroidmedia`, `minimediaservice`, `camera_service`, the camera, media and HWC2 compat layers, `libbiometry_fp_api`, `audio.hidl_compat.default` and `libselinux_stubs`. There is no `miniafservice`.
- **Devices.** The official api33 devices are both MediaTek (Volla Quintus, Volla Tablet). FuriLabs' FLX1 and FLX1s are api32 with their own Halium 12 GSI; their generic packages are public, but their GSI and vendor packages are MediaTek-specific. Community ports:
  - OnePlus 9 `lemonade`, the closest to this phone: SM8350, 5.4, Android 13 vendor, api33. It reports 60/120 Hz (through `fpsctl` before phoc starts), audio, calls, data, Bluetooth, GNSS, haptics and Waydroid working, with a patched ofono2mm.
  - Poco F5: fingerprint broken, camera missing.
  - moto g73: api34, untested on hardware.
- **AIDL.** The published radio (HIDL IRadio 1.0–1.5), Bluetooth (`IBluetoothHci@1.0`), sensors (HIDL 1.0–2.1), GNSS (`gnss@1.0`), fingerprint (2.1 through the bridge) and NFC (`nfc@1.0`) components are HIDL-only. AIDL radio and IMS exist only on the unmerged `group/next/upgrade-gbinder` branches. feedbackd's libdroid handles both HIDL and AIDL vibrators and lights.
- **Boot.** Droidian's own initramfs (`initramfs-tools-halium`) prefers an LVM volume group `droidian`, then `rootfs.img` on userdata, and maps `super` with `parse-android-dynparts`. The porting guide asks for `DEVTMPFS`, `VT`, the namespaces and `USB_CONFIGFS_RNDIS`. It also asks for `ANDROID_BINDERFS=n`, but the container config mounts `/dev/binderfs` as optional, and this kernel's binder setup already works for UT. Its toolchain list stops at Android 13's clang. A hand-built boot image with its own initramfs, as here, loses only Droidian's apt-delivered kernel updates.

Main links:
- https://github.com/droidian/android-system-gsi-34-bin
- https://github.com/droidian/droidian-quirks/tree/droidian/quirks-34
- https://github.com/droidian/lxc-android/pull/15
- https://github.com/droidian-images/droidian/blob/droidian/devices.yml
- https://github.com/droidian-releng/rootfs-templates
- https://github.com/droidian/ofono-binder-plugin-ext-qti
- https://github.com/droidian/ofono-binder-plugin/tree/group/next/upgrade-gbinder
- https://github.com/Halium/android_vendor_halium_config/blob/halium-14.0/halium.mk
- https://github.com/ket0x4/droidian-lemonade

## What this repository holds now

- `kernel/`: kernel patches, config fragment, defconfig diff and ntsync, copied from stone-ut. Build instructions are in stone-ut's `build.sh` (kernel step).
- `boot/from-stone-ut/`: the working Halium 14 initramfs and image scripts, plus the debug images.
- `boot/droidian-api32-attempt/`: the first attempt's init and root filesystem patch, kept for its Droidian-specific fixes.
- `carryover/rootfs-overlay/`: the stone-ut rootfs files that act below the root filesystem or configure daemons Droidian also runs. `carryover/README.md` lists each file and what it needs changed.
- `tools/`: `mkbootimg`, `ueventd-to-udev.py`, `patch-libaudioclient.py`, `apndb-prefer-mvno.py`.
- `licenses/`: stone-ut's GPL-3.0 (its own files) and GPL-2.0 (kernel patches).
