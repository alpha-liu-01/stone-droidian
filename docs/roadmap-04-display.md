# Stage 4: container and display

Stage 4 of the route in `docs/feasibility.md`: from the stage 3 system (it boots, the Android container runs, ssh works over USB, the screen is black) to phosh on the screen. Phosh runs on phoc's hwcomposer backend; phoc on DRM is the fallback.

## Decisions

- **Work on the running phone over ssh** where possible. A change that must survive a rebuild goes into `rootfs/overlay/` at the same time.
- **Packages for debugging** (gdb and the like) are installed on the phone through the local package cache, over an ssh reverse tunnel (the phone's port 3142 to the cache). The phone has no other network. These packages are not part of the image.

## 1. Why phoc dies

Goal: find what kills phoc on every start, and fix it.

### Planned steps

1. Reproduce by hand: stop `phosh.service`, start the composer, and run phoc on the hwcomposer backend alone, with `phosh.service`'s environment.
2. Vary one thing at a time: `GLIBC_TUNABLES` (UT's static TLS fix), then `HYBRIS_LD_LIBRARY_PATH`.
3. Get a backtrace for whatever is left.

### Implementation notes

**The library path.** Boot 1's crash reproduces by hand: phoc prints `cannot locate symbol "_ZN7android15PermissionCache15checkPermissionERKNS_8String16Eij" referenced by "/android/system/lib64/libgui.so"`, then aborts at `linker_tls.cpp:93`.
- `GLIBC_TUNABLES=glibc.rtld.optional_static_tls=4096` changes nothing. The TLS check is only the linker cleaning up after the failed load.
- With `HYBRIS_LD_LIBRARY_PATH=/system/lib64:/apex/com.android.vndk.v34/lib64:/vendor/lib64/hw`, the value `droidian-quirks-api34` sets in `/etc/profile.d/zz-hybris-ld.sh`, phoc goes further. The hwcomposer backend starts, EGL (Adreno) comes up, and the output `HWCOMPOSER-1` is added (70 mm × 155 mm).
- In AOSP, `PermissionCache` is left out of the vendor/VNDK build of `libbinder`. Without the path, libhybris' default loads the VNDK `libbinder`, and `/system`'s `libgui.so` fails against it.
- `phosh.service` never sees that path. `/usr/bin/phosh-session` starts phoc directly; only gnome-session goes through `bash -l`.

Fix: `rootfs/overlay/etc/systemd/system.conf.d/60-stone-hybris.conf` (`DefaultEnvironment=` for every system service) and `etc/environment.d/60-stone-hybris.conf` (the user manager), both with the same value.

**What's left.** With the path, phoc segfaults (exit 139) right after `output_commit: unable to change display power mode`.

That segfault is only the exit. The backtrace (gdb 16.3, installed through the cache) is `0x0` ← `wl_display_destroy` ← `g_object_unref` ← `main`: a NULL listener while phoc tears down after its `-E "sleep 3"` command ended. phoc ran normally for those 3 seconds. Under `phosh.service` the command is gnome-session, which stays.

### Events

- 15:52: the two configuration files copied to the phone, `systemctl daemon-reexec`, `systemctl show-environment` shows the path. `phosh.service` started, and phoc, gnome-session and phosh stayed up (`Enabling shell mode`, `Output 'HWCOMPOSER-1' added`).

## 2. Phosh on the panel

Goal: the shell on the screen, usable by touch.

### Implementation notes

The user went through the setup and reached the desktop. Their report (2026-12-13):

| Works | Doesn't work |
|---|---|
| display at 1080×2400, 120 Hz out of the box (DRM modes `1080x2400x120`); GPU rendering (Adreno 619, GLES 3.2), much smoother than the first attempt | camera |
| touch, the setup wizard, the desktop | autorotation |
| Wi-Fi | sound: no output, no input |
| manual brightness slider | baseband (calls, SMS, data) |
| flashlight | Bluetooth |

- phosh logs `Failed to set gamma for HWCOMPOSER-1`, so night light won't work on this backend.
- There is no on-screen keyboard service (`sm.puri.OSK0`) at the first start; the setup wizard managed without it.

**The power key.** logind now handles short presses ("Power key pressed short", five of them) without trouble. The reset at the end of stage 3's boot 1 happened while phosh and the composer were crashing in a loop. It hasn't happened again.

## 3. Cold boot with the normal image

Goal: everything above without a hand on the phone, from `boot-droidian.img`.

### Implementation notes

- `systemctl reboot --reboot-argument=bootloader` reboots into fastboot after a clean shutdown, so timekeeper's `ExecStop` (`timekeeper store`) runs. It wrote `/data/time/timekeep` (offset 1793246346). `/data` is `/android/data`, which is the bind of `/userdata/android-data` that the init reads.
- `boot-droidian.img` flashed to `boot_b` (`3971221e…`), 11:02.
- ssh 17 s after `fastboot reboot`. The init logged `clock set to 1797177774 (RTC 3931428 + timekeep offset 1793246346)`. `phosh.service` came up by itself, with no resize (no gap left).
- Failed units: `bluebinder` and `lxc-net`. `iio-sensor-proxy` came up this time.

## 4. The rest of the feasibility checklist

- **vndservicemanager** runs, with Droidian's `LD_PRELOAD` of `libselinux_stubs.so` and without stone-ut's binary patch (stage 2's decision). `servicemanager`, `hwservicemanager`, the composer, the audio HAL, the Bluetooth HAL and both `qcrild` instances run in the container.
- **netd** isn't started, and nothing has needed it so far. UT needed a stub; that comes back only if something waits for it.
- **Static TLS:** not needed for phoc (item 1). It may still matter for libhybris programs started from a plain ssh command, as on UT.
- **70-sunstone.rules:** not needed for the GPU or the composer. Droidian's own `70-droidian.rules` covers them. The other nodes are checked as each stage 5 part needs them.

## State of the phone

The phone runs `stone-droidian-rootfs-p1.img`, plus three changes made by hand:
- `/etc/systemd/system.conf.d/60-stone-hybris.conf`
- `/etc/environment.d/60-stone-hybris.conf`
- gdb (and its dependencies) from the cache

The two files are in `rootfs/overlay/`; gdb isn't part of the image. `boot_b` holds `boot-droidian.img`.

## Result

Phosh runs on the hwcomposer backend at 120 Hz with GPU rendering, and it starts by itself from a cold boot. The clock survives reboots. Wi-Fi, brightness and the flashlight work. Next is stage 5, the carried-over hardware support:
- audio, with the UCM card and the call router;
- the modem through ofono;
- Bluetooth;
- GNSS.

Stage 6 covers the camera and the sensors (autorotation).
