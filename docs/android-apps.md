# Android apps: our own Waydroid image with Andromeda's features

Android apps on stone in an LXC container, as Waydroid does it. The plan: our own Android 16 image, built from giuliac-ut's Waydroid tree, plus the host side of FuriLabs' Andromeda. This file holds the analysis, the first test on the phone, and the plan. Roadmap item: `docs/roadmap-05-hardware.md` item 30.

## Terms

- **Waydroid**: Android (LineageOS) in an LXC container, its windows shown through Wayland. On a Halium phone like stone it uses the phone's own Android services (HALs) and GPU driver: the host's `/vendor` is mounted in the container as `/vendor_extra`, and the host's binder devices as `/dev/host_binder` and `/dev/host_hwbinder`.
- **Host side, image side**: the Python tools, services and scripts on Droidian (host side), and the Android system and vendor images (image side).
- **HALIUM_14**: Waydroid's name for a host with an Android 14 vendor partition, like stone (`ro.vendor.build.version.sdk` = 34).
- **HIDL, AIDL**: the two kinds of Android service interface. Stone's vendor (Android 14, from Android 11 origins) offers most of its hardware services as HIDL; newer phones, giuliac among them, offer AIDL.
- **Andromeda**: FuriLabs' fork of Waydroid ([FuriLabs/andromeda](https://github.com/FuriLabs/andromeda)), used by FuriOS.

## Andromeda (read 2026-12-15)

A fork of Waydroid, still built around Waydroid's interfaces (`lineageos.waydroid.IPlatform`, `IUserMonitor`, `IClipboard`, the `vendor.waydroid.display` HAL, `waydroid.*` props). It moves an existing `/var/lib/waydroid` over on first start. Its parts:

- `andromeda`: the Python tools, LXC config, network script, D-Bus services (Container, Notification, StateChange), a session user unit;
- `andromedafs`: a FUSE file system for a shared `~/Android` folder with uid mapping;
- `andromeda-sensors`: a sensors HAL (`android.hardware.sensors@1.0` on `/dev/anbox-hwbinder`) fed by SensorFW;
- `android-vibrator-hal`: a vibrator HAL (`vibrator@1.0`) for hosts without one;
- `andromeda-images-33`: prebuilt images.

What its features need:

| Feature | How Andromeda does it | Needs the image? |
| --- | --- | --- |
| Notifications and media controls (MPRIS) | the host polls `cmd notification list` / `get` and sends `cmd media_session dispatch` through `lxc-attach` | no: standard Android commands; parses their text |
| Clipboard, app entries, install and launch | Waydroid's binder interfaces | no: every Waydroid image has them |
| Shared folder, network recovery, stale app entries | host only | no |
| Sensors, vibrator | host HALs into the container's hwbinder | only a manifest entry |
| Screen on and off | `input keyevent 223/224`, `dumpsys power` | partly: FuriLabs' hwcomposer also reads `furios.screen_off` |
| Location | the host writes `furios.gnss.*` props; a GNSS HAL in FuriLabs' image reads them | yes, and it is not published |
| Telephony in Android (`furios-aidl-radio`), prop-based state changes | FuriOS-specific | yes; optional |

So most of it is host side and does not depend on the Android version. FuriLabs publishes no Android-side source (their GitHub has none), only the images.

**Why not FuriLabs' images:**
- Android 13 only (`andromeda-images-33`). Stone's vendor is Android 14, and Android supports a system newer than the vendor, not older. The GPU driver from `/vendor_extra` would load on Android 13's libraries.
- Prebuilt (`filedump.furios.io`, system-20 815 MB, vendor-20 101 MB, both 2025-04-17): no source to rebuild or patch, and their security patch level is about 20 months old.

**Why Android 16, not 14:**
- Waydroid's vendor tree has no Android 14 branch: `lineage-17.1`, `18.1`, `20` and `dev/lineage-23.2` only. An Android 14 image would mean porting Waydroid's whole patch set to LineageOS 21.
- giuliac-ut already builds Android 16 (LineageOS 23.2) images from `dev/lineage-23.2` (`giuliac-ut/docs/stage8-waydroid.md`), in `/run/media/alpha/YMTC/waydroid-23.2`.
- Waydroid's `device/waydroid/waydroid/device.mk` sets `PRODUCT_EXTRA_VNDK_VERSIONS := 34` for Android 14 Halium hosts, and giuliac's images contain `system_ext/apex/com.android.vndk.v34.apex`.

## Test: giuliac's images on stone (2026-12-15)

giuliac's latest images (`giuliac-ut/out/waydroid-images/`: system `375f5734…`, vendor `4ff79be1…`, LineageOS 23.2, security patch 2026-12-01, `waydroid_arm64_only`), copied to `/userdata/wd-giuliac-17`. Host side: Droidian's `waydroid` 1.5.4. It pulls in Droidian's Android 13 image packages (593 MB) through `Pre-Depends`; nothing was removed.

### Problems and the test's fixes

| Problem | Fix for the test | For good |
| --- | --- | --- |
| Stone has no `ro.vndk.version`, so Waydroid (and Andromeda) take the host for a plain Linux one (`MAINLINE`): no `/vendor_extra`, no host binder | `waydroid.cfg`: `vendor_type = HALIUM_14`, binders `anbox-binder`, `anbox-vndbinder`, `anbox-hwbinder`, created in binderfs with Waydroid's `allocBinderNodes` and linked into `/dev`. The package's own `init` had picked the host's `binder` | host: fall back to `ro.vendor.build.version.sdk` (UBports' 1.6.3 does); create the anbox devices at boot |
| The image's hwservicemanager does not look up HIDL services on the host. Waydroid's `base-patches-36` dropped the `libhidl` host lookup that `base-patches-33` had (8 patches, `system/libhidl/0001`–`0008`); only AIDL services from `/dev/host_binder` pass through | the vendor allocator runs in the container from `/vendor_extra` (overlay `etc/init/stone-qti-allocator.rc`), declared as `allocator@3.0` and `@4.0` and QTI's `IQtiAllocator@3.0` and `@4.0` (hwservicemanager refuses a subclass without its superclass) | image: port the 8 `libhidl` patches (stone's allocator, IR, camera provider, GNSS and Codec2 are all HIDL) |
| IR: the host's `android.hardware.consumerir.xml` is copied into Android, the image declared the AIDL IR, stone's is HIDL `@1.0`. `system_server` waits for the HAL at boot | IR left out: feature file and declaration removed | with the `libhidl` port, declare HIDL IR |
| Waydroid 1.5.4 does not mount the host's `/dev/binder` (the AIDL vibrator passes through there) | `config_nodes`: `/dev/binder dev/host_binder` | host |
| No iptables `CHECKSUM` target in our kernel; `waydroid-net.sh` fails on it | that rule `|| true` | host script, or the kernel option `NETFILTER_XT_TARGET_CHECKSUM` |
| `/metadata` read-only, so `aconfigd` cannot store the feature flags, all flags read as unset, and `system_server` crashes in `AppOpsService` ("Missing permission definition for permission `android.permission.RANGING`") | `config_nodes`: a tmpfs on `/metadata` | image (an init `mount tmpfs`) or host. Why giuliac does not need it is not known yet |
| Waydroid 1.5.4 uses service manager protocol `aidl3` for every Android ≥ 13; Android 16 needs `aidl6` (upstream has it; libgbinder 1.1.45 knows it) | `protocol.py` patched; the container service restarted, since it keeps the module loaded | host |
| Stone's Codec2 store (HIDL `media.c2@1.0`, codecs in `media_codecs_holi.xml`) differs from giuliac's | left out (overlay: empty manifest, empty `init.host_qti_c2.rc`) | image switch `WAYDROID_HOST_QTI_C2_CODECS=media_codecs_holi.xml`, to try |
| giuliac's image waits for its GNSS bridge | declaration emptied | host: a bridge fed by geoclue |

