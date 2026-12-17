# Android app support for Droidian: what is reusable, and how to package it

Written 2026-12-16, after Android apps were brought up on stone (`docs/android-apps.md`, `docs/roadmap-05-hardware.md` items 30–33).

## Verdict

Most of it is reusable. Nearly everything built for stone is device-independent: the host tools, the Android image, and the fixes to Droidian's own packages. What is device-specific is small, and it is data, not code:
- which HALs the host lends to Android;
- how the vendor's Codec2 store is run;
- the camera provider's service name;
- a few vendor quirks.

All of these are files Android reads at boot, or properties. Andromeda already mounts an overlay over the image's `/system` and `/vendor`, so they can come from a per-device package on the host instead of a per-device image build.

So the target is:
- one Android image per architecture, built once;
- one set of host packages for every Droidian device;
- one small configuration package per device (or a section of its adaptation package).

Not tested yet: any device but stone (Halium 14, Qualcomm SM6375, HIDL HALs). The plan below includes a second device before calling it general.

## What was audited

The 38 Andromeda patches, the 3 andromedafs patches and the 24 image patches were searched for anything naming stone, its SoC or its vendor. Apart from commit messages and changelogs, the only device-specific values are the Codec2 switches, and those are set in `tools/waydroid/build.sh`, not in the patches.

| Part | Device-specific? | Notes |
|---|---|---|
| Andromeda host tools (`rootfs/patches/andromeda`) | No | The Halium version comes from the vendor's properties. Covered: binderfs devices, host binder, service manager protocols for Android 15 and 16, optional net rules, AppArmor, session and user units, start and stop with the screen off, stale sessions, GNSS bridge, screen sync, notification and statechange servers. |
| andromedafs | No | `hide_dotfiles` (keeps `~/.ssh` and the like out of Android) |
| Image: host HIDL lookup (`system_libhidl`, `libhwbinder`, `hidl-gen`, `frameworks_base`) | No | Waydroid's Android 13 patches ported to Android 16; needed on any HIDL vendor |
| Image: hwcomposer (`hardware_waydroid` 0001–0005) | No | Removed tasks, calibration, blacklist reload, SurfaceView layers on Android 16, buffer cache |
| Image: `epoll_pwait` fallback, `/metadata` tmpfs, DMA-BUF notice, `propwatch`, MinimalHome, GNSS HAL declaration | No | For kernels and hosts like stone's, which most Halium devices are |
| Image: Codec2 from the host's vendor (`device_waydroid_waydroid` 0002–0003) | Yes, as data | Which store (`vendor.qti.media.c2@1.0`), 32- or 64-bit, HIDL 1.0 or 1.2, the codec list, `vendor.media.target_variant`, an Android 14 helper library. All of it is files in `/vendor/etc`, a library and a property |
| Image: host HAL whitelist (`hosthals.xml`), HIDL manifests for the camera and IR | Yes, as data | `/system/etc/hosthals.xml`, `/vendor/etc/vintf/manifest/*.xml` |
| Host: wlroots, phoc, phosh fixes | No | Any Droidian phone with the hwcomposer backend |
| Host: python3-gbinder 1.3.1, bluebinder, mobile-power-saver, PulseAudio fixes | No | Droidian-wide |
| Host: Settings' Android panel, the quick setting, store-provider, the GNOME Software plugin | No | |
| Host: camera provider refresh (`stone-camera-provider-refresh`) | Partly | Qualcomm CamX; the Halium init service name (`vendor.camera-provider-2-4`) varies by vendor |
| Host: `vendor-fixups` entries (BFQ off, a ueventd rule for `/dev/ttyHS0`) | Yes | stone's vendor. The ueventd one is a symptom of a general problem (below) |

## Proposed packages

