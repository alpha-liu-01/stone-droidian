# Droidian for the Redmi Note 12 5G (stone)

A port of [Droidian](https://droidian.org) (Debian 13 with the Phosh mobile shell, on Halium) to the Xiaomi Redmi Note 12 5G (device tree `stone`).

- **Android side:** Halium 14 (UBports' generic arm64 system image) runs in a container on the crDroid 14 vendor. This is the same base as the Ubuntu Touch port [stone-ut](https://github.com/alpha-liu-01/stone-ut).
- **Kernel:** crDroid's 5.4 kernel for sm6375, plus the patches in `kernel/patches/` (kernel `#23`).
- **Boot:** a small busybox initramfs. It mounts the `userdata` partition, which holds the Droidian root filesystem, and builds the layout Droidian expects. The root filesystem is Droidian's own Phosh phone image (101 snapshot, with the api34 packages from Droidian's `next`), plus this port's layer.
- **Android apps:** [Andromeda](https://github.com/alpha-liu-01/andromeda), FuriLabs' Waydroid fork, with LineageOS 23.2 images. Android is off until you turn it on.
- **Addons:** the graphics stack, Android apps and the external desktop come from three addons any Droidian phone can install, which started in this port: [droidian-graphics-addon](https://github.com/alpha-liu-01/droidian-graphics-addon), [droidian-android-addon](https://github.com/alpha-liu-01/droidian-android-addon) and [PocketDesk](https://github.com/alpha-liu-01/pocketdesk). The image carries them; this repository keeps what is stone's own.

This is a community port. It is not affiliated with Droidian, FuriLabs, UBports, Xiaomi or crDroid.

## Status

Tested on one `sunstone_cn` unit (Redmi Note 12 5G, China) in December 2026.

**Works:**
- **Display:** 120 Hz, with a quick-settings tile to switch between 60 and 120 Hz; GPU composition, touch, the display cutout; screenshots, also with Power + Volume Down.
- **GPU for apps:** OpenGL ES; Vulkan 1.3 (Turnip); OpenGL 4.6 for X11 programs (Zink).
- **Telephony:** calls and SMS (SIM slot 1), mobile data, VoLTE, MMS, 5G (NSA).
- **Connectivity:** Wi-Fi and hotspot; Bluetooth, including audio and LE keyboards.
- **Audio:** speaker, earpiece, 3.5 mm and USB headsets, in-call volume.
- **Camera:** photos and video, with flash; the flashlight; hardware H.264 decoding for video players.
- **Sensors:** rotation, ambient light, proximity, compass.
- **Location:** GNSS.
- **Fingerprint:** unlock with the sensor in the power key, also from a blank screen.
- **USB:** MTP, and a USB network for ssh. Also microSD, the IR emitter, vibration.
- **Power:** offline charging; the clock is kept across reboots. Standby with the screen off draws about 21–34 mA, around 6 days from a full battery.
- **Android apps:** Andromeda with GPU graphics, the camera, sound, and app icons in Phosh. Apps install from GNOME Software (F-Droid repositories) or as APK files.
- **External desktop:** a full GNOME desktop beside Phosh, on a computer's screen over one USB cable, at up to 120 frames a second. The receiver is [PocketDesk](https://github.com/alpha-liu-01/pocketdesk): a window on a Linux computer, or a single-board computer as a dock. Keyboard and mouse, sound and the computer's microphone, the clipboard both ways; it starts when the receiver connects, stops after a while without one, and turns the phone's screen off meanwhile. Chromium there decodes video in hardware. Settings in the *External Desktop* app ([install guide](docs/install.md#external-desktop), [development log](docs/desktop-convergence.md)).

**Known issues:**
- Only SIM slot 1 is used: with both slots on, ModemManager got the empty one ([hardware log](docs/roadmap-05-hardware.md), items 2 and 25).
- No deep sleep: the phone stays awake with the screen off, at the low standby current above.
- Rarely, the compositor crashed inside the Adreno driver while Android was running, and the session restarted (`docs/roadmap-05-hardware.md`, item 16). On the Nothing Phone the same crash was heap corruption from phoc's idle-inhibit code, fixed in phoc since 2026.12.21. It was never reproducible on stone, so the fix is not confirmed here.
- Firefox decodes video in software. Android apps decode H.264, HEVC and VP9 in hardware, and so does Chromium on the external desktop for H.264 and VP9 (chromium-droidmedia); AV1 has no hardware decoder on this chip.
- The battery's time-left estimate jumps around.
- The external desktop: once, the compositor crashed as the desktop was being stopped, and the phone's session restarted; it didn't happen again in 12 tries. Android apps open on the phone's screen only, and aren't listed on the external desktop. The phone's video hardware is shared by the external desktop's stream and any video played (see the install guide).
- System services that start with the screen off can take about 20 s (mobile-power-saver's power settings). `timedatectl` or `hostnamectl` run from a terminal then time out; run them again.
- The proximity sensor doesn't block the fingerprint sensor in a pocket. Five wrong touches lock it for 30 s.
- Not checked: the second SIM, Bluetooth headsets other than the one tested, the recovery in the boot image.

### Variants

| Model | Codename | Status |
|---|---|---|
| Redmi Note 12 5G (China) | `sunstone_cn` | tested |
| Redmi Note 12 5G (India, global) | `sunstone` | untested; stone-ut works on the Indian model. The global model's NFC is hidden by this port |
| POCO X5 5G | `moonstone` | untested |

The display, audio and camera settings were made on `sunstone_cn`. Reports from other models are welcome.

## Install

See [docs/install.md](docs/install.md). Installing erases the phone. It needs an unlocked bootloader and crDroid 14.0 v10.11. The images are on the [releases page](https://github.com/alpha-liu-01/stone-droidian/releases).

## Build

The build runs on an x86_64 Linux host without root. It needs Docker (the user in the `docker` group), `/dev/kvm`, and about 80 GB free in the work directory `STONE_BUILD` (set it: the default is the maintainer's build drive).

```sh
sh boot/build.sh              # boot images -> $STONE_BUILD/out/boot/
sh rootfs/build.sh release    # root filesystem -> $STONE_BUILD/out/stone-droidian-rootfs-release.img
bash tools/release.sh TAG     # compress, checksums, notes, a draft GitHub release
```

- **The root filesystem** (`rootfs/build.sh`) runs Droidian's own debos recipe (`droidian-images/droidian`, pinned commit) in the `godebos/debos` container, and adds this port's layer (`rootfs/stone.yaml`, `rootfs/setup-stone.sh`, `rootfs/overlay/`). It needs:
  - the Halium 14 image (`STONE_GSI`), which stone-ut's `tools/fetch-inputs.sh` downloads and checks;
  - the packages in `rootfs/next-debs.lock`, which the build fetches and checks;
  - this port's builds of Droidian packages, in `$STONE_BUILD/debs-stone/`, checked against `rootfs/stone-debs.lock`. `rootfs/patches/README.md` gives each one's upstream commit and patches;
  - the three addons' built repositories (`ADDON_REPO`, `ANDROID_ADDON_REPO`, `POCKETDESK_REPO`; each addon's `build/build.sh` and `build/make-repo.sh`), checked against `rootfs/graphics-addon-debs.lock`, `rootfs/android-addon-debs.lock` and `rootfs/pocketdesk-debs.lock`, and pinned above the rest.
- **Release and personal builds.** Without `release`, the image is a personal build. It carries ssh host keys made once on the build machine, and `SSH_PUBKEY` as the login key, so `tools/phone` reaches the phone over USB from the first boot. A release image carries neither, and makes its own host keys and machine ID on the first boot.
- **The boot image** (`boot/build.sh`) packs a kernel built from [the kernel fork](https://github.com/alpha-liu-01/android_kernel_xiaomi_sm6375) (tags `boot-<first 8 hex of the image's SHA256>`), `boot/init`, the vendor fixups and stone-ut's recovery ramdisk. It also builds the debug images (`trace`, `logs`, `disk`; [boot/README.md](boot/README.md)).
- **The Android images** are built by `tools/waydroid/build.sh` and released with Andromeda; see [docs/android-support-packaging.md](docs/android-support-packaging.md).

## Repository layout

| Path | What |
|---|---|
| `rootfs/` | The root filesystem recipe and overlay, the package locks (stone's own builds and the three addons'), patches to Droidian packages (`patches/`), the Android image package (`packages/andromeda-images-stone`) |
| `boot/` | The initramfs (`init`), the vendor fixups, the debug images, an off-device test |
| `kernel/` | Kernel patches (`0001`–`0015` from stone-ut, `0016` the battery's power-supply ABI), config, the ntsync module |
| `tools/` | `phone` (ssh over USB), `phone-push`, `phone-apt`, `mkbootimg`, the release scripts, measurement and test scripts, `waydroid/` (the Android image build) |
| `carryover/` | stone-ut files not adopted yet ([carryover/README.md](carryover/README.md)) |
| `docs/` | The development log: [feasibility](docs/feasibility.md), [root filesystem](docs/roadmap-01-rootfs.md), [boot](docs/roadmap-02-boot.md), [flash](docs/roadmap-03-flash.md), [display](docs/roadmap-04-display.md), [hardware](docs/roadmap-05-hardware.md), [release](docs/roadmap-06-release.md), [the move to the addons](docs/roadmap-07-addons.md); [Android apps](docs/android-apps.md) and [their packaging](docs/android-support-packaging.md); a [porting guide](docs/android-porting-guide.md) for Andromeda on other Halium devices; [desktop convergence](docs/desktop-convergence.md) (the external desktop) |

## Licence

MIT for this repository's own files ([LICENSE](LICENSE)). Files that were already under another licence keep it: the kernel patches GPL-2.0, the files from stone-ut GPL-3.0, the patches to other projects those projects' licences. [NOTICE](NOTICE) lists them, and the texts are in `licenses/`.