### What worked

- Boot to `sys.boot_completed=1` in about 25 s; the setup wizard in a window, touch works (the maintainer).
- GPU: SurfaceFlinger on the vendor driver, "Qualcomm, Adreno (TM) 619, OpenGL ES 3.2 V@0530.0". The Android 14 vendor's GPU libraries work under Android 16, through `com.android.vndk.v34`.
- Display 1080x2259 at 120 Hz.
- Vibrator: the host's AIDL `IVibrator/default`, version 2.
- Sound and network at a basic level, the time once corrected (the maintainer).
- Sensors: 9 from SensorFW through Droidian's `waydroid-sensors` (`waydroid-sensord /dev/anbox-hwbinder`).
- Codec2 buffers through ION: `screenrecord` with `c2.android.avc.encoder` logged `C2Store: Using ION` and wrote its file. Video playback in an app is not tested.
- The commands Andromeda's notification bridge uses exist in Android 16 with the format its parser expects (`NotificationRecord(… pkg=… id=…)`), and so do `cmd media_session dispatch` and `dumpsys power` (`mWakefulness=`).

### Found on the way

- **`epoll_pwait2`.** Android 16's `BufferReleaseReader` (`frameworks/native/libs/gui/BLASTBufferQueue.cpp`) calls `epoll_pwait2` (Linux 5.11) with no fallback. On our 5.4 kernel it fails with `ENOSYS` ("epoll_wait error while waiting for buffer release. errno=38"), in bursts while apps draw: about 18,000 lines from the launcher during setup, none when idle. Apps still draw. Fix in the image (fall back to `epoll_pwait` on `ENOSYS`), or a kernel backport.
- **"Missing DMA-BUF support".** A notification from `WayDroidService` (`lineage-sdk`), which checks only for `/dev/dma_heap/system`. Our kernel has no DMA-BUF heaps (no `drivers/dma-buf/heaps` in the source), but Codec2 falls back to ION when `/dev/ion` exists (`C2Store.cpp`, `using_ion()`), as the `screenrecord` test showed. So the warning is cosmetic here. Do not fake the heap file, or Codec2 would switch to the heap allocator and fail.
- **No `sw_sync`.** Andromeda and Waydroid mount it only if present, and the hwcomposer works without it.
- **The USB network dropped once** for about a minute during the test; the phone stayed up.

### End of the test

- Droidian's `waydroid`, `waydroid-system`, `waydroid-vendor-33` and `waydroid-sensors` purged (simulated first). `droidian-quirks-waydroid` stays: it is part of the image.
- Kept on the phone:
  - `/root/wd-test-20261215/`: `/var/lib/waydroid` (the config, the overlay, logs), the Android data from `~/.local/share/waydroid`, the app entries, the original `waydroid-net.sh` and `protocol.py`, the IR feature file;
  - giuliac's images in `/userdata/wd-giuliac-17`.