**Generic (every Droidian device):**
- `andromeda` and `andromedafs`: FuriLabs' tools with our patches, kept as a fork with a branch per upstream release. A new feature lets packages supply overlays: Andromeda stacks `/usr/lib/andromeda/overlay.d/*/{system,vendor}` under the user's own overlay (`/var/lib/andromeda/overlay`), so a device package never writes into `/var/lib`.
- `andromeda-images`: Waydroid's `lineage-23.2` tree with giuliac-ut's and our generic patches, built once for arm64. The optional host integrations are built in but inert until a device package supplies their files. The Codec2 helper library (`libstagefright_bufferqueue_helper` from VNDK 34) is put in `vendor/lib/c2-compat` unconditionally.
- The fixes to Droidian's packages, ideally merged there (list below) rather than shipped as forks.
- `gnome-control-center` with the Android panel, `phosh-android-quick-setting`, `store-provider`, `gnome-software-plugin-android`.
- A small `andromeda-droidian` package for the host-side glue that is not Andromeda's own:
  - the mobile-power-saver blacklist entries;
  - the PulseAudio drop-ins;
  - the generic part of the camera provider refresh;
  - the default that keeps autostart off.

**Per device (`andromeda-config-<device>`, or part of the adaptation):**
- `overlay.d/<device>/system/etc/hosthals.xml`: the HALs the host lends.
- `overlay.d/<device>/vendor/etc/vintf/manifest/`: their manifests.
- `overlay.d/<device>/vendor/etc/init/`: the Codec2 service, with its seccomp bind mounts and codec list link.
- Properties (`vendor.media.target_variant` and the like), through Andromeda's property overrides.
- `/etc/andromeda/device.conf`: the camera provider's init service name, and whatever else the host scripts need.
- For stone, this would be the current build switches (`WAYDROID_HOST_HIDL_HALS="ir camera"`, the five `WAYDROID_HOST_QTI_C2_*` values) turned into files.