- Logs on the build drive: `phone-logs/waydroid-20261215/wd-test-20261215.tgz` (logcat of each attempt, SurfaceFlinger dump, props, Waydroid's log and config, the overlay).
- The `anbox-*` binder devices stay until the next reboot.

## Plan

### Image side: stone's build of giuliac's tree

giuliac-ut's `tools/waydroid/build.sh` already takes its switches from the environment. A stone build needs its own output directory or tree copy, because both phones build the same products.

1. **HIDL host services:** port Waydroid's `base-patches-33/system/libhidl` 0001–0008 to Android 16's `libhidl`. That gives the allocator, IR and camera provider (`@2.4::ICameraProvider/legacy/0`) from the host, as on Android 13 images. Running each vendor service in the container is the fallback; it worked for the allocator.
2. **Switches for stone:**
   - product: `waydroid_arm64` (stone runs 32-bit code) or `_arm64_only`;
   - `WAYDROID_HOST_QTI_GRALLOC4=false` (HIDL allocator 4.0), plus QTI's allocator declarations if they are needed;
   - IR as HIDL;
   - vibrator as AIDL (as now);
   - Codec2 with `media_codecs_holi.xml`;
   - Bluetooth and NFC off (as giuliac);
   - the GNSS bridge declared only once the host's bridge exists.
3. **`epoll_pwait2`:** a `frameworks/native` patch falling back to `epoll_pwait`.
4. **DMA-BUF notification:** `lineage-sdk`'s check also accepts `/dev/ion`.
5. **`/metadata`:** a tmpfs mounted by the image's init, so no host tool has to know about it.
6. **Screen off:** FuriLabs' `furios.screen_off` in Waydroid's hwcomposer, if Andromeda's screen handling needs it (to check; the key events may be enough).
7. **Packaging:** an image package installed at Andromeda's preinstalled path, `/usr/share/andromeda-images`.

### Host side: Andromeda, packaged +stone

Andromeda's host side has none of the test's fixes:
- its `protocol.py` stops at `aidl3`;
- its `lxc.py` has no `/dev/host_binder` and no `/metadata`;
- it reads only `ro.vndk.version`;
- `andromeda-net.sh` fails on `CHECKSUM`.

So, as patches in `rootfs/patches/andromeda/`:

1. Vendor type from `ro.vendor.build.version.sdk` when `ro.vndk.version` is empty.
2. The `anbox-*` binder devices from binderfs at boot (Andromeda's Halium path expects them to exist).
3. `/dev/binder` as `/dev/host_binder`.
4. Protocols `aidl5` and `aidl6` for Android 15 and 16.
5. `CHECKSUM` optional in `andromeda-net.sh`.
6. Sensors: Droidian's `waydroid-sensors` worked (9 sensors); `andromeda-sensors` does the same job on SensorFW. Pick one.
7. Vibrator: the host's AIDL vibrator passes through, so `android-vibrator-hal` is not needed.
8. Location: giuliac's GNSS bridge (`giuliac-ut/overlay/system/usr/libexec/giuliac/waydroid-gnss-bridge.py`, AIDL `IGnss` v2 on `/dev/anbox-binder`), fed by geoclue instead of Lomiri's location service.
9. Autostart: Andromeda's user unit hangs off `gnome-session.target` and checks `/home/droidian/.android_enable`. To check against Droidian's Phosh session.
10. The rest unchanged, then tested: notifications and MPRIS, clipboard, app entries, `andromedafs`, screen state, network recovery.
11. Built for trixie like the other +stone packages (`andromeda`, `andromedafs`, and the sensors package if chosen), listed in `rootfs/stone-debs.lock`.

### Kernel (optional)

- `NETFILTER_XT_TARGET_CHECKSUM`, if the script fix is not wanted.
- `epoll_pwait2` (syscall 441), as an alternative to the image patch.
- DMA-BUF heaps (backport from 5.6+), for Codec2 and Turnip's allocations; nothing needs them today.

## Stone's image and Andromeda on the phone (2026-12-16)

The maintainer approved the three recommendations:
- port Waydroid's HIDL host lookup;
- build in a copy-on-write copy of giuliac-ut's tree;
- keep Droidian's `waydroid-sensors` for sensors.

### The image

- **Tree:** `/run/media/alpha/YMTC/waydroid-23.2-stone`, a `cp -a --reflink=always` copy of giuliac-ut's `waydroid-23.2` (83 s, out/ included).
- **Build script:** `tools/waydroid/build.sh` (`setup` and `sync` call giuliac-ut's).
  - `build` applies Waydroid's patches, giuliac-ut's (`$GIULIAC_UT/tools/waydroid/patches/giuliac`, all behind build switches), then ours (`tools/waydroid/patches/stone/<project path with / as _>/`), each once (markers in `.stone-patches-applied/`).
  - It sets stone's switches, builds `waydroid_arm64` (stone runs 32-bit code) and copies the images to `$W/waydroid-images/`.
- **First full build:** 36 min. The hidl-gen change regenerates every HIDL interface.

Our patches:

| Project | Patch | What for |
| --- | --- | --- |
| `system/libhwbinder` | Waydroid's `base-patches-33` 0001 (Erfan Abdi), ported | a `host_hwbinder` ProcessState; one hunk needed `String8::c_str()` |
| `system/libhidl` | `base-patches-33` 0001–0008, ported | getService on the host's hwservicemanager for the HALs in `hosthals.xml` (priority ones host first), `/vendor_extra` in the passthrough paths. Ported by hand: `defaultServiceManager1_2()` moved, no `waitForHwServiceManager()` call any more, the new `SYSTEM_EXT` HAL paths |
| `external/tinyxml2` | `base-patches-33` 0001 (Alessandro Astone), ported | libhidlbase now links tinyxml2 (the host HAL list) and goes into APEXes; without it Soong stops (`com.android.bt` … `libtinyxml2` doesn't list the APEX) |
| `system/tools/hidl`, `frameworks/base` | `base-patches-33` hidl 0001, base 0003 | generated HIDL code and system_server's JNI pass the host flag |
| `frameworks/native` | ours | libgui: `epoll_pwait` when `epoll_pwait2` is `ENOSYS` |
| `system/core` | ours | `init.rc`: a tmpfs on `/metadata` before aconfigd's early-init |
| `lineage-sdk` | ours | no "Missing DMA-BUF support" notification when `/dev/ion` exists |
| `vendor/extra` | ours | `WAYDROID_HOST_HIDL_NO_GNSS=true`: `hosthals.xml` without `android.hardware.gnss`. With the host lookup a priority host HAL is asked of the host first whatever the container declares, and the host's GNSS HAL is Droidian's (geoclue) |
| `device/waydroid/waydroid` | ours | `WAYDROID_HOST_HIDL_HALS`: `ir` (`IConsumerIr@1.0`) and `camera` (`ICameraProvider@2.4` legacy/0, off for now: the host's camera apps use the same provider) |
| `hardware/waydroid` | ours | hwcomposer: no window for a task Android just removed (below) |

Stone's switches:
- `WAYDROID_HOST_QTI_GRALLOC4=false`: the HIDL allocator 4.0 is declared, fetched from the host by the new lookup, and the mapper is loaded from `/vendor_extra`.
- `WAYDROID_HOST_AIDL_HALS="vibrator"`, `WAYDROID_HOST_HIDL_HALS="ir"`, `WAYDROID_HOST_HIDL_NO_GNSS=true`.
- No GNSS bridge, no Bluetooth or NFC.
- Fixed volume as on giuliac.
- No QTI Codec2 yet (stone's store is HIDL `media.c2@1.0`, a later item).

Packaged by `rootfs/packages/andromeda-images-stone/build.sh` (dpkg-deb on the computer, zstd):
- package `andromeda-images-stone` 16.0+lineage23.2.20261215+stone1, 1.07 GB (1.47 GB installed);
- the images go in `/usr/share/andromeda-images/`;
- it provides, conflicts with and replaces `andromeda-system-image` and `andromeda-vendor-image`;
- a `build-info.txt` lists the patches.

### Andromeda (+stone5)

Built on the phone (`dpkg-buildpackage -b`), into `debs-stone/` with the source tarballs. `andromedafs` +stone1 is FuriLabs' unchanged, with a changelog. Patches in `rootfs/patches/andromeda/`, on top of the six from the plan:

- **`TTL` rule optional:** `andromeda-net.sh` also adds a `TTL` rule for MediaTek's `ccmni` interfaces, and our kernel has no `TTL` target either.
- **AppArmor:** `lxc.apparmor.profile = unconfined` again. FuriLabs dropped it (`791e9e9`) for kernels without AppArmor. Ours has AppArmor, so LXC applied `lxc-container-default-cgns`, which isn't loaded, and the container never started ("Failed to change AppArmor profile").
- **Waydroid's prop names:** `waydroid.active_apps` set next to `andromeda.active_apps`, and `persist.waydroid.multi_windows` / `waydroid.open_windows` read next to their `andromeda.*` copies.
- **One window per app by default:** `persist.waydroid.multi_windows=true` in the base props. Andromeda opens each app from its own app-drawer entry; the "Andromeda" entry itself is `NoDisplay`, and FuriLabs removed `show-full-ui` from the command line.
- **AppInfo layouts:** FuriLabs' image sends `versionName` after `packageName`, Waydroid's doesn't. Reading Waydroid's with FuriLabs' layout crashed python-gbinder (segfault in `getAppsInfo`, found with `PYTHONFAULTHANDLER`): the session died at Android's "user unlocked" call, and no app entries were written. It now walks the reply once with `skip_string16` to find the layout.
- **Setup wizard:** `ForceFinishSetup` also force-stops and disables the setup wizard. On Waydroid's LineageOS image it was already running and stayed the top activity, so an app launched from the drawer opened behind it and no window showed.
- **First boot:** `andromeda-init.service`, conditional on there being no `andromeda.cfg`, after `lxc@android`, before `andromeda-container`. It waits up to 3 min for the host's allocator (`binder-wait`), then runs `andromeda init`. The postinst skips `init` and `upgrade` in a chroot or container (`ischroot`, `systemd-detect-virt`), so an image build doesn't set the phone up as a mainline host. Tested by moving `andromeda.cfg` aside: same config as before, `ro.hardware.gralloc=android`, `egl` and `vulkan` `adreno`.

Also `rootfs/overlay/usr/share/glib-2.0/schemas/20_stone_mobile_power_saver.gschema.override`: Andromeda's three system services and its session user service aren't frozen any more. The container service runs `waydroid-sensord`, and with it frozen, Android's first boot stopped in `SensorService` (`WindowOrientationListener` → `batch()` on the HIDL sensors HAL). The watchdog killed `system_server` after 64 s, and the next try got through only during mobile-power-saver's periodic thaw. The journal's "Freezing services" at 00:25:54 matched the hang to the second.

### On the phone

- **Install:** `andromeda-images-stone`, `andromeda`, `andromedafs`, `waydroid-sensors` and `wl-clipboard`, simulated first; nothing removed.
- **Init:** it found `HALIUM_14` and created the `anbox-*` devices itself (removed beforehand to test that).
- **Postinst:** it took 7 min and printed "Error: Timeout was reached" while a container was left over from a failed session (`upgrade -o` asks the container service over D-Bus). With the container stopped first, it takes 23 s.
- **Session:** started by its user unit with `~/.android_enable`. Droidian's Phosh session reaches `gnome-session.target`, so the autostart works as FuriLabs ships it.
- **Boot:** about 30 s with the phone awake. User 0 unlocks, and the host gets "Android with user 0 is ready".
- **Graphics:** SurfaceFlinger on the Adreno 619 with the host's HIDL allocator through `host_hwbinder`. The "AIDL IAllocator declared but failed to get service" lines are `hostaidls.conf` offering the host's AIDL allocator, which stone doesn't have; libui falls back to HIDL.
- **Sensors:** 9 sensors through `waydroid-sensord`.
- **Apps:** 11 app entries in the app drawer with icons, and Calculator and Clock open in windows of their own and work (the maintainer).

### Closing an app left phosh without a window

After an Android app was closed from phosh, phosh showed only the wallpaper and its top bar instead of its overview. A phosh app closed right after brought it back.

The hwcomposer's log, each time:
1. The compositor closes the toplevel, and the task is marked closing.
2. `taskRemoved` arrives, and `forget_task` drops the task with its mark.
3. A teardown frame 8 ms later still names the task: "seen in layers but never pushed by WMS; self-healed", "creating toplevel task=16".
4. The second `taskRemoved` closes that toplevel again.

phosh left its overview for the short-lived window.

Before that, on each close the hwcomposer also dropped and re-made its Wayland connection (`persist.waydroid.reconnect_on_close`, default `true`). Its comment says that's for qtmir, which authorizes clients only when they connect. Setting it `false` live removed the reconnect, but not the problem.

The fix is in the image (`hardware/waydroid`): removed task IDs are kept for 3 s and treated as closing. Android doesn't reuse a task ID while the task exists, and a `taskCreated` or a snapshot listing the ID clears the mark.

The fix worked: Clock and Calculator closed back to phosh's desktop (the maintainer), and the log shows no new toplevel between "compositor closed" and `taskRemoved`, with the reconnect on or off.

### phosh left its overview at every Android start

The same wallpaper-and-top-bar state came back after each session restart.

phosh logged "Could not find application for app-id 'Waydroid'" at each start (01:18:54, 01:28:58): the hwcomposer calibrates the display with a first toplevel at start-up (`hwc_open`). It maximizes it and, for compositors that give no size without a buffer (sway), attaches a 1x1 buffer for a second configure. That buffer maps the window, so phosh followed an empty maximized window. With `background_start` (Andromeda's default) the window is dropped right away.

- **First try, wrong:** don't create the window when starting in the background. The display was then never calibrated, Android's display had no mode, and SystemUI crash-looped (461 `NullPointerException`s on `Display$Mode.getPhysicalWidth()`). Apps launched but nothing drew.
- **The fix:** attach the 1x1 buffer only when the first configure brought no size (`persist.waydroid.calibrate_with_buffer=true` restores the old way, for Hyprland). phoc sends the maximized size at once, and its integer output scale (3, from `phoc.ini`) comes from `wl_output`. The display came out as before, 1080x2259 at scale 3, phosh logged no app any more, and the desktop stayed normal through a restart (the maintainer).

### Notifications

- **Test posts:** posted as uid 0 from `lxc-attach`, they were rejected ("NameNotFoundException: root"); as the shell user (`--uid=2000`) they are listed.
- **Server side:** the notification server polls `cmd notification list`/`get` every 3 s, parses correctly, and emits `NewMessage` on the system bus (seen with `dbus-monitor`).
- **Client side:** the session's client failed with "Expected a string or unicode object". `get_app_name` returned `None` for a package without a launcher entry (`com.android.shell`). Fixed (+stone6: the package name instead), and the notification showed in phosh (the maintainer).
- **microG keepalive:** the server also tried microG's `McsService` every 2 minutes. That's now skipped when `com.google.android.gms` isn't installed, checked once per session.
- **Cost:** the 3 s poll is FuriLabs' design (an `lxc-attach` and a `cmd` call each time). It is to be measured, and if it costs battery, replaced by something Android pushes.

### The state at the end of the day

- **On the phone:**
  - `andromeda` +stone6, `andromedafs` +stone1, `andromeda-images-stone` +stone3, `waydroid-sensors`;
  - the session autostarts with `~/.android_enable` (created for the tests);
  - the `mobile-power-saver` override is applied.
- **In the image build:**
  - `rootfs/stone-debs.lock` lists the three packages;
  - `rootfs/stone.yaml` installs `waydroid-sensors` with them;
  - the image grows by about 1.5 GB (`mkimage.sh` sizes it as the contents plus 1 GB);
  - Andromeda initialises at the first boot (`andromeda-init.service`), and the session only autostarts once `~/.android_enable` exists.
- **Working:** apps from the app drawer in windows of their own, back to the desktop after closing, notifications, sensors, vibrator, IR service, graphics on the Adreno 619, sound and network.
- **Not done yet:**
  - location (giuliac-ut's GNSS bridge fed by geoclue);
  - hardware codecs (stone's Codec2 store is HIDL `media.c2@1.0`; with the host lookup it could come from the host);
  - camera (HIDL provider through `host_hwbinder`, taking turns with the host's camera apps);
  - clipboard and the shared folder (`andromedafs_enabled = False` by default);
  - suspend and battery with Android running;
  - ~~the cost of the notification poll~~ (done, next section);
  - how `~/.android_enable` should be set (a toggle; autostart stays off in the image, the maintainer's decision).

## Andromeda's background cost (2026-12-16)

Measured on the phone with Android idle at the home screen, on the charger. Load average was 0.7, and `top` had `andromeda` at 13% of a core.

### What cost what

- **The notification server was not the main cost.** It used 1.2 s of CPU per 30 s (4% of a core). Every 3 s it ran one `lxc-attach` for `cmd notification list` and one for `cmd notification get` of each notification. That included the two from the `android` package that it then skips.
- **The statechange server spun.** Its process had used 70 min of CPU in 6 h. It waits on Android properties by running `lxc-attach … propwatch NAME`, which in FuriLabs' images blocks until the property changes. Waydroid's images have no `propwatch`, so every call returned at once, and the loops waiting for `furios.android.userunlocked` (never set in our image) and for the hwcomposer started `lxc-attach` back to back. That was 13% of a core, plus 3% in `lxc-start` and a log full of lxc "Broken pipe" lines.
- **Not Andromeda:** `bluebinder` at 100% of a core, see below.

### Fixes

- **Notification server (Andromeda patch 0022):**
  - Android's event log has an entry for every posted, updated and removed notification (`notification_enqueue`, `notification_canceled`, `notification_cancel_all`; `notification_unsnooze` added for snoozed ones). Seen with a logcat while the shell user posted, updated and (by force-stop) removed one.
  - A `logcat -b events` filtered to those tags runs in the container. The server reads the notifications only when it prints, 0.3 s later so a burst becomes one read, and otherwise every 5 minutes.
  - A read is one `lxc-attach`: a shell loop prints each key and its `get`, leaving out the `android` package. Tested with a tag with spaces and a title with `|`.
  - While the logcat is down (Android starting), it polls every 3 s as before.
- **Statechange server (patch 0023):** when `propwatch` returns nothing within a second, it warns once and waits 30 s. Before each wait for the unlock it reads the property, since `propwatch` reports only the next change.
- **Image (`vendor/extra` patch 0002, images +stone4):**
  - `propwatch` in `/system/bin`. It sleeps in `__system_property_wait` until the property changes or is created, then prints the value.
  - `propwatch.rc` sets `furios.android.userunlocked=true` on `sys.user.0.ce_available=true`. The statechange server waits for it, and Andromeda's shared folder mount checks it.

### After

- **Over 120 s, Android idle:** the notification server used 0.000 s of CPU, the statechange server 0.34 s, and the container (Android itself) 0.71 s.
- **What's left in the statechange server:** its main loop wakes on every kernel uevent to check whether the rootfs is still mounted (FuriLabs' design). On the charger the battery driver sends one about every 3 s.
- **The three watchers** (package, clipboard, GNSS) sit in `propwatch`. Their properties are FuriLabs' and never change in our image. Package changes and the clipboard come through Waydroid's `IUserMonitor` and `IClipboard` binder interfaces instead.
- **The unlock** was seen through the new property (08:48:55 in the log).
- **Notifications** reach phosh within about 1 s of being posted or removed, faster than the 3 s poll.
- **Log line:** at session start the statechange server can log one "propwatch … returned nothing" while Android is still starting. That's the backoff working, not a missing binary.

### Found on the way: bluebinder spinning after Bluetooth power saving

At 08:13:27 mobile-power-saver set Bluetooth power saving (screen off). Then:
- the controller timed out (`hci0: command 0x0c1a tx timeout`);
- init killed and restarted the vendor HAL `vendor.bluetooth-1-0-qti`;
- bluebinder logged "Remote has died, trying to reconnect".

From then on, each bluebinder start spun at 100% of a core until systemd's start timeout (about 90 s, about 54 s of CPU each), and the restart counter was at 16 an hour later. It turned out to be related to Android after all, and is fixed: Andromeda's Android cold-boots its `ueventd` at every start, and the resulting "add" uevents made the Halium `ueventd` give `/dev/ttyHS0` back to root, so the HAL could no longer open it once power saving had closed it. Details and the fixes (a `ueventd.rc` rule through the vendor overlay, bluebinder +stone1 without its busy loops) are in `docs/roadmap-05-hardware.md`, under "bluebinder at 100% of a core after Bluetooth power saving".

### Andromeda's control panel and full Android desktop

- **Control panel:** none in the `andromeda` repository. FuriLabs' is a panel in their fork of GNOME Settings (`FuriLabs/gnome-control-center`, `panels/andromeda/`). It's titled "Android App Settings" and has:
  - switches for Android (starts or stops the session), auto start (`~/.android_enable`), the shared folder, NFC access and notifications;
  - Android's IP address and LineageOS version;
  - the installed apps, with launch, remove, clear data and kill;
  - buttons for the software store, installing an APK, refresh and wiping data.
  
  `FuriLabs/furios-initial-setup` also has a page for it. Droidian's GNOME Settings has no such panel. Options: port the panel into a rebuilt `gnome-control-center`, or write a small standalone settings app that uses the same `andromeda` commands and D-Bus methods (`io.furios.Andromeda.ContainerManager`).
- **Full Android desktop:** not shipped either. `Andromeda.desktop` is `NoDisplay=true`. `andromeda show-full-ui` is handled in `tools/__init__.py`, but `arguments.py` registers no such command, so it can't be called. Every app gets its own window instead (`persist.waydroid.multi_windows=true`).


## FuriLabs' other Android tools (2026-12-16)

The maintainer asked for Droidian's Settings to match FuriLabs' and for FuriLabs' other Android compatibility tools to be ported. Autostart stays off in the image.

### What FuriLabs has, and what was taken

From the FuriLabs organisation's repositories (cloned to `$W/src/furilabs/`):

| Repository | What it is | Here |
|---|---|---|
| `gnome-control-center` (51.0) | GNOME Settings with an Android (Andromeda) panel, `07eaf6a` | ported onto Droidian's 48.2 |
| `furios-phosh-plugins` | phosh plugins; `android-quick-setting` starts and stops Android | the Android tile, packaged on its own |
| `gnome-software-plugin-android` | GNOME Software plugin for Android apps | ported to GNOME Software 48 |
| `store-provider` | D-Bus backend: F-Droid, microG and NewPipe repositories, installs through Andromeda (also OpenStore, Ubuntu Touch click apps) | packaged; OpenStore only where FuriOS' click support exists |
| `io.furios.launcher` | an Android home activity with nothing in it, so Trebuchet does not run | the idea only: the repository has no licence, so MinimalHome is our own |
| `andromeda-sensors` | sensors HAL bridge | not taken: Droidian's `waydroid-sensors` works (decided earlier) |
| `android-binder-services` | vibrator HAL bridge | not taken: the image uses the host's AIDL vibrator directly |
| `furios-quirks` (`waydroid`) | runs `andromeda init` once | not taken: `andromeda-init.service` does it |
| `furios-initial-setup` | FuriOS' first-run wizard, with an Android page | not taken: Droidian does not use it |
| `lmkd`, `input-redirector` | low-memory killer, external display input | not Android tools |

Droidian's own Settings has a Waydroid panel (`panels/waydroid`, for Droidian's `waydroid`). It stays, but shows only when `/usr/bin/waydroid` exists; the Android panel only when `/usr/bin/andromeda` does.

### Starting and stopping Android

FuriLabs' panel, tile and app launcher each ran `andromeda session start` themselves, so the session lived in Settings', phosh's or the launching app's process tree. An app's scope is frozen while the screen is off. Andromeda now (+stone8, +stone9):
- `andromeda-session.service` (user unit) is the session, started by whatever wants Android: the panel's switch, the tile (both `systemctl --user start/stop --no-block`), an app launched while Android is off.
- `andromeda-autostart.service`, in `gnome-session.target.wants` instead, starts it 15 s after login when `~/.android_enable` exists. Its start returns at once, so `gnome-session.target` no longer waits those 15 s.
- An app launched while Android is off starts the unit, shows "Starting Android", and launches once `furios.android.userunlocked` is true (at most 5 minutes), or stops waiting when the unit ends.

### The Settings panel

`rootfs/patches/gnome-control-center/` (+stone1), on `droidian/gnome-control-center` `64a9027`:
- **0001** FuriLabs' panel as it is: switches for Android, auto start (`~/.android_enable`), shared folder, NFC access, notifications; Android's IP and LineageOS version; the app list (launch, remove, clear data, kill); store, install APK, refresh, wipe data. Its Blueprint file was compiled once with `blueprint-compiler` 0.16 (on the phone) and the `.ui` kept.
- **0002** ours:
  - start and stop through the unit;
  - apps and the store launched through `GDesktopAppInfo` (FuriOS uses `dex`, which Droidian lacks);
  - the store button opens F-Droid if Android has it, else GNOME Software;
  - no NFC row without an NFC chip (the image has no NFC stack either);
  - `cc_is_service_active()` copied from FuriOS' NFC panel: the first build failed on it (Droidian's 48.2 only has `cc_get_service_state()`).

Checked by starting `gnome-control-center andromeda` as the user: the panel loads and lists Android's apps.

### Android apps in GNOME Software

- `store-provider` (+stone2) on the session bus:
  - `UpdateCache` downloaded the three indexes in 21 s (29 MB in `~/.cache/store-provider`);
  - search works, though only on some fields ("level" finds nothing);
  - installed apps come with versions: Waydroid's AppInfo has no `versionName`, so Andromeda got `GetPackageVersions` (one `dumpsys package packages`, 0.8 s for 138 packages);
  - no update was offered wrongly.
- **Install failed at first:** "Argument 'body' has incorrect type (expected list, got tuple)". Debian's `python3-dbus-fast` 2.44 takes a signal's body only as a list. Fixed, then a small F-Droid app (BMI calculator) installed into Android with its launcher entry on phosh, and uninstalled again without leftovers.
- **OpenStore** fetched OpenStore's whole catalogue (703 apps, 24 requests) at every start of the service. It now starts only with `furios-lomiri-app-support`.
- **GNOME Software:** `gnome-software-cmd search newpipe` loads the plugin, refreshes the repositories and lists NewPipe from F-Droid (management plugin "android", icon, version, licence).

### MinimalHome

`vendor/extra` patch 0003, build switch `WAYDROID_MINIMAL_HOME=true`, images +stone5. Android's home is now `io.github.alphaliu01.minimalhome/.HomeActivity` (renamed `lol.alphaliu01.minimalhome` in images +stone12, `vendor_extra` patch 0004): 14 MB PSS. Trebuchet (`Launcher3QuickStep`, 195 MB RSS) is no longer in the image.

**A black window that could not be closed (images +stone6).** The maintainer opened Android's Settings app from the panel and got a black window that swiping did not close.
- **Cause:** Android showed its home screen, and the hwcomposer gave MinimalHome a window on phosh. Android never closes its home, so swiping did nothing.
- **Why:** the hwcomposer keeps the home app out by package name: hardcoded `com.android.launcher3` (Trebuchet), Settings' `FallbackHome`, plus `waydroid.blacklist_apps`. WayDroidService sets that property to the default home app at user unlock, but the hwcomposer read it only once at its start, before any unlock. Trebuchet's hardcoded entry had hidden this Waydroid bug.
- **Fix:** `hardware_waydroid` patch 0003. `is_blacklisted()` adds the property's packages when its serial changes, under a mutex (three threads call it). Existing entries keep their activity list.
- **Checked:** after unlock the hwcomposer logs "no windows for io.github.alphaliu01.minimalhome". Settings opened in its own window, and Back closed it without a window for the home screen. The maintainer confirmed: Android's Settings opens and closes back to the desktop.

### Found on the way: stopping Android with the screen off takes minutes

- **What happened:** Android stopped with the screen off. `lxc-stop -k` took 3 minutes, against 2-6 s every time before with the screen on. The container's last threads were stuck in `synchronize_rcu` (`pfkey_release`, closing Android's IPsec key sockets) and `synchronize_rcu_expedited` (mount namespaces).
- **Cause:** mobile-power-saver, with the screen off, sets `rcu_normal=1` and RCU's `jiffies_till_first_fqs`/`next_fqs` to 1 s (`docs/roadmap-05-hardware.md` item 15). One `unshare -m true` took 1.5-2 s, and the container teardown waits for many grace periods one after another. With the screen on (1 jiffy) the same stop took 4 s.
- **Effect on Android:** starting with the screen off is slow too: about 4 minutes to unlock with the Settings build running in parallel.
- **Andromeda (+stone9) copes with it:**
  - the unit no longer runs `andromeda session stop` first, which hung past systemd's start timeout while the container manager was busy stopping;
  - `session start` waits for the container manager;
  - the notification server backs off while reads fail.
- **Not fixed:** the RCU setting itself; it's mobile-power-saver's.

### On the phone now

- **Installed:** `andromeda` +stone9, `andromeda-images-stone` +stone5, `gnome-control-center(-data)` +stone1, `phosh-android-quick-setting` 1, `store-provider` +stone2, `gnome-software-plugin-android` +stone1.
- **The tile:** in phosh's list (`20_stone_phosh.gschema.override`); the plugin is loaded in phosh.
- **Autostart:** `~/.android_enable` removed, so it's off as in the image.
- **Build dependencies left installed:** `blueprint-compiler`, Settings' and GNOME Software's (`apt-get build-dep`).
- **Lock:** `rootfs/stone-debs.lock` has the five new packages (38 in all) and verifies.
- **Checked by the maintainer:** the Android panel and its switch work, NewPipe installed from GNOME Software and works. The tile has not been reported on yet.

## The rest of Andromeda's features (2026-12-16, evening)

### Found first: a kernel panic in the I/O scheduler

- **What happened:** the phone rebooted by itself at 10:34; the maintainer had not touched it. ramoops (`/var/lib/systemd/pstore/console-ramoops-0`) had a kernel panic: `Unable to handle kernel paging request` in `rb_next` ← `bfq_bfqq_served` ← `bfq_dispatch_request`, during an `fdatasync` from "Thread-4", while Andromeda's Android started.
- **Cause:** the vendor's `init.qti.kernel.rc` sets BFQ on every UFS LUN, and this 5.4 kernel builds BFQ with `CONFIG_BFQ_GROUP_IOSCHED`, whose group handling has known use-after-free bugs. Android's per-process cgroups come and go.
- **Fix:** `boot/vendor-fixups.py` edits that file in the vendor overlay to `mq-deadline` (pinned to its SHA256), and the running phone was switched by hand. This needs the boot image rebuilt for new installs.

### python3-gbinder 1.3.1

The GNSS bridge serves a VINTF AIDL HAL from Python and must mark its binder VINTF-stable (`LocalObject.set_stability`). Droidian's and FuriLabs' `python3-gbinder` is 1.1.2 and lacks it.
- **What's installed now:** stone's `python3-gbinder` 1.3.1+stone1, upstream `86b8feb` with giuliac-ut's five fixes.
- **Checked:** Andromeda's own services work on it (Android started; the clipboard, user monitor and platform services registered).

### Clipboard

- **How it works:** Waydroid's image pulls the host's clipboard when an app reads it and pushes its own when an app copies (`WaydroidClipboard` in `ClipboardService`). The session serves `IClipboard` with `wl-copy`/`wl-paste`. Both work from outside a window on phoc.
- **What's checked:** the service is registered in Android (`waydroidclipboard`). Android's shell has no clipboard command, so the round trip is for the maintainer.

### Shared folder

- **Works:** the panel's switch (`MountSharedFolder`). `~/Android` shows Android's storage, and Android's `/sdcard/Linux` shows the home folder. Files went both ways, and Android's files arrive owned by the user.
- **Found:**
  - The share was the whole home, with its hidden folders: Android apps with all-files access could read `.ssh` and `.config`.
  - `.local/share/andromeda` holds Android's own storage, so it was shared back into itself (`Linux/.local/share/andromeda/data/media/0/Linux/...`). Android's media scanner and `andromedafs` then ran at more than a core, with the screen off, for good.
  - Switching it off failed as "busy" and left everything mounted.
- **Fixes:**
  - `andromedafs` +stone2 has `hide_dotfiles`, and Andromeda uses it for the host side.
  - The unmount is lazy.
- **Checked:**
  - Android sees no hidden entry (`.ssh`, `.local`, `.bashrc` do not exist for it);
  - the container stays at about 2 s of CPU a minute with the share on;
  - switching it off removes the mounts and the `~/Android` link.
- **Default:** off, as before.

### Location

- **The image:** declares an AIDL `IGnss` (`WAYDROID_HOST_GNSS_BRIDGE=true`, giuliac-ut's device patch).
- **The bridge:** Andromeda's `andromeda-gnss-bridge.py` serves it, giuliac-ut's bridge with geoclue in place of Ubuntu Touch's location service. It runs as `andromeda-gnss.service`, wanted by the session unit.
- **Geoclue:** while Android asks for fixes, the bridge holds a geoclue client as the desktop app "Andromeda". phosh asks once, and the host's location switch applies to Android too. Without a request there is no client, so the GPS stays off.
- **Found:** mobile-power-saver froze the bridge with the screen off. Android's system_server then hung at boot in `GnssNative.native_class_init_once` (its first call to the HAL), and the watchdog killed it, over and over. `andromeda-gnss.service` is now on the user blacklist.
- **Checked:**
  - the bridge answers (`getInterfaceVersion` 2);
  - Android boots with it and sets its callback;
  - the `gps` provider is enabled and allowed;
  - location is enabled in Android.
- **Not checked yet:** fixes, which need location switched on (it is off on the test phone), the prompt answered, and sky.

### Hardware video codecs

- **The approach:** the host's Qualcomm Codec2 store runs in the container from `/vendor_extra` (giuliac-ut's switch).
- **Stone's store is different:**
  - a 32-bit Android 11 build declaring HIDL `media.c2@1.0` and reading the `-arm` seccomp policies: stone's device patch 0002 adds those switches;
  - it needs `GraphicBufferSource::getHGraphicBufferProducer() const`, gone from Android 16's `libstagefright_bufferqueue_helper`, while its `libcodec2_vndk.so` needs Android 16's `libui` (the `unique_fd` unlock). So the whole VNDK v34 cannot stand in, only that one library: device patch 0003 installs v34's copy in `/vendor/lib/c2-compat`, first on the store's library path. Without `ro.vndk.version` (stone's vendor sets none), Android 16 links vendor programs against its own libraries.
- **Checked:**
  - the store runs and is registered (`IComponentStore/default`);
  - `screenrecord` created `c2.qti.avc.encoder` (with the screen off there were no frames).
- **Not checked yet:** playback and recording.

### Camera

- **The approach:** the host's HIDL camera provider through `host_hwbinder` (`WAYDROID_HOST_HIDL_HALS="ir camera"`).
- **Checked:** Android's camera service lists `legacy/0` with two cameras.
- **Not checked yet:** taking turns with the host's camera app.

### Andromeda fixes found while testing with the screen off

Every Android start and stop took minutes with the screen off: mobile-power-saver's slow RCU grace periods, roadmap-05 item 15.

- **Start timed out:** the session's `Start` call had D-Bus's 25 s timeout. The session gave up while the container manager went on and started Android for nobody: no windows, no clipboard, no app list. It now waits up to 5 minutes.
- **Stale session:** the container manager kept tracking that session, and later sessions failed with "Already tracking a session". A session whose process is gone is now dropped.
- **Busy wait:** `stop()` ran `lxc-info` back to back while waiting; it now polls every half second.
- **Android stayed awake:** a session started with the screen off saw no `IdleHint` change, so Android stayed awake behind the blank screen. The screen manager now applies the current state at unlock.
- **CPU, measured:** with Android idle and asleep, about 2 s of CPU a minute for the container, once its post-boot work is done.

### Images

`andromeda-images-stone` +stone10 includes:
- the hwcomposer `waydroid.blacklist_apps` fix;
- MinimalHome;
- the GNSS HAL declaration;
- the camera provider;
- the Codec2 store.

## Restarting the desktop session (2026-12-16, late)

Found while installing a new phosh (`docs/roadmap-05-hardware.md` item 31), which meant restarting the desktop session (`systemctl restart phosh.service`):
- `andromeda-session.service` goes down with the desktop session, but the container keeps running, with the rootfs still mounted.
- The next start dropped the dead session (Andromeda +stone10), then tried to mount the rootfs again under the running container. Unmounting `vendor/lib64/egl` failed as busy. Android could not start again until the container manager was restarted.

**Fix, Andromeda +stone12** (`rootfs/patches/andromeda/0037-…`): when `Start` finds a dead session, it unmounts that session's shared-folder mounts. If the container is still running, it stops it before mounting the rootfs again.

**Test:** Android was started, then its session unit was killed with SIGKILL, which leaves the container running as before. The next start logged "Dropping session … whose process is gone" and "Stopping the container left by an earlier session". The container restarted, and Android was unlocked again within a minute, with the screen on.

## Video, camera preview and sound (2026-12-16, late)

From the user's tests: Aperture showed no picture; NewPipe played sound over the wallpaper; and a few minutes in, phoc crashed and the sound came back on the null sink. Details in `docs/roadmap-05-hardware.md` item 32. In short:
- **Camera:** the host's provider aborted at the first open after the composer restarted (with every phosh restart). Android then had no cameras until its own camera service restarted. `stone-camera-provider-refresh.service` restarts the provider after each composer start, then Android's `cameraserver`.
- **Video:** Android 16 names a SurfaceView's layer `<hash> SurfaceView[<package>/<activity>](BLAST)`, with no task prefix, and Waydroid's multi-window hwcomposer dropped it. Images `hardware_waydroid/0004` put it on its task's card.
- **Video black, windows green:** Qualcomm's driver colour-converted RGBA buffers drawn with the same external program as a YUV video frame. wlroots +stone3 gives YUV buffers a program of their own.
- **One wl_buffer per layer per frame:** the hwcomposer emptied its buffer cache at every geometry change, which Android 16 flags on most frames. Images `hardware_waydroid/0005` keep the cache, checking each buffer's allocation.
- **Sound after a compositor restart:** PulseAudio ended with Xwayland, and its successor held a connection to the session bus that was going away, so the card's reservation failed. The X11 autostart is diverted, and PulseAudio is now `PartOf=dbus.service`.

`tools/waydroid/build.sh module MODULE...` builds one Android module with the image's settings. A hwcomposer built this way can be tried on the phone from `/var/lib/andromeda/overlay/vendor/lib64/hw/` (Andromeda mounts that folder over the image's `/vendor`) before the images are rebuilt.

## Which Android apps get a phosh shortcut

Andromeda decides, in `tools/services/user_manager.py` (`makeDesktopFile`), when Android reports user 0 unlocked and whenever a package is installed or changed:
- Every app with a launcher activity (`android.intent.category.LAUNCHER` or `INFO`) gets `~/.local/share/applications/android.<package>.desktop`.
- A fixed list is hidden with `NoDisplay=true`: Files (`com.android.documentsui`), the Android keyboard, Settings, Google Play services and Play Store, the browser (Jelly), the camera (Aperture), Messaging, Phone, and FuriOS's launcher. Phosh has its own apps for these, and Settings' Android panel opens Android's Settings.
- Files that already exist are left alone, so editing `NoDisplay` in one by hand sticks; uninstalled apps' files are removed.
- FuriLabs' Android panel had no setting for this. gnome-control-center +stone2 (`rootfs/patches/gnome-control-center/0004-…`) adds one: in Settings → Android → Installed Apps, each app with a desktop file has a switch that sets its `NoDisplay`. Phosh's app grid follows at once. Seen on the phone: the switches matched Andromeda's defaults (Browser and Camera off), and turning Camera on wrote `NoDisplay=false`, kept the rest of the file, and put Android's Camera in the app grid next to the host's.
- **Icons under the app cards (2026-12-17).** Phosh finds a window's icon through its app_id: a desktop file of that name first, then `StartupWMClass` and `Exec`, but only among the apps it shows. Waydroid's hwcomposer named Android windows `waydroid.<package>` (Waydroid's own desktop files), so every Android card showed a question mark; phosh logged "Could not find application for app-id 'waydroid.…'". The hwcomposer now takes the prefix from `waydroid.app_id_prefix` (images +stone13, `hardware_waydroid/0006`), and Andromeda +stone14 sets it to `android.`. That matches the desktop file exactly, so hidden apps get their icons too.
- **No "Andromeda" folder by itself.** Phosh's folders (`org.gnome.desktop.app-folders`) hold a fixed list of desktop files, without category rules, in phosh 0.49 and in FuriLabs' 0.58 alike. FuriLabs' public code creates no folder; Andromeda's only grouping is `data/andromeda.menu` (an XDG menu, which phosh does not read). A folder made by hand in the app grid works as for any app.

## Hardware video decoding

Android lists Qualcomm's decoders (`c2.qti.*`, run from the host's vendor, item 32) ahead of the software ones, for H.264, HEVC and VP9. AV1 has software decoders only (`c2.android.av1`, ffmpeg's): the SM6375 has no AV1 hardware. The NewPipe test (Big Buck Bunny, H.264) used `c2.qti.avc.decoder`.

**Checked 2026-12-19, VP9 and HEVC** (the kernel's video driver logs each hardware session's codec when it closes; `dmesg` is readable without root):
- NewPipe, a YouTube video in WebM at 720p60 (VP9): a hardware decoder session for 186 s, closed as `vp9d`.
- Glimpse (the gallery), an HEVC clip (1280×720, 60 fps, Main profile, MP4, made with libx265 and put in `Download` through the shared folder): a hardware session for 24.6 s, closed as `h265d`.
- So Android apps use the hardware decoders for all three codecs the chip has. Android's media service probes the codecs when it starts (a burst of `vp9d`, `h264e`, `h265e` sessions opened and closed).
- The video hardware is shared with the external desktop's stream ("Android apps and the external desktop" in `docs/desktop-convergence.md`).