**Documentation:** a porting guide, to be written:
- how to find what the vendor has (`lshal`, the host's `/vendor/etc/init`, `media_codecs*.xml`);
- how to write the per-device package;
- how to check each feature: the camera, codecs, GNSS, sensors, the IR emitter.

## Done so far (2026-12-16 evening)

- **Andromeda +stone13** (`rootfs/patches/andromeda/0039-…`, `0040-…`; installed and locked): `/usr/lib/andromeda/overlay.d/<name>/` is stacked under the user's overlay, laid out the same way (`system/…`, `vendor/…`), and `/usr/lib/andromeda/props.d/*.prop` lines are added to Android's properties, replacing the same keys. With no packaged overlays it starts the stone image as before.
- **Image profiles:** `tools/waydroid/build.sh` takes `WAYDROID_PROFILE`:
  - `stone`, the default, builds the same image as before;
  - `generic` builds without any device's HALs, into `$W/waydroid-images-generic`.
  The device settings moved to `tools/waydroid/devices/stone.conf` and `generic.conf`.
- **What a device adds,** found by comparing the two builds file by file:
  - `/system`: no files. `hosthals.xml` is the same in both (a fixed list of 18 HAL families); only `debug.ffmpeg-codec2.rank.video=0x200` in the product properties.
  - `/vendor`: the Codec2 init script, its manifest, three links (`media_codecs_c2.xml`, `media_codecs_c2_audio.xml`, `media_holi`) and two empty seccomp placeholders; the camera, IR and vibrator manifests; `lib/c2-compat/libstagefright_bufferqueue_helper.so`; and `vendor.media.target_variant=_holi`.
- **`andromeda-config-stone`** (`rootfs/packages/andromeda-config-stone/`): exactly those files and two properties. The library is copied from the tree's VNDK 34 prebuilts at build time, and is byte-identical to the image's copy.
- **Generic images package:** `PKG=andromeda-images IMAGES=$W/waydroid-images-generic bash rootfs/packages/andromeda-images-stone/build.sh VERSION`.
- **Checked on the phone (2026-12-16):** the generic image with Andromeda +stone13 and `andromeda-config-stone` boots in about 35 s. Qualcomm's Codec2 store runs from `/vendor_extra` and Android lists its codecs (`c2.qti.avc`, `hevc`, `vp9` decoders and encoders); both cameras come from the host's `legacy/0` provider; the vibrator is listed; the IR emitter answers; both properties are set. stone's own image is no longer needed: the lock now installs `andromeda-images` (generic) and `andromeda-config-stone`. The stone image package stays in `debs-stone/` for comparison.

## Steps

1. **Overlay directories in Andromeda** (`overlay.d`), so device data comes from packages. Done (+stone13).
2. **Generic image.** Done for stone without the boot-time switches below: files in the overlay were enough. Turn the Codec2 and host-HAL switches into data the image reads at boot:
   - init scripts that start only if their binary exists in `/vendor_extra`;
   - manifests and `hosthals.xml` supplied by the overlay.
   Then build one image and confirm stone still gets its codecs, camera and IR from `andromeda-config-stone` alone.
3. **Split the host packages:** `andromeda-droidian` for the glue, `andromeda-config-stone` for stone's data. Move stone-only items (`vendor-fixups`) out of the generic set.
4. **A second device,** preferably one with a different SoC family or AIDL HALs, to find what this audit could not.
5. **Builds:** scripts for the image and the packages that run outside this repo, then an apt repository. The images are about 1 GB (`system.img` 1.33 GB, `vendor.img` 145 MB, compressed in the .deb), which matters for hosting.
6. **Upstreaming,** in parallel; every merged fix is one less fork to carry.

## Worth sending upstream

**phoc (GNOME, `World/Phosh/phoc`):**
- Our 0002 (surfaces drawn with the inverse of their buffer transform) is already fixed upstream: phoc 0.59 inverts it in `render.c`. Droidian's phoc 0.47 needs the backport; it fixed Android's camera preview and portrait video.
- Our 0001 (opaque surfaces drawn without blending) is a performance change for buffers whose alpha is undefined. Ask before sending: it relies on clients' opaque regions being right.

**phosh (GNOME, `World/Phosh/phosh`), checked against 0.59:**
- *Send:* `screenshot-manager`: a failed screenshot (for example with the screen blank) is never freed, so phosh refuses every later screenshot until it restarts. Still in 0.59.
- *Optional:* `power-menu-manager`: the screenshot is requested while the menu is being destroyed. With a correct screencopy that is mostly harmless; on Droidian it combined with wlroots' stale copy, below. A short delay is cheap insurance.
- *Feature proposal:* power + volume down takes a screenshot, as on Android. Phosh has no key combination for screenshots.

**Droidian's wlroots fork (`droidian/wlroots`, hwcomposer and Android renderer code):**
- Screencopy copies before the commit with the Android renderer. The hwcomposer backend swaps the EGL surface inside its commit, so screenshots showed an older frame.
- YUV external textures get a program of their own. Qualcomm's driver applied the YUV colour conversion to RGBA buffers drawn with the same program.
- Already in our lock: the present fence closed without waiting (120 Hz).

**Droidian's other packages:**
- geoclue (`droidian/geoclue`, branches `droidian` and `feature/next/2.7.2`): the hybris source's `stop()` calls the base class's `start()`, so the GNSS engine never stops once any app (or Android, through the GNSS bridge) has asked for an exact location. On stone this tripled standby drain (21 mA to 64-71 mA). One line, every Droidian phone; most important on this list. Our `rootfs/patches/geoclue/0001-…`. Sent: https://github.com/droidian/geoclue/pull/4 (against `feature/next/2.7.2`, what Droidian ships; 2026-12-17).
- bluebinder: the two busy loops after a HAL failure.
- mobile-power-saver: `StopDozing` restarting dozing with the screen on, which froze the session. Not yet in Droidian's 0.9.10.
- Droidian's PulseAudio setup: `start-pulseaudio-x11` ties PulseAudio to Xwayland, so a compositor crash kills it. The PulseAudio that replaces it can keep a connection to the dying session bus and lose the sound card. Fix: drop the X11 autostart, and make `pulseaudio.service` part of `dbus.service`. Affects every Droidian phone.
- python3-gbinder: Droidian ships 1.1.2; `set_stability` needs 1.3.x.
- Halium wrappers or adaptations: a camera provider restart after the composer restarts. CamX keeps a dead `DisplayConfig` handle, so the first camera open after any phosh restart aborts. Likely on every Qualcomm CamX device.
- gnome-control-center: the Android panel, if Droidian wants Android support at all.

**gbinder-python (`erfanoabdi/gbinder-python`):** giuliac-ut's patches. Writing a null object crashed it, `append_int32` took only unsigned numbers, and death notifications did not work.

**Waydroid (`waydroid/android_hardware_waydroid` and the image patches):**
- hwcomposer on Android 16:
  - SurfaceView layers are named without the task prefix and were dropped, so videos and camera previews were invisible;
  - the buffer map was emptied at every geometry change, which Android 16 flags on most frames;
  - the blacklist is read again when it changes;
  - no window for a task just removed;
  - calibration without mapping a window.
- `base-patches-36`: the Android 13 host_hwbinder lookup (`libhidl`, `libhwbinder`, `hidl-gen`) ported to Android 16, so HIDL vendors get their camera, IR and allocator again.
- `libgui`: the `epoll_pwait` fallback for kernels without `epoll_pwait2`.
- hwcomposer: the window app_id prefix as a property (`waydroid.app_id_prefix`, default `waydroid.`), so that a host whose desktop files have another name (Andromeda's `android.`) gets app icons in its shell.

**Andromeda (FuriLabs):**
- *Security:* andromedafs exposed the whole home folder to Android, `~/.ssh` included. `hide_dotfiles` keeps hidden files and folders out.
- *CPU:* the notification server read Android's notifications every 3 s, and the statechange server spun when `propwatch` was missing.
- *Halium 14 hosts:* the Halium version from `ro.vendor.build.version.sdk`, binderfs devices, service manager protocols for Android 15 and 16.
- *Session handling:*
  - a dead session no longer blocks the next one;
  - a container left running is stopped first;
  - start and stop work with the screen off;
  - Android sleeps at unlock if the host's screen is off.
- *GNSS:* the GNSS HAL served from geoclue (giuliac-ut's bridge, adapted).
- *A general problem to raise with them:* each time Android starts, its `ueventd` cold boot replays about 2,400 "add" uevents through the host's sysfs. The host's udev re-processes every device, and Halium's own `ueventd` re-applies its rules. On stone that reset `/dev/ttyHS0`'s owner, which broke Bluetooth until a ueventd rule was added. Any vendor that sets device permissions in init scripts rather than `ueventd.rc` will hit it. Skipping the cold boot breaks `apexd`, so the fix has to stop the replay from reaching the host.

## Decisions (the maintainer, 2026-12-16)

1. **Where it lives:** under the maintainer's GitHub account, for now.
2. **Package names:** keep `andromeda` (FuriLabs' name; the fork says where it comes from).
3. **MinimalHome's application ID:** `lol.alphaliu01.minimalhome` (was `io.github.alphaliu01.minimalhome`; `tools/waydroid/patches/stone/vendor_extra/0004-…`). Done: generic images +stone12, installed and locked.
4. **Image hosting:** GitHub releases, for now. Done, first release 2026.12.17 published; 2026.12.17.1 adds the night's crash fixes (images +stone16, `andromeda-config-stone` 3 with the memory reserve, and an optional `libwlroots12a` +stone5, whose patches go in the source archive's `wlroots/`): https://github.com/alpha-liu-01/andromeda/releases (the public fork of FuriLabs' Andromeda, default branch `stone`, with the README and `docs/porting.md`), made by `tools/android-release.sh TAG`: the five packages from `rootfs/stone-debs.lock` (`python3-gbinder`, `andromedafs`, `andromeda`, `andromeda-images`, `andromeda-config-stone`), `SHA256SUMS`, and `andromeda-images-source-TAG.tar.gz` (the tree's manifest at its synced revisions, every local commit on top as patches, the build script and package scripts), created as a draft to look over before publishing. `andromedafs` and `gbinder-python` are public forks too (branch `stone`). Before the first release the images were rebuilt without the build computer's user and host names, and the packages got this project's maintainer instead of FuriLabs' and Droidian's. A release asset may be up to 2 GiB, so `system.img` (1.33 GB) fits; the `.deb` holds both images compressed.
5. **Halium versions:** only Halium 14 is tested and promised.
   - Lower versions (9 to 13) are what Droidian's archive has adaptations for (`adaptation-hybris-api28` to `api33`; `api34` only in the `next` snapshot). Andromeda works out the Halium version from the vendor's VNDK or SDK level, and the image's host HIDL lookup is aimed at HIDL-heavy vendors, which older ones are. Likely to work, but untested: the maintainer has no such device. A tester's report would settle it.
   - Halium 15 and 16 (Android 15 and 16 vendors, the OnePlus Ace 5 for one) have no Droidian adaptation at all, so Droidian itself does not run there yet; Android in a container comes after that.
