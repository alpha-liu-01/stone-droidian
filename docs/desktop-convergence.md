# Desktop convergence: investigation

Goal: a desktop on an external monitor, with keyboard and mouse, from a phone whose only port is USB 2.0 without DisplayPort alternate mode. The FuriLabs FLX1s does this. Latency matters most.

This is the investigation (2026-12-17): what FuriLabs built, what can be reused here, the routes open to stone, and a first measurement of the phone's hardware encoder. Nothing of the desktop is implemented yet.

## Answers first

- **What runs on FuriLabs' external monitor is GNOME Shell, not Phosh.** It runs *at the same time as* Phosh, in the same user session. Phosh keeps the phone's screen, and a second compositor (GNOME Shell on FuriLabs' patched mutter) draws the external desktop. It is not Phosh's built-in docked mode.
- **Both run at once because GNOME Shell runs "nested" and offscreen.** It doesn't drive any display itself. It renders into GPU buffers, through Phosh's compositor (phoc) for GPU access, and hands each frame to a separate program. That program shows the frames on the USB display.
- **The USB display is a DisplayLink dock** (the FLH1 Convergence Hub, Synaptics DL-6950 chip). DisplayLink compresses the picture enough for USB 2.0. Its Linux driver is open source in the kernel (`evdi`) but proprietary in userspace (DisplayLink Manager).
- **Almost all of FuriLabs' part is open source** (GPL): the mutter and gnome-shell patches, the frame streamer, the input redirector and the External Displays app. It is built on libhybris, the same Android-GPU layer stone uses. The pieces after the streamer are not tied to DisplayLink: they work with any display that Linux exposes as a KMS device.

## What FuriLabs built

Read from their public repositories (github.com/FuriLabs, 2026-12-17).

| Part | Repository | What it does |
|---|---|---|
| External Displays app | `external-displays` (Python, GTK 4) | The user's switch. It checks for the dock (USB), starts the services below, then turns the phone's screen into a touchpad, a keyboard and modifier keys for the external desktop. |
| `externaldisplay.service` | same, `data/start-externaldisplay` | A user service. It starts `mutter-furios-screencast-streamer` and `gnome-shell --wayland --nested` on its own socket (`wayland-1`), with `GNOME_SHELL_SKIP_DBUS=1` and `GNOME_SHELL_DISABLE_OSK=1`. |
| mutter fork | `mutter` (Debian's 50.x plus 8 commits) | See below. |
| gnome-shell fork | `gnome-shell` | Small changes: the D-Bus services are skipped, because Phosh already owns those names on the session bus. The on-screen keyboard and IBus are turned off. D-Bus-activatable apps are launched directly in the nested setup. |
| Streamer | `mutter-furios-screencast-streamer` (C, ~4,200 lines) | Takes mutter's frames and shows them on a DRM/KMS device (`--card 1`), with page flips timed to its vblank. |
| Input redirector | `input-redirector` (C) | A D-Bus service. It feeds key, pointer, scroll and touch events from the app (and from chosen input devices) into the nested GNOME Shell, through the virtual keyboard and virtual pointer Wayland protocols. |
| DisplayLink | `displaylink-driver.service`, package `evdi-userspace` | The `evdi` kernel module makes a virtual DRM device (`/sys/class/drm/card1`). DisplayLink's proprietary manager compresses whatever is shown on it and sends it to the dock. FuriLabs' repositories don't contain these parts; they come from their package archive. |
| WiDiStream | `widistream`, `widistreamd` | A fork of gnome-network-displays: Miracast and Chromecast. Its description talks of streaming video files. `widistreamd` has a MediaTek Wi-Fi manager. It isn't part of the desktop pipeline. |

**The mutter commits** (FuriLabs' `mutter`, on Debian's 50.5):

| Commit | Lines | What |
|---|---|---|
| `a0688383f` backend: offscreen Wayland nested backend | +4,394 | GNOME Shell without a display. It connects to the host compositor (phoc) only for EGL: `eglGetPlatformDisplayEXT(EGL_PLATFORM_WAYLAND_KHR)` with pbuffer configs. It draws its monitors into offscreen Cogl framebuffers and serves apps on its own Wayland socket. The commit says why: "to run GNOME Shell headless with hardware rendering". |
| `eb38e4d17`, `f9aa3fa2e` | +100 | Wire the backend into core and meson. |
| `5d34f8489` backend: screencast through memfd | +3,014 | D-Bus API `io.furios.Mutter.ScreenCast`: session, stream, `GetMemfd`, `FrameReady`/`FrameReadyWithDamage`, `RequestFrame`. Frames are copied into shared memory (CPU readback). |
| `b4c20337d` backend: native buffer backend | +2,006 | No copies. The frame is blitted on the GPU into a gralloc buffer (`eglHybrisCreateNativeBuffer`, from libhybris' `EGL_HYBRIS_native_buffer2`). The buffer's dma-buf goes over D-Bus. The streamer imports it into DRM (`drmPrimeFDToHandle`, `drmModeAddFB2WithModifiers`, linear) and flips to it. Optional Android native fences (`FrameReadyWithFence`, plane `IN_FENCE_FD`) replace a `glFinish` per frame. |
| `84c741671`, `478a46ad5` | +1,197 | The `virtual_keyboard_unstable_v1` and `wlr_virtual_pointer_unstable_v1` protocols, for the input redirector. |
| `730c9e873` | +39 | Set `DISPLAY` later at startup (Xwayland). |

**Why this design, and why upstream GNOME can't simply be used.** Upstream mutter can run headless with virtual monitors (`--headless --virtual-monitor`, used by GNOME Remote Desktop). That uses its native backend, which needs a DRM render node with GBM. On Halium the GPU is reached only through Android's drivers via libhybris (Adreno through KGSL on stone), with no GBM. stone does have `/dev/dri/card0` and `renderD128`, but they belong to Qualcomm's display driver, which Android's composer holds, not to the GPU. FuriLabs' nested backend borrows phoc's EGL instead.

**What FuriLabs says about latency:** "Less input lag when using an external monitor for interactive work", and "fewer dropped frames during demanding workloads such as video playback, screen sharing, and gaming". That's FuriLabs' post "External Display updates" (furilabs.com/blog, 2026-11-29, release 14.1.0), which gives no figures. The fences above are probably part of that.

## What carries over to stone

- **libhybris, gralloc, dma-buf, native fences:** the same mechanisms here. Stone's wlroots already imports gralloc buffers (`android_wlegl`), and the Adreno driver exports native fences.
  - FLX1s is MediaTek. Its gralloc handle holds a MediaTek "gralloc_extra" fd, the dma-buf and an ashmem fd.
  - Qualcomm's gralloc handle has a different layout. The streamer already tries each fd until one imports, so that may just work.
  - The risk is the buffer's layout. The streamer asks for `DRM_FORMAT_MOD_LINEAR`. Qualcomm gralloc may hand out UBWC-compressed buffers for GPU-rendered usage, so the usage flags must ask for linear.
- **GNOME Shell next to Phosh:** Droidian's archive has GNOME Shell and mutter 48.4 (Debian trixie). FuriLabs' patches are on mutter 50, so they need porting to 48 (about 10,000 added lines, mostly new files), or newer GNOME built for trixie.
- **The phone's own frames reach phoc** through stone's wlroots (`libwlroots12a` +stone5). The nested GNOME Shell is one more phoc client for EGL, but it puts no window on the phone's screen.
- **USB on stone:** the Type-C port is dual-role (`/sys/class/typec/port0`: `port_type` dual, now device and sink). Host mode, which a DisplayLink dock needs, is there; it hasn't been tried. Charging while hosting needs a dock that supplies power, as the FLH1 does.
- **The kernel** has `CONFIG_DRM`, the KMS and GEM-shmem helpers, LZ4, xHCI and HID. It has no USB display driver (`CONFIG_DRM_UDL` is off; GUD is newer than 5.4). `evdi` would be an out-of-tree module, like ntsync.
- **The hardware video encoder:** Qualcomm's Codec2 encoder, reachable through gst-droid (`droidvenc`, `docs/roadmap-05-hardware.md` item 15), and the V4L2 nodes `/dev/video32`/`33`. This is what makes streaming over a network practical.

## Routes for stone

USB 2.0 carries about 35–40 MB/s in practice. An uncompressed 1080p60 desktop is about 500 MB/s, so every route compresses or sends only what changed.

| Route | How the picture gets out | Needs | Latency (estimate) | Open source |
|---|---|---|---|---|
| **A. DisplayLink dock** (FuriLabs' route) | Streamer → `evdi` → DisplayLink Manager → dock | A DisplayLink dock with power pass-through; `evdi` built for kernel 5.4; DisplayLink Manager for arm64 (FuriOS runs one, so it exists; its licence and availability are to be checked) | low, one or two frames (DisplayLink's codec) | No: DisplayLink Manager is proprietary |
| **B. GUD display** (Generic USB Display) | Streamer → `gud` (a KMS device) → USB → a small computer acting as the display (Raspberry Pi Zero 2 W or Pi 4 in USB device mode) → HDMI | The `gud` host driver backported from Linux 5.13 to 5.4; the GUD gadget on the Pi (`notro/gud`) | very low per update (no encoder; LZ4 and damaged areas only), but full-screen motion is limited by USB 2.0 (a few full 1080p frames a second) | Yes, all of it |
| **C. Hardware H.264 over the USB network**, PC or single-board computer as the receiver | Mutter's frames → Codec2 H.264 encoder → RTP over the existing NCM link → decode → screen | A sender (GStreamer with `droidvenc`, or V4L2); a receiver program on the PC/SBC that also sends keyboard and mouse back | about 30–60 ms in total (encode, transfer and decode, each a few ms to about 15), to be measured | Yes |
| **D. The same over Wi-Fi** | as C, over Wi-Fi | as C | C plus Wi-Fi jitter | Yes |
| **E. Miracast** (gnome-network-displays, FuriLabs' WiDiStream) | H.264 to any Miracast TV or dongle | Wi-Fi Direct on stone's Wi-Fi chip (untested) | usually 100–300 ms (the TV buffers) | Yes, on the phone's side |

Notes on the routes:
- **A** needs nothing new from FuriLabs: their streamer, mutter and gnome-shell would run unchanged apart from the port. It's the only route that is proven on a USB 2.0 phone. It depends on a proprietary binary and specific hardware.
- **B** reuses the same streamer, since GUD is a KMS device too. It replaces DisplayLink with open hardware and software. The phone is the USB host, as in A, so it has the same power question. Its weak spot is bandwidth for video: GUD sends raw (LZ4-compressed) pixels, so it suits office work more than films.
- **C** turns the arrangement around: the phone stays a USB *device*, as now, and the receiver powers it over the same cable. That also settles charging. The PC is a quick first receiver for testing; an SBC behind the monitor later makes a dock. Video and motion stay smooth, because H.264 handles them well. Latency depends on the encoder's low-latency settings (no B-frames, slices, one frame in flight), and those have to be measured on SM6375. Input goes back over the same link into the input redirector.
- **D** is C without the cable; the latency costs are Wi-Fi's.
- **E** works with TVs without extra hardware, but its latency suits films more than desktop work.

**One more option for the desktop itself, not the transport:** phoc could add a virtual (headless) output beside the phone's screen. wlroots has the headless backend. Phosh's docked mode would then extend onto it, with one session and apps movable between screens, and frames captured with `wlr-screencopy` or dma-buf export for any of the routes above. But phoc doesn't create such outputs today, and Phosh's docked mode is a phone shell with floating windows rather than a desktop. FuriLabs chose a full GNOME Shell instead.

## Suggested plan

1. **The external desktop, common to every route:**
   - Port FuriLabs' mutter commits (nested backend, memfd screencast, virtual keyboard and pointer) to Droidian's mutter 48.4, and the gnome-shell changes to 48.4.
   - Run GNOME Shell nested next to Phosh on stone.
   - Check it with the streamer's memfd backend writing to a file or a test sink.
2. **The native buffer path on Qualcomm gralloc:** linear buffers, dma-buf import, native fences. This removes the CPU copies, which matters for latency at 1080p.
3. **The input redirector and the External Displays app** (the touchpad and keyboard on the phone's screen), packaged like the Andromeda pieces.
4. **The first transport.** Route C to a PC needs no new hardware: H.264 over the USB network with a small receiver, and measured glass-to-glass latency (a camera filming both screens, or timestamps in the frames). Route A or B follow if the hardware is at hand.
5. **Later:** an SBC receiver as a dock (C), Wi-Fi (D), and documentation for other Halium devices (`docs/android-porting-guide.md` has the pattern).

## The maintainer's answers (2026-12-17)

1. **Hardware:**
   - A DisplayLink dock, the Lenovo ThinkPad USB 3.0 Pro Dock (DK1522). Whether it works on USB 2.0 is unknown.
   - No single-board computer. One will be bought only if the encoding side is fast enough.
   - A Linux PC, the build machine.
2. **Mutter 48 first:** port FuriLabs' patches to Droidian's mutter 48.4.
3. **Encoder latency:** unknown, so measured below.
4. **Host mode with power at the same time:** stone does it (the maintainer).
5. **Qualcomm gralloc and linear buffers:** unknown, so still open.

## The DK1522 dock

Seen on the build machine, where it is plugged in:
- Its DisplayLink device is `17e9:433f` ("ThinkPad USB 3.0 Pro Dock"), a DL-3 generation chip, connected at 5 Gbit/s.
- The dock also has a hub (`17ef:1016`/`1017`).
- It runs from its own power adapter, and its upstream port feeds no power back. With this dock, stone would be the USB host on battery, not charging.

**On stone (2026-12-17, the maintainer plugged it in).** No driver was needed for this.
- **The port:** it switched by itself. `/sys/class/typec/port0` went to `data_role` host and `power_role` source.
- **Enumeration:** the xHCI controller enumerated the dock at high speed (480 Mbit/s):
  - the hub `17ef:1016`, with a second hub `17ef:1017` behind it;
  - the DisplayLink device `17e9:433f` (USB 2.10, one configuration, self-powered).
- **The DisplayLink device's interfaces at USB 2.0:**

  | Interface | Class | Endpoints | Driver |
  |---|---|---|---|
  | 0 | vendor-specific (`ff/00/03`) | bulk OUT `0x02` and bulk IN `0x84`, 512 bytes each | none yet: this is DisplayLink's video interface, for DisplayLink Manager through `evdi` |
  | 1 | `fe/01/01` (DFU, firmware update) | | |
  | 2–4 | USB audio | | `snd-usb-audio` ("Lenovo Audio"), working |
  | 5–6 | CDC NCM ("Lenovo Giga Ethernet") | | none: `CONFIG_USB_NET_CDC_NCM` is off in stone's kernel |

- So the dock's video function is offered over USB 2.0, and the next test is whether DisplayLink Manager drives it at a usable rate.
- **The phone runs on its battery while hosting:** it was discharging at 281 mA (screen on, the dock attached).
- **The USB network link is gone while the dock is attached:** the port is a host. ssh works over Wi-Fi instead (10.0.0.118, the same host key).

**DisplayLink's software:**
- `evdi` is in Droidian's archive as `evdi-dkms` 1.14.8, but it would be built against stone's 5.4 kernel as an out-of-tree module, like ntsync.
- DisplayLink Manager is proprietary, and it encodes the picture on the phone's CPU. Its arm64 build exists, since FuriOS runs it.
- **revdi** (github.com/FireBurn/revdi) is an early Rust rewrite of `evdi` and `libevdi`. It mentions an open DL3 control-plane driver ("vino") and starts on a DisplayLink Manager replacement, targeting DL3 docks like this one. It needs a current kernel with Rust DRM bindings, so it is no use on 5.4. Worth watching.

## Measured: DisplayLink on stone over USB 2.0 (route A)

**Setup (2026-12-17, the maintainer's go-ahead):**
- **DisplayLink's Ubuntu package 6.4.0-22** (2026-10, `DisplayLink USB Graphics Software for Ubuntu6.4-EXE.zip`) from synaptics.com.
  - Its SHA256 `7e1a81d2…296d` matches the Arch package's.
  - The `.run` installer was unpacked without running it: its embedded tar.gz was cut out at the header's offset and checked against the header's MD5.
  - The download and the unpacked files are on the build drive under `displaylink/`. Synaptics' licence (`LICENSE`) stays with them; nothing of it goes into this repository.
- **`evdi` 1.15.1** (the package's `evdi.tar.gz`) built as an out-of-tree module against kernel `#23`'s tree. Same toolchain and flags as `#23` (clang 21, `LLVM=1`), so the vermagic is `5.4.283~positron/42e99ef7 SMP preempt mod_unload modversions aarch64`. It built without a change or a warning.
- **On the phone:**
  - the module is `/lib/modules/stone/evdi.ko`, loaded by hand with `insmod … initial_device_count=1`;
  - `libevdi.so.1.15.1` is built on the phone;
  - `DisplayLinkManager` (aarch64, needs glibc 2.30, `RUNPATH $ORIGIN`), its `libusb` and the `.spkg` firmware files are in `/opt/displaylink`, as the installer lays them out;
  - DisplayLink Manager runs by hand as root from `/opt/displaylink`. There's no service and no udev rule yet, so none of this survives a reboot.
  - Tools installed for the tests: `libdrm-dev`, `libdrm-tests`, `pkgconf`, `make`, `strace`.

**What happened:**
- `evdi` made `card1` with a `DVI-I-1` connector. DisplayLink Manager opened the dock (`/dev/bus/usb/002/…`), reset it once (it re-enumerated) and talked to it normally: it claims interface 0, and its bulk transfers complete.
- **With the monitor on the dock's DVI port, the dock reported no monitor.** DisplayLink Manager never asked `evdi` for a display, and the connector stayed disconnected, also after a restart.
- **On the dock's DisplayPort output it worked at once:**
  - `evdi: Attaching to usb:2-1.1` … `Connector state: connected`;
  - the monitor's EDID: 600×340 mm (27"), 27 modes, native 2560×1440 at 59.95 Hz.
- DisplayLink Manager's own logs (`DisplayLinkManager.log`, `FirmwareTrace.log`) are encrypted.

**Rates** (`tools/convergence/kmsflip.c`: a mode set, then page flips between two dumb buffers, waiting for each flip's event; 1920×1080):

| Content | Pacing | Frames/s accepted | Flip → event, p50 / p99 (ms) | DisplayLink Manager CPU |
|---|---|---|---|---|
| still | as fast as accepted | 140.7 | 7.0 / 9.3 | about 91 % of a core |
| a 256×256 square moving | as fast as accepted | 153.9 | 5.1 / 14.6 | about 107 % |
| every pixel changing | as fast as accepted | 18.5 | 50.6 / 97.9 | about 87 % |
| a 256×256 square moving | 60 per second (as a compositor) | 60.0, none late | 2.5 / 4.5 | 78 % |
| nothing (picture standing) | none | — | — | about 0.1 % |

**Reading the numbers:**
- **The monitor showed the test picture correctly** (the maintainer: the gradient and the moving square).
- **Motion stutters, even with the phone sending exactly 60 frames a second.** The flips are accepted at once, so the stutter comes after `evdi`: DisplayLink Manager takes frames at its own pace, compresses them on the CPU, and the dock shows them on its own clock, without frame pacing to the source. The kernel has no `usbmon` (`CONFIG_USB_MON` is off), so the frames that actually crossed the bus weren't counted.
- **When the whole screen changes**, DisplayLink over USB 2.0 manages about 18 frames a second at 1080p.
- **Desktop work** (small changes) is within its reach. Video and scrolling will look choppy.
- **The CPU cost is real:** about one core while the picture changes, close to nothing while it doesn't.
- **Power:** the phone drew 372 mA from its battery while hosting the dock (screen on, picture still); this dock doesn't charge it.
- **Not measured:** the time from a flip to light on the monitor. That needs a camera, or a photodiode on the monitor.

**For the routes:** DisplayLink works on stone over USB 2.0 and needs nothing beyond `evdi` and the proprietary manager, so FuriLabs' route is open as it is. Its limits are motion smoothness, about 18 fps for full-screen change at 1080p, and the CPU. Route C's encoder kept 60 fps at 1080p with every frame out in about 20 ms, so C should do better on motion. Comparing them fairly needs the same test on both, measured on the monitor.

## Porting FuriLabs' mutter and gnome-shell to 48 (the maintainer: mutter 48 first, 2026-12-17)

**Sources:**
- Debian's `mutter` 48.4-2 and `gnome-shell` 48.4-1, the versions Droidian installs. They come from snapshot.debian.org, checked against the `.dsc`.
- FuriLabs' `mutter` and `gnome-shell` at their heads of 2026-12-17. Both are on 51.0.
- The work trees are on the build drive (`src/mutter-port/`, `src/shell-port/`), with Debian's patches applied and one commit per change.

**mutter: `rootfs/patches/mutter/0001`–`0009`, as `debian/patches/stone/`.**
- **FuriLabs' eight commits** (0001–0008, Bardia Moshiri the author):
  - 0001, the offscreen nested backend (28 new files), applied as it is.
  - 0002–0008 had 31 rejected hunks in 15 files: the build files, `meta-backend.c`, `meta-barrier.c`, `display.c`, `meta-context-main.c` and `meta-wayland.c`. They were ported to 48's places, each commit saying how.
  - One real conflict: 48 still has an X11 nested backend behind `--nested`. With `wayland_nested` built in, `--nested` creates the Wayland nested backend instead, as in 51, so FuriLabs' `gnome-shell --wayland --nested` works unchanged.
- **0009 (ours): FuriLabs' new code on mutter 48's API.** About 9,200 lines written against 51. The first build of the patched tree gave about 50 errors:
  - **backend:** 48's synchronous `set_keymap`/`get_keymap`/`lock_layout_group` instead of `set_keymap_async` with `MetaKeymapDescription`; a cursor renderer per input device, not per sprite.
  - **renderer:** 48 has no `MetaRendererEgl`. The Cogl renderer gets a custom winsys instead, as 48's native renderer does: a copy of Cogl's EGL winsys whose EGLDisplay is the render device's (the host compositor's, phoc on the phone, initialized here). FuriLabs' EGL hooks (pbuffer configs, a dummy surface without surfaceless contexts) are its platform vtable.
  - **Clutter backend:** only 48's hooks; 51's sprites, key focus and cursors are gone, and so is `MetaSpriteWaylandNested`.
  - **cursor renderer:** 48's `update_cursor` on a `MetaCursorSprite`, returning TRUE, so the stage paints the cursor into the offscreen view, and with it into the stream.
  - **seat:** `get_pointer`/`get_keyboard`, and `query_state` per device and sequence.
  - **input settings:** the accel profiles without a custom config.
  - **virtual input devices:** 48's scroll event constructors; libxkbcommon 1.8's modifier names defined when missing (trixie has 1.7).
  - **screencast:** `update_logical_state`, `meta-monitor.h`, `MetaCursorSprite`, and `meta_eis_new` taking the device types.
- **It builds:** the whole tree compiles and links in a Debian trixie container (amd64, without libhybris, so without the native-buffer screencast). The only warning in the new code is a variable used only by the native-buffer path.
- **The package:** `mutter 48.4-2+stone1`. The series is in `debian/patches/stone/`, and `debian/control` gains `libhybris-dev [arm64]` and `android-headers-30 [arm64]`, as FuriLabs' does. It is building on the phone with `nocheck`, where meson finds `hybris-common` and `gralloc`, so the native-buffer screencast is compiled there.
- **Build dependencies on the phone:** checked with `apt-get -s` first. 286 packages, nothing removed. Among them are libglvnd's development files, `libgles1`, and NVIDIA's EGL-Wayland platform (for Debian's EGLStream option). These don't touch libhybris' EGL.
  - **Later found (2026-12-18): they included `wireplumber`, which crashes this kernel.** Installing it enabled it under PipeWire (`/etc/systemd/user/pipewire.service.wants/wireplumber.service`). It first ran at the next boot, 21 hours later. It set up the Qualcomm `msm-pcm-afe` PCM, the vendor kernel's `msm_afe_hw_params` wrote past its buffer in `memset` ("Unable to handle kernel paging request … Comm: wireplumber"), and the kernel panicked about 36 s into every boot. The phone looped before `sshd` started.
  - Found from UBports' recovery (Volume Up + Power, root `adb shell`): the Droidian partition mounted read-only with `noload`. `systemd-pstore` had moved each crashed boot's kernel console log to `/var/lib/systemd/pstore/console-ramoops-0`, and the persistent journal showed the loop.
  - **Fixed** by masking it from recovery (`/etc/systemd/user/wireplumber.service → /dev/null`). Droidian's sound is PulseAudio's, and PipeWire runs without a session manager, as before. The image masks it too (`rootfs/overlay/etc/systemd/user/wireplumber.service`, a link to `/dev/null`), so installing it later can't do this to a fresh install. Anything else that opens that AFE PCM through ALSA can crash the phone the same way; a kernel fix is still to do.

**gnome-shell: `rootfs/patches/gnome-shell/0001`–`0007`.**
- FuriLabs' functional commits:
  - `GNOME_SHELL_SKIP_DBUS`: "phosh already provides all this stuff which GS can reuse". Ported: 48's `shell_dbus_init()` takes the replace flag.
  - Apps launched on `GNOME_SHELL_WAYLAND_SOCKET` (two commits).
  - `GNOME_SHELL_DISABLE_OSK` for the on-screen keyboard and IBus (three commits).
  - A null mobile device.
- Six applied cleanly. Two weren't taken: they fix code that 48 doesn't have.
- Also not taken: the upstream, Ubuntu and speed patches in FuriLabs' branch (box shadows, the swipe tracker).
- It compiles in the trixie container against Debian's mutter 48. The package is `gnome-shell 48.4-1+stone1`.

**Built on the phone (2026-12-17):**
- `mutter 48.4-2+stone1`: 2907 build steps, no warning in the new code. Meson found `hybris-common` and `gralloc`, so the native-buffer screencast is compiled.
- `gnome-shell 48.4-1+stone1`. Its build needs `libpulse-dev`, which must match `libpulse0` exactly. The phone has this port's `+stone1` PulseAudio, built without `-dev` packages; its only patch is to a Bluetooth module, so the headers are the same. Droidian's `libpulse-dev` was installed with `dpkg --force-depends` for the build and removed afterwards.
- The packages are on the build drive in `debs-stone/`.
- Installed (with `apt-get -s` first; no removals):
  - the mutter libraries and `-dev`, with `mutter-common` going from 48.4-2 to `+stone1`;
  - `gnome-shell` and `gnome-shell-common`, with 9 runtime packages (6 `gir1.2-*`, `gstreamer1.0-pipewire`).
  - GNOME Shell's session units are static, so nothing starts by itself.

**First run** (`gnome-shell --wayland --nested` with FuriLabs' environment, from the session over ssh):
- It took `wayland-1` next to phoc's `wayland-0`, made the monitor "FuriLabs-Convergence" (1920×1080) and started Xwayland on `:1`.
- **Then it crashed on its first frame:** a NULL call in `cogl_buffer_impl_gl_unmap`, from the journal's vertex upload.
  - Cogl's GLES2 driver offers buffer mapping when GLES 3's `glMapBufferRange` is there, but looks up `glUnmapBuffer` only with `GL_OES_mapbuffer`.
  - Adreno 619 (OpenGL ES 3.2 V@0530.0 through libhybris) lists neither `GL_OES_mapbuffer` nor `GL_EXT_map_buffer_range`, although `glUnmapBuffer` resolves both through `eglGetProcAddress` and from `libGLESv2.so.2`. A small EGL/GLES probe on phoc's Wayland display showed all three.
  - Mutter 51 has the same code. FuriLabs' MediaTek (Mali) driver must list the extension.
  - **Fix: patch 0010** (`cogl/gles2`, ours, worth sending upstream). With `glMapBufferRange` and no `glUnmapBuffer`, it looks the latter up as a core function; without it, mapping through `glMapBufferRange` is not offered.
- With only `libmutter-cogl` rebuilt and swapped in, **GNOME Shell started and stayed up**: "GNOME Shell started"; registering with GDM fails, as expected without GDM.
- **A frame through the screencast** (`tools/convergence/furios-screencast-grab.py`, memfd stream):
  - a valid header: 1920×1080 BGRX, 1 slot, frame counter 2;
  - the overview, rendered offscreen on the Adreno GPU: the top bar (clock, Wi-Fi, volume, battery), the search field, the workspace with Debian's wallpaper, the dash, and the pointer.
- **The API is a pull model:** `RequestFrame` returns at once and starts a frame if the stage has damage. `FrameReady` for the new frame is emitted on a later `RequestFrame`. The test client now polls at 60 Hz.
- **Rebuilding** as `mutter 48.4-2+stone2`, with 0010.

**Next:**
1. Install `+stone2`, and restore the swapped Cogl library by doing so.
2. A test client on `wayland-1`, to see apps drawn into the stream and to time a frame from the client's commit to the stream.
3. The output routes:
   - FuriLabs' streamer onto `evdi` (route A; the dock back on the phone);
   - the stream into the H.264 encoder towards the PC (route C).
4. The input redirector and the External Displays app (the phone as touchpad and keyboard).
5. The native-buffer path on Qualcomm gralloc.

## Route C, first version: H.264 from the nested desktop to the PC (2026-12-17)

**The maintainer asked for it** after the DisplayLink test.

**On the phone, `tools/convergence/stone-cast.c`:**
- It polls `RequestFrame` at 60 Hz on FuriLabs' memfd screencast. Each new frame (the shared header's counter moved) is converted from BGRX to NV12 with libyuv, then queued to the vendor's Codec2 H.264 encoder through libdroidmedia (raw input, 1080p, declared at 60 fps, CBR 20 Mbit/s, a header before each sync frame).
- The access units go to one TCP client (port 5600, `TCP_NODELAY`), each followed by an access unit delimiter.
- `-k` repeats the last frame on a still screen. `-m` measures (below).

**On this PC:** no GStreamer tools, but `mpv`/`ffplay` with NVDEC. To watch:

    mpv --profile=low-latency --untimed --no-cache --hwdec=auto --demuxer-lavf-format=h264 tcp://10.15.19.82:5600

**Things learned on the way:**
- **libdroidmedia leaves the sync flag unset on encoder output.** `stone-cast` finds sync frames by their NAL units (SPS 7, IDR 5); there is about one every 2 s.
- **Encoded frames come back stamped in nanoseconds**, though they go in as microseconds. An early `stone-cast` matched them wrongly, and showed encode times of seconds that weren't real.
- **A raw H.264 stream has no timestamps.** ffmpeg's constant-rate output then keeps one frame per timestamp (2 frames in 12 s), so the measurement uses `-fps_mode passthrough`.
- **The nested desktop's virtual keyboard works:** `wtype -k Escape` on `wayland-1` closed the overview (FuriLabs' patch 0006).
- **Apps on the nested desktop:** the measurement app uses GTK's software renderer (`GSK_RENDERER=cairo`). Which apps get the GPU there was checked later ("Apps on the GPU on the nested desktop", below).

**Measuring the whole chain** (`tools/convergence/latency-clock.py`, `udp-time-echo.py`, `latency-measure.py`):
- On the nested desktop, a fullscreen window shows the phone's `CLOCK_REALTIME` (ms) as a barcode, redrawn every frame.
- The PC estimates the clock offset from 200 UDP round trips over USB (best round trip about 1.9 ms, so the offset is good to about 1 ms).
- `stone-cast -m` reads the barcode from each captured frame. It times drawing → capture and drawing → encoded, and sends both with each frame as an SEI user-data message.
- On the PC, `latency-measure.py` notes each frame's arrival from the SEI, and its decoding by reading the barcode out of ffmpeg's output (software decoder, low-delay flags, cropped to the barcode).

**Results** (1080p60, USB network, the phone's screen on; medians, ms):

| Stage | Median | Notes |
|---|---|---|
| drawn → captured (the frame in shared memory) | 32–40 | the app's software drawing, compositing, mutter's readback of the frame into the memfd, and up to one 60 Hz poll |
| captured → encoded | about 24 | conversion 2–7 ms, encoding 16–18 ms (max about 26) |
| drawn → encoded (phone) | 56–75 | varies with the phone's load |
| encoded → arrived on the PC | about 1 | the USB network |
| arrived → decoded on the PC | about 22 | ffmpeg: about one frame time, plus a few ms |
| **drawn → decoded on the PC** | **81–106** | five runs. Not included: the PC monitor's own delay, on average half a refresh plus its processing |

- **On the PC, ffmpeg's settings changed little:** frame threads, slice threads, one thread and CUDA decoding all gave 81–89 ms. `h264_cuvid` produced no frames in this setup.
- **The phone produced 45–60 new frames a second** with the measurement app drawing a full 1080p window in software at 60 Hz. The encoder kept up with every one.

**So, against the estimate (35–45 ms to the monitor), the first version is at about 90–110 ms. The causes, in order:**
1. **Capture (32–40 ms):** the memfd path reads each frame back from the GPU and copies it. The pull model adds up to a frame. FuriLabs' native-buffer path (a gralloc buffer, a GPU blit, no readback, optional fences) is compiled into `+stone2`, and is next.
2. **Encoder input:** a CPU conversion and a copy of each 3 MB frame through libdroidmedia. A GPU conversion into a gralloc NV12 buffer handed to the encoder would remove both.
3. **The encoder's low-latency mode:** Codec2 has Qualcomm vendor parameters for it, which libdroidmedia doesn't pass.
4. **The receiver's decoder (about 22 ms):** a hardware decoder in a low-latency mode, or a player that shows the frame as it is decoded. The display delay is still to be measured on the monitor itself.

**Still open:** the measurement app's own drawing cost (software, full screen) is part of the first figure; a normal desktop, mostly still, draws less.

## Route C: the native-buffer capture (2026-12-17)

**The maintainer asked to try FuriLabs' native-buffer path against the capture delay.**

**How it differs from the memfd path:**
- `CreateStream` with `backend` `native-buffer`. Mutter blits each frame on the GPU into one of three gralloc buffers (`eglHybrisCreateNativeBuffer`, `RGBX_8888`).
- `GetNativeBufferHandle` returns each slot's serialized native handle: ints, plus two fds (the buffer's dma-buf and a 32 KB gralloc metadata buffer).
- Frames are pushed: `FrameReady(seq, slot)` when mutter publishes one. A `RequestFrame` asks for the next capture.
- `stone-cast -n` maps each slot's dma-buf, brackets the read with `DMA_BUF_IOCTL_SYNC`, and converts from it (`ABGRToNV12`).
- It runs without fences (`use-fences` false, so mutter finishes rendering before publishing). A fence fd comes in the signal message, which a plain GDBus subscription can't reach.

**First try: compressed buffers.**
- The buffers were 8,392,704 bytes, 98,304 more than 1920×1080×4.
- A dump of one (`STONE_CAST_DUMP`) was black, with scattered dots near the barcode's rows.
- With the GPU-only usage FuriLabs chose (`HW_TEXTURE | HW_RENDER | HW_FB`), Qualcomm's gralloc allocates **UBWC**-compressed buffers. Only the GPU and the display engine read those. CPU reads of them were also slow: 15–18 ms to convert, uncached.
- This affects FuriLabs' streamer on Qualcomm as well: it imports the same buffer into KMS as linear. Their MediaTek (Mali) phones have no UBWC.

**Fix: mutter patch 0011 (ours, `+stone3`).**
- A `cpu-read` stream property adds `GRALLOC_USAGE_SW_READ_OFTEN`, which rules UBWC out and makes the buffers cached. Without it nothing changes.
- With it: 8,294,400 bytes (linear), a correct frame, conversion 3–4 ms.
- Tested first with only `libmutter-16` rebuilt and swapped in. Then built as `48.4-2+stone3` and installed (`dpkg -V` clean), and checked again: usage `0x1303`, drawn → captured 16–19 ms, drawn → encoded 36–39 ms. The packages are on the build drive in `debs-stone/`.

**Results** (1080p60, USB, the same measurement as above; medians, ms):

| Stage | memfd | native buffers (`cpu-read`) |
|---|---|---|
| drawn → captured | 32–40 | **17** (max 21–28) |
| drawn → encoded (phone) | 56–75 | **40–41** |
| drawn → arrived on the PC | 57–76 | **42** |
| drawn → decoded on the PC | 81–106 | **61–78** (two runs: 61 and 78) |
| new frames a second | 45–60 | 60 |

- The capture now costs about a frame time: mutter's own composite, its blit, and the push.
- The phone's share is half what it was.
- The PC's decoding share varied between runs, 19 and 36 ms. That's the next thing to look at, along with:
  - the encoder (16–20 ms; Codec2's low-latency vendor parameters);
  - its input (the CPU conversion and copy, 3–4 ms plus libdroidmedia's copy);
  - fences, which take the `glFinish` out of mutter's frame.

## Route C: the receiver (2026-12-17)

**The maintainer asked to work on the decoding delay on the PC.**

**Where the PC's 19–36 ms went:**
- **Not to decoding.** `tools/convergence/stone-recv.c` calls libavcodec directly:
  - it cuts the stream into frames at `stone-cast`'s access unit delimiters;
  - it sends each frame to the decoder (low delay, slice threads) as soon as its last byte has arrived;
  - it reads the barcode from the decoded luma plane.
- Decoding takes 1.1 ms (median) in software with one or four threads, and 1.2 ms with CUDA (NVDEC). Arrived → decoded: 1 ms.
- **So the time went into the ffmpeg command-line chain:** its H.264 parser holding each frame until the next one starts, the queues between its demuxer, decoder, filter and muxer threads, and the two pipes.

**`tools/convergence/stone-view.c`, the viewer:** the same receiving and decoding, then each picture as a GTK 4 memory texture in its own YUV 4:2:0 format (`GDK_MEMORY_G8_B8_R8_420`, BT.709 narrow range), in a GtkPicture. GTK's renderer does the colour conversion on the GPU. With `-m` it takes the presentation time the compositor reports for the frame that first showed each picture (GTK's frame timings, wp_presentation).

**Results** (1080p60, USB, the phone as in the native-buffer section; medians, ms):

| | ffmpeg CLI chain | stone-recv / stone-view |
|---|---|---|
| arrived → decoded | 19–36 | **1** |
| drawn on the phone → decoded here | 61–78 | **43** |
| drawn on the phone → presented on the PC's screen | — | **52–56** (p99 62–65, max 64–72; five 5-s windows, 60 pictures a second) |

- Decoded → presented, about 11 ms, is GTK waiting for its next frame plus the desktop compositor (here GNOME on Wayland, windowed).
- Not included: the monitor's own processing.

**Players:** `mpv` and `ffplay` read a raw H.264 stream through libavformat's demuxer and parser, so they would add the same parser wait. `stone-view` is the receiver to use; build it with `gcc -O2 -o stone-view stone-view.c $(pkg-config --cflags --libs gtk4 libavcodec libavutil)` and run `stone-view [-f] [-m]`.

**Where the 52–56 ms go now:**
1. Drawn → captured on the phone: 17 ms.
2. Captured → encoded: about 23 ms (conversion 3–4, encoder 16–20).
3. The USB link: 1–2 ms.
4. Decoding: 1 ms.
5. Presenting: about 11 ms.

The encoder is now the biggest single step.

## Route C: the encoder (2026-12-17)

**The maintainer asked to work on the encoder delay on the phone.**

**What doesn't move it:**
- **A higher declared frame rate through libdroidmedia** (`enclat`'s new DECLARED_FPS): at 120 fps and up the encoder never produced a frame. Android's logcat aborts here, so there's no codec log.
- **libdroidmedia's H.264 `profile` field:** ignored. The same frames came out at the same speed.
- **Through Android's NDK MediaCodec instead** (`tools/convergence/ndkenc.c`: `libmediandk.so` loaded with libhybris' `android_dlopen`, the frame written straight into the codec's input buffer, libdroidmedia's `droid_media_init()` for the binder thread pool):
  - defaults: 21.1 ms median, p99 about 44 ms;
  - `priority` 0, `operating-rate` 120 or 240, `latency` 1, `max-bframes` 0, `vendor.qti-ext-enc-low-latency.enable`/`.value`: each within ±1 ms;
  - the codec's output format lists only `priority` of these, so whether the others were taken can't be seen.
- **Every frame queued twice**, to raise the input rate the encoder's clock follows: 37.7 ms. At 1080p each encode, even of an unchanged picture, costs about a full frame, so the encoder falls behind.
- **The encoder's clock follows the measured input load**, not the declared rates:

  | Input | p50 (ms) |
  |---|---|
  | 960×540 at 30 fps | 16.7 |
  | 960×540 at 60 fps | 16.2 |
  | 960×540 at 120 fps | 11.2 |
  | 1920×1080 at 30 fps | 29.5 |
  | 1920×1080 at 60 fps | 21.1 |

  The kernel has no debugfs, so `msm_vidc`'s clock-scaling switches aren't reachable.

**What does: the Baseline profile.** CAVLC instead of High's CABAC, `profile` 1 through the NDK.

| 1080p60, NDK | min | p50 | p90 | p99 | max | frame |
|---|---|---|---|---|---|---|
| High (default) | 19.1 | 21.1 | 23.4 | 45.3 | 45.9 | 36.7 KB |
| Baseline | 13.4 | 15.2 | 17.0 | 19.5 | 20.9 | 38.5 KB |
| Baseline, `priority` 0, `operating-rate` 240, QTI low latency | 13.2 | **14.5** | 15.3 | 17.2 | 19.0 | 38.5 KB |

- 6 ms faster per frame, and no long tail, for about 5 % more bits.
- Resolution, for reference (High profile, NDK): 1600×900 20.2 ms, 1280×720 15.7 ms, 960×540 16.3 ms at p50. Below 1080p the clock drops with the load, so smaller frames gain less than their size suggests.

**`stone-cast` now encodes through the NDK:**
- Baseline, realtime priority, operating rate 240, QTI low latency (`-H` for High, to compare).
- Each frame converted straight into the codec's input buffer, without libdroidmedia's copy.
- With native-buffer capture (`-n`): encoding 13.7–14.4 ms average (max mostly 15–17), conversion 2.6–3.7 ms, drawn → encoded about 32 ms (was 40).

**End to end** (`stone-view -m` and `stone-recv`; medians, ms):

| | libdroidmedia, High | NDK, Baseline |
|---|---|---|
| drawn → arrived on the PC | 42 | **38** |
| drawn → decoded on the PC | 43 | **39** |
| drawn → presented on the PC's screen | 52–56 | **51–54** (p99 about 60) |

The PC presents at its refresh (60 Hz here), which absorbs part of the gain.

**Where the time goes now** (medians, ms): drawn → captured 15; conversion 3; encoding 14; USB 1–2; decoding 1; presenting about 12. On the phone, capture and encoding are left, and capture is now mutter's own frame plus the blit.

## Route C: slices (2026-12-17)

**The maintainer asked to send each frame in slices as they're encoded.**

**The most it could gain:** a receiver shows a frame only once all its slices are decoded. Slices therefore only overlap the steps after encoding (here USB about 1 ms, decoding about 1 ms), unless the encoder delivers slices earlier than it delivers the whole frame today.

**The encoder's slice settings** (from `libqcodec2_v4l2codec.so`: `qti-ext-enc-slice` with fields `mode`/`spacing`; modes `SLICEMODE_MB_COUNT = 1`, `SLICEMODE_BYTE_COUNT = 2`). Tested with `ndkenc` (Baseline, realtime priority, operating rate 240, QTI low latency; 1080p60):

| Setting | Slices per frame | Output buffers per frame | Partial | First output, p50 | Complete, p50 |
|---|---|---|---|---|---|
| none | 1 | 1.00 | 0 | 14.5 ms | 14.5 ms |
| `vendor.qti-ext-enc-slice.mode` 1, `.spacing` 2040 | 4 | 1.00 | 0 | 14.4 ms | 14.4 ms |
| mode 1, spacing 1020 | 8 | 1.00 | 0 | 14.4 ms | 14.4 ms |
| mode 2, spacing 10000 | 1 (not taken) | 1.00 | 0 | 14.4 ms | 14.4 ms |

**The encoder slices the frame, but Codec2 hands the frame out in one buffer when all of it is done:**
- no `BUFFER_FLAG_PARTIAL_FRAME`;
- no second buffer;
- the library has no slice-delivery mode (no "delivery" or "partial" among its strings).

So on this phone slices give no earlier output, and `stone-cast` leaves them off.

**Not worth trying:** splitting the picture into strips with one encoder session each. The sessions share the one video core, so the last strip is still ready only after the whole frame's work.

## Route C: a 1366×768 desktop, scaled up on the PC (2026-12-17)

**The maintainer asked to try encoding at 1366×768 and scaling up on the PC.**

**How:**
- The nested desktop itself runs at 1366×768 (`MUTTER_WAYLAND_NESTED_DISPLAY_RESOLUTION=1366x768`; `nested-run.sh` takes it as `NESTED_RES`). So rendering, the blit, conversion and encoding all shrink.
- `stone-cast -n -w 1366 -h 768`.
- `stone-view` scales the picture to its window on the GPU (GTK's picture, contain).
- The alternative, a 1080p desktop scaled down on the phone before encoding, was not tried. It would add a CPU scaling step and soften text twice.

**Details:**
- gralloc lays the 1366-px buffers out at a 1408-px stride (`stride_pixels`); `stone-cast` reads that from the handle.
- The encoder takes a 1366 stride as it is.
- The measurement barcode now uses 40-px squares (1040 px wide) in all five tools, so it fits a 1366-px desktop.

**The encoder alone** (`ndkenc`, Baseline, realtime priority, operating rate 240, QTI low latency, 60 fps):

| | p50 | p99 | max | frame |
|---|---|---|---|---|
| 1920×1080, 20 Mbit/s | 14.4 ms | 22.1 ms | 23.9 ms | 38.5 KB |
| 1366×768, 10 Mbit/s | **10.1 ms** | 12.8 ms | 13.3 ms | 19.3 KB |
| 1366×768, 14 Mbit/s | 10.5 ms | 12.6 ms | 12.9 ms | 25.2 KB |

**End to end** (the same session, back to back; USB; `stone-cast` at 20 Mbit/s for both; medians, ms):

| | 1920×1080 | 1366×768 |
|---|---|---|
| conversion (avg) | 3.8–4.3 | 2.0–2.1 |
| encoding (avg) | 14.9–15.3 | 10.1–10.2 |
| drawn → captured (avg) | 14.6 | 14.1–15.4 |
| drawn → encoded (avg) | 32 | 24–25 |
| drawn → arrived on the PC | 38 | **31** |
| decoding on the PC (decode call) | 1.3 | 0.8 |
| drawn → decoded on the PC | 39 | **31** |
| drawn → presented on the PC's screen | 48–50 (p99 57–60) | **45** (p99 47–54) |

- **The phone's share falls by 8 ms.** Capture stays about one frame time, the nested desktop's own frame.
- **On the screen it's 3–5 ms,** because the PC presents at its 60 Hz refresh: a frame that is ready 8 ms earlier often still waits for the same refresh.
- **The cost:** the desktop really is 1366×768. Apps lay out for that size, and the PC's monitor shows it enlarged, so text is softer than at 1080p.

## Apps on the GPU on the nested desktop (2026-12-17)

**The question:** do apps on the external desktop lose GPU acceleration?

They draw on the phone. The PC (or a single-board computer later) only decodes a video, so its GPU doesn't matter here. What matters is whether the nested mutter takes the apps' GPU buffers.

**What mutter offers its clients** (`wayland-1`, listed with a small registry client):
- `android_wlegl` v2, `wl_shm`, presentation time, viewporter, fractional scale, FIFO and commit timing.
- No linux-dmabuf and no `wl_drm`.
- `android_wlegl` comes from libhybris' server side: mutter binds its EGL to the display (`eglBindWaylandDisplayWL`), and libhybris then registers the protocol, as it does for phoc.

**Measured** (the nested desktop at 1920×1080, 60 Hz; phoc's display for comparison):

| Client | On the nested desktop | On phoc |
|---|---|---|
| GTK 4, GL renderer (libhybris GLES) | GPU, 58–59 fps | 117 fps |
| GTK 4, Vulkan renderer (Turnip, drawing straight into the `android_wlegl` buffers) | GPU, 55.5 fps | 110 fps |
| Desktop OpenGL 4.6 through Zink (`zink-run`, without the session's `LD_PRELOAD`) | GPU, 60 fps | as before |
| `es2gears_wayland` (libhybris GLES) | **mutter refuses the buffer, and GNOME Shell crashes** | runs |
| X11 programs (GLX) on the shell's own Xwayland | **llvmpipe (CPU)** | Zink on Turnip |

So Wayland apps keep the GPU on the nested desktop, through the same `android_wlegl` path as on the phone. The 60 fps is the nested output's refresh. Two things were broken (fixed below):

**1. Mutter refuses buffers that libhybris reports as `EGL_TEXTURE_EXTERNAL_WL` (0x31DA, 12762).**
- Mutter 48 handles only the RGB, RGBA and YUV texture formats (`Unsupported buffer format 12762`), so it disconnects the client.
- libhybris reports external for the gralloc formats it doesn't map to RGB or RGBA. GTK's RGBA buffers are fine; `es2gears`' config isn't.
- Disconnecting the client then crashes GNOME Shell: `SIGSEGV` in `wl_list_remove` under `wl_client_destroy` (a destroy listener on freed memory). One such app takes the whole external desktop down.
- **What to fix, in mutter:** import these buffers, and find the listener behind the crash, so that a refused buffer only disconnects its own client. Done in 0013 and 0014, below.

**2. X11 programs fall back to the CPU because of Droidian's GTK workaround.**
- The session preloads `libgtk6216workaround.so` (libdroidian-workarounds, from `/etc/profile.d/zz-tls-padding.sh`). It replaces `epoxy_has_gl_extension` to hide `GL_EXT_texture_format_BGRA8888` from GTK.
- glamor needs that extension (`GL_EXT_texture_format_BGRA8888 required`, then `falling back to sw`), so Xwayland's hybris glamor never starts. Without DRI3, Mesa's GLX falls back to llvmpipe.
- phoc's Xwayland runs without the preload (phoc starts from systemd, not a login shell), so it isn't affected. Mutter starts its Xwayland with its own environment, which has the preload.
- Test Xwaylands on the nested desktop, one preload at a time:
  - `libgtk6216workaround.so` alone breaks glamor;
  - `libtls-padding.so` or `libglesshadercache.so` alone don't;
  - with no preload, GLX is "zink Vulkan 1.3 (Turnip Adreno 619)", accelerated, and `glxgears` runs at 650 fps.
- **What to fix, in mutter:** drop `libgtk6216workaround.so` from `LD_PRELOAD` in the environment mutter gives Xwayland. GTK apps that GNOME Shell launches keep it. Done in 0012, below.

**Fixed in mutter `48.4-2+stone4`** (patches 0012–0014, `rootfs/patches/mutter/`):
- **0012:** mutter leaves `libgtk6216workaround.so` out of the `LD_PRELOAD` it gives Xwayland. The rest of the preload stays, and programs started by the shell keep all of it.
- **0013, the crash:** an upstream mutter 48 bug.
  - A pending buffer is held without a reference, through a "resource-destroyed" handler.
  - Commit disconnects that handler, and takes a reference only once the attach succeeds.
  - When the attach failed, commit returned with the buffer still pending. Clearing the state later unreffed it anyway, freeing the `MetaWaylandBuffer` while its destroy listener was still linked into the `wl_buffer`. Destroying the client then crashed in `wl_list_remove`; at the fault, the listener's links were zero.
  - Now the failure path forgets the buffer, so a refused buffer only disconnects its own client. (Not reproduced after the fix: with 0014, the only client that triggered it no longer fails.)
- **0014, the format:** the "external" buffers are RGBX_8888 (gralloc format 2).
  - libhybris reports RGBA as `EGL_TEXTURE_RGBA` and RGBX as external. `es2gears` asks for an RGBX buffer as well as RGBA ones, as `WAYLAND_DEBUG` on phoc shows.
  - The Adreno driver binds an RGBX gralloc buffer as an ordinary 2D texture, so mutter now imports these as opaque 2D textures. If a driver refuses, the buffer is refused as before, with the reason.
  - **Tried first:** a `GL_TEXTURE_EXTERNAL_OES` texture through Cogl's external EGL image support and a texture-lookup snippet, as mutter's EGLStream path does. The window showed the 2D texture bound on unit 0 (the cursor) instead, even with the snippet set to plain red. Cogl's `sampler2D` and the snippet's `samplerExternalOES` share texture unit 0. That approach also needs the extension in every shader. Dropped.

**After the fix** (tested with the rebuilt `libmutter` through `LD_LIBRARY_PATH`: first from the build tree, then the library from the `+stone4` package. The package isn't installed yet; installing it needs `sudo` on the phone):

| Client | On the nested desktop |
|---|---|
| `es2gears_wayland` (libhybris GLES, RGBX buffers) | GPU, 60 fps, drawn correctly; the shell stays up |
| GTK 4, GL and Vulkan renderers | GPU, 59–60 fps |
| Desktop OpenGL 4.6 through Zink | GPU, 60 fps |
| X11 programs on the shell's Xwayland | "zink Vulkan 1.3 (Turnip Adreno 619)", accelerated; `glxgears` 780 fps |

The frame grabbed from the nested desktop with all three kinds of client open shows `glxgears` with its title bar, and both `es2gears` windows drawn correctly.

## Route C: keyboard and mouse from the PC (2026-12-17)

**The maintainer asked for input from the PC.** Until now the PC only showed the stream.

**How:**
- **The PC side, `stone-view`:** it takes keys, pointer motion, buttons and scroll from its window (one `GtkEventControllerLegacy`, in the capture phase) and sends each one at once as a 24-byte message over TCP 5602 (`TCP_NODELAY`; `tools/convergence/stone-input.h`).
  - The pointer goes as a position in the video frame (0–65535 on each axis), worked out from the letterboxed picture, so the window's size doesn't matter.
  - Keys go as evdev codes, and the nested desktop applies its own keyboard layout. GTK's key repeats are dropped, because the nested desktop repeats by itself.
  - When the window loses focus, everything held is released, so no key sticks.
  - The first click asks GNOME on the PC to pass its system shortcuts to the window (`gdk_toplevel_inhibit_system_shortcuts`), so Super and Alt+Tab reach the phone. Two combinations stay local: Ctrl+Alt+F toggles fullscreen and Ctrl+Alt+Q quits.
  - The PC's pointer is hidden over the picture, which shows the nested desktop's own pointer (`-c` keeps the local one; `-n` turns input off).
- **The phone side, `tools/convergence/stone-input.c`:** it injects each message into the nested desktop through FuriLabs' virtual keyboard (`zwp_virtual_keyboard_v1`) and virtual pointer (`zwlr_virtual_pointer_v1`, absolute motion), mutter patches 0006 and 0007.
  - It takes one client at a time, and releases every key and button still held when the client goes away.
  - Mutter ignores the virtual keyboard's keymap and uses GNOME's layout; the protocol still requires one, so `stone-input` sends the default.
  - The two protocol files are in `tools/convergence/protocols/` (MIT).

**What didn't work at first:** typing went into GNOME Shell's own search, but Wayland apps got nothing.
- `WAYLAND_DEBUG` on a GTK app showed `wl_keyboard.enter`, then no `key` events, and no `wl_pointer` event at all, not even for a click.
- Mutter 48 passes input to Wayland clients only when the event's source device is *physical*. FuriLabs' nested seat created its pointer and keyboard without a device mode, so they were *floating*, and every injected event came from them. Shell actors get their events through Clutter, so the overview's search still worked.
- **Fixed by mutter patch 0015 (`48.4-2+stone5`):** the nested seat now has a logical pointer and keyboard, plus a physical pair that the virtual devices send from, as on mutter's native backend. FuriLabs wrote the backend for mutter 51, whose input devices have no modes.
- After the fix: Text Editor takes typing (with Shift), and clicks and scrolling reach apps (`wl_pointer` enter, motion, button and frame).

**Measured** (USB, 1920×1080):
- **The input connection:** a ping's round trip from the PC to `stone-input` and back is 2.0–2.7 ms at the median.
- **GTK on the PC:** it hands over each input event 1.2–2.2 ms (median) after the compositor stamped it, up to about 12 ms. GTK delivers input once per frame.
- **Input to screen:** `latency-clock.py` now counts the key presses it gets in a third barcode row. `stone-view -m -K` sends a right Shift press twice a second and times each one, on the PC's clock alone, until the count shows:

  | | median | max |
  |---|---|---|
  | key sent → decoded on the PC | 46–60 ms | 75 ms |
  | key sent → shown on the PC's screen | 60–75 ms | 88 ms |
  | for comparison, the app's drawn → shown, same run | 53–57 ms | 73 ms |

  So a key press takes about 15 ms more than the video path alone. About 1 ms of that is the network; the rest is the nested shell, and the app waiting for its next 60 Hz frame. The monitor's own delay comes on top of all these figures.

## Route C: 120 frames a second (2026-12-17)

**The maintainer asked for a 120 fps stream,** as the PC's monitor runs at 160 Hz.

**The nested desktop:** its mode takes a refresh rate (`MUTTER_WAYLAND_NESTED_DISPLAY_RESOLUTION=1360x768@120`; `nested-run.sh` takes it as `NESTED_RES`), and its frame clock follows the mode. With the latency clock redrawing every frame, it rendered 111–114 frames a second.

**The encoder's limit:** at 120 fps the encoder took no frames at all at 1920×1080 or 1366×768 ("0 out, 599 not queued"), but every frame at 1360×768, 1344×756 and 1280×720.
- That fits a limit of 489,600 macroblocks a second, which is exactly 1080p60. 1360×768 at 120 is exactly at it (85 × 48 × 120), and 1366×768 is just over (86 × 48 × 120 = 495,360).
- So 120 fps means a desktop of at most 1360×768 (or another size within the limit), scaled up on the PC.

**The encoder alone** (`ndkenc`, Baseline, the same low-latency settings as `stone-cast`; medians):

| | 60 fps | 120 fps |
|---|---|---|
| 1920×1080 | 14.4 ms | refused |
| 1360×768 | 10.2 ms (1366×768) | 10.8 ms |
| 1280×720 | 9.3 ms | 9.8 ms |

At 120 fps a frame takes longer to encode than the 8.3 ms between frames, so the encoder works on two at once. That costs throughput nothing; each frame's own time stays about 10 ms. In the full chain, `stone-cast` measured 8.2–8.8 ms per frame at both rates.

**Run:** `NESTED_RES=1360x768@120` for the nested desktop, and `stone-cast -n -w 1360 -h 768 -r 120 -b 16000000`. `-r` paces the frame requests too.

**Measured** (USB, the same session, `stone-view -m -K` on a 160 Hz monitor; medians, with the 5-second windows' range):

| 1360×768 | 60 Hz | 120 Hz |
|---|---|---|
| drawn → captured (phone) | 14.4 ms | 7.1 ms |
| drawn → encoded (phone) | 24 ms | 18 ms |
| drawn → decoded (PC) | 31 ms | 22 ms |
| drawn → shown on the PC's screen | 40–44 ms (p99 49–53) | 33–35 ms (p99 37–41) |
| key sent → shown on the PC's screen | 53–54 ms | 40–46 ms |

- Capture waits for the nested desktop's next frame, so it halves with the frame time. The app also redraws sooner after a key press, at its next 120 Hz frame.
- For comparison, the earlier 1920×1080 at 60 Hz: 48–50 ms drawn → shown, and 60–75 ms key → shown.

**The cost on the phone** (the latency clock redrawing every frame; CPU in % of one core; GPU busy from KGSL's `gpubusy`, averaged over 1-s samples):

| | 60 Hz | 120 Hz |
|---|---|---|
| gnome-shell | 18 % | 37 % |
| stone-cast | 15 % | 41 % |
| the app (latency clock) | 6 % | 14 % |
| GPU busy (266 MHz) | 4 % | 7 % |

**Left:** on the PC, a picture is shown about 12 ms after it's decoded, two frames of the 160 Hz monitor. That's GTK painting at its next frame, then the PC's compositor; fullscreen with direct scanout may shorten it.

## The external desktop's scale, and Firefox (2026-12-17)

**Scale.** The maintainer saw the desktop's size change between runs.
- The nested backend reports one physical size for every mode: 344 × 194 mm, a 15.6-inch laptop screen (`meta-gpu-wayland-nested.c`).
- So mutter's automatic scale comes out at 1 at both 1920×1080 (about 142 dpi) and 1360×768 (about 100 dpi). The top bar is 32 px high in frames at both resolutions.
- What changed is the resolution: a 1360×768 desktop has fewer pixels, and the PC stretches it about 1.4 times wider, so everything looks bigger.
- **Where the settings are:**
  - The resolution and rate are `NESTED_RES` (`tools/convergence/nested-run.sh`).
  - The Settings app's Displays panel talks to `org.gnome.Mutter.DisplayConfig` on the session bus, which belongs to Phosh's compositor. The nested shell doesn't register its D-Bus names (`GNOME_SHELL_SKIP_DBUS`, FuriLabs' gnome-shell patch), so nothing in Settings reaches the external desktop. FuriLabs' External Displays app takes that role on the FLX1s.
  - Mutter would read a scale for the nested monitor from `~/.config/monitors.xml` (none exists; not tried). The connector's name follows the mode, `WLNEST-1360x768`, when `NESTED_RES` is set.
  - The scale can't go below 1, so 1360×768 can't show more than it does. Fonts alone follow `org.gnome.desktop.interface text-scaling-factor`, but that's in the same dconf database as the phone's Phosh.

**Firefox showed mobile pages.**
- Droidian's `firefox-mobile-config` (mobile-config-firefox 5.5, `/usr/lib/mobile-config-firefox/`) loads a module at every start that sets *default* preferences.
  - The user agent becomes Firefox's desktop one with `Mobile;` added (`UserAgentManager.sys.mjs`).
  - `dom.maxtouchpoints.testing.value` becomes 1 (pages see a touchscreen), and `browser.uidensity` becomes touch.
  - Its per-site rules still send desktop or Android user agents to some sites (Google, YouTube and others).
- **By hand:** in `about:config`, set `general.useragent.override` to `Mozilla/5.0 (X11; Linux x86_64; rv:158.0) Gecko/20100101 Firefox/158.0` (mobile-config-firefox's own desktop string) and `dom.maxtouchpoints.testing.value` to -1. An empty override doesn't work: Firefox then sends no user agent at all (checked with a page that echoes it).
- **Not enough: the per-site rules.** With the desktop user agent set by hand, `youtube.com` still went to `m.youtube.com`, as the maintainer found.
  - mobile-config-firefox rewrites the user agent of each request to some sites, whatever the profile says, and `youtube.com` (not `www.youtube.com`) gets Android's.
  - Shown with a logging proxy: `youtube.com`, then `m.youtube.com`.
  - Firefox's autoconfig loads mobile-config-firefox, and autoconfig is switched on by a file in `/usr/lib/firefox/defaults/pref`, read before any profile. So no profile setting turns it off.
- **Automated:** `tools/convergence/desktop/bin/stone-desktop-firefox` runs plain desktop Firefox for the external desktop. It needs no root.
  - It runs Firefox from a mirror of `/usr/lib/firefox` in `~/.cache/stone-desktop-firefox`, refreshed at each start, so it follows Firefox updates.
  - The mirror is symlinks to everything, except that its `defaults/pref` leaves out mobile-config-firefox's file and keeps Droidian's hybris GPU preferences. The small launcher binary is a copy, because Firefox finds its directory from its executable's real path.
  - So there's no autoconfig, no mobile user agent, no fake touch points and no mobile styles: plain desktop Firefox.
  - It runs on its own profile, `~/.mozilla/firefox/stone-desktop`. That is also what lets it run beside the phone's Firefox. A window on the default profile would open in the phone's instance, on the phone's screen.
  - An earlier version set the user agent and the rest through the profile's `user.js`. The wrapper removes those settings while that profile isn't running.
- **The launcher:** `desktop/share/applications/firefox.desktop` has the system launcher's id and runs the wrapper.
  - `nested-run.sh` puts `desktop/share` first in `XDG_DATA_DIRS` and `desktop/bin` first in `PATH`, for the nested shell and every app it starts. So Firefox from the external desktop's overview or dash, and links opened from its apps, get the desktop Firefox, while the phone's Phosh keeps the system launcher.
- **Checked:**
  - Firefox launched from the nested overview runs on that profile, and sends the desktop user agent with no touch points.
  - Through the logging proxy, the mirror's Firefox goes from `youtube.com` to `www.youtube.com` and gets YouTube's desktop layout; the system Firefox goes to `m.youtube.com`.
  - The mirror's profile never gets mobile-config-firefox's log, so it isn't loaded.
- **For the image later:** the same could be done system-wide, with a preference file that points autoconfig at a script that loads mobile-config-firefox only outside the external desktop (autoconfig can read the environment). That needs root.

## H.265, bitrate and sync frames (2026-12-17)

**The maintainer saw compression noise at times, and asked whether H.265 would help.**
- `ndkenc` takes another codec now (`NDKENC_MIME=video/hevc`).
- At 1360×768 and 120 fps, with noise and motion as content (a worst case), medians:

| | encode | frame |
|---|---|---|
| H.264, 16 Mbit/s | 10.8 ms | 16 KB |
| H.264, 32 Mbit/s | 10.9 ms | 29 KB |
| H.264, 48 Mbit/s | 10.9 ms | 40 KB |
| H.265, 16 Mbit/s | 16.5 ms (p90 28) | 16 KB |
| H.265, 32 Mbit/s | 32 ms, and falling behind | 28 KB |

- **H.265 is out.** It takes at least half as long again per frame on this encoder, and at 120 fps it can't keep up.
- **A higher H.264 bitrate costs no encoding time.** USB 2.0 carries about 280 Mbit/s; a 40 KB frame takes about 1 ms on the cable.

**Changed in `stone-cast`:**
- 40 Mbit/s by default (was 16–20).
- **Sync frames only when needed.** A sync frame came every 2 s, and at a fixed bitrate each one is squeezed hard, which shows as a burst of noise. The stream is TCP, so there's no loss for a sync frame to repair.
  - Now a sync frame comes when a client connects: `stone-cast` asks the encoder for one (`request-sync` through `AMediaCodec_setParameters`) and encodes the last captured frame again, so even a still screen shows at once.
  - Otherwise one comes every `-g` seconds (default 3600).
  - Checked: with a still screen, a new client got a 39 KB sync frame with its headers at once; while the screen changed, no sync frames followed.
- `-l ADDR` for both `stone-cast` and `stone-input`: the address to listen on. Anyone who reaches the ports can watch the desktop or type into it, so the package listens on the USB link's address only (10.15.19.82).

## Packaged: `stone-desktop` and its quick setting (2026-12-17)

**The maintainer asked to package it.** Until now the external desktop ran from scripts copied to `/tmp`, with mutter installed by hand.

**`stone-desktop` (`rootfs/packages/stone-desktop/`):**
- `stone-cast`, `stone-input`, `nested-run.sh` and `/usr/lib/stone-desktop/stone-desktop` (which reads the settings and runs each part), and the Firefox overrides in `/usr/share/stone-desktop`. The sources stay in `tools/convergence`, and `prepare.sh` assembles the package source.
- **systemd user units:**
  - `stone-desktop.service` runs the nested shell.
  - `stone-cast.service` and `stone-input.service` are bound to it (`BindsTo=`, `PartOf=`), so starting or stopping the desktop starts or stops them too.
  - `stone-cast` waits for the nested shell's screencast service (`gdbus wait`), and `stone-input` for its Wayland socket; both restart on failure.
  - The units inherit the user manager's environment: the hybris preload, and phoc's `WAYLAND_DISPLAY`.
- **Settings** in `~/.config/stone/desktop`:
  - `mode=smooth`: 1360×768 at 120 Hz, the default.
  - `mode=sharp`: 1920×1080 at 60 Hz.
  - `listen=`: default 10.15.19.82.
  - `bitrate=`: default 40 Mbit/s.
- It depends on mutter `48.4-2+stone5` and gnome-shell `48.4-1+stone1`, which are now in `rootfs/stone-debs.lock` with the two new packages.
- In the image, they add GNOME Shell and its small dependencies: introspection packages, `libeis1`, `libgnome-autoar` and the PipeWire GStreamer plugin. The image installs no Recommends, so `gdm3` and the rest stay out.

**`phosh-stone-desktop-quick-setting`:**
- A tile "Desktop": a tap starts or stops `stone-desktop.service` through systemd's user manager on D-Bus, and the tile follows the unit's `ActiveState`.
- Its page (phosh's status page, which phosh exports) picks smooth or sharp. A new mode restarts a running desktop.
- It's in the image's quick-settings list (`20_stone_phosh.gschema.override`).

**On the PC:** `stone-view`, built from `tools/convergence/stone-view.c`.

**Tested on the phone** (installed in place, not flashed, so the maintainer's own installs stayed):
- **Starting:** a tap on the tile brought up all three units within 2 s, with both ports listening on 10.15.19.82, and the tile turned active. The PC got a sync frame with its headers at once, and a key sent through `stone-input` opened the overview.
- **Modes:** choosing Sharp on the tile's page wrote `mode=sharp` and restarted the desktop. A new shell and `stone-cast -w 1920 -h 1080 -r 60` were up within 4 s, with `stone-input` back too (`PartOf=`). Smooth went back to 1360×768 at 120 Hz.
- **Stopping:** a second tap stopped all three units, and the nested Wayland display went away.
- **phosh reads its plugins only at its start,** so the tile appears after `systemctl restart phosh.service` (or a new session) on a phone that installs it. A new image has it from the first boot.
- **Two tile fixes (version 2):** the status page was created hidden (GTK 3) and opened empty, and "Desktop: smooth" didn't fit the tile. The label is now "Desktop" (active while running), or "Starting…"/"Stopping…".

**Found while testing: the nested shell took phosh's bus names.**
- With the desktop running, the phone's screenshots were refused ("Screenshot is not allowed").
- Comparing the session bus with the desktop stopped and running: GNOME Shell's JavaScript took `org.gnome.Shell.Screenshot` and `org.gtk.MountOperationHandler` from phosh (both owned with `REPLACE`), and took `org.gtk.Notifications`, which nobody had. Through that, the phone's GTK apps would have sent their notifications to the nested shell. FuriLabs' `GNOME_SHELL_SKIP_DBUS` skipped only the C side's `org.gnome.Shell`.
- **gnome-shell patch 0008 (`48.4-1+stone2`):** with `GNOME_SHELL_SKIP_DBUS=1`, the shell doesn't own those three.
  - Checked first through `G_RESOURCE_OVERLAYS` with the three changed files, then with the package. phosh keeps the names, and a screenshot by the well-known name works while the desktop runs.
  - Apps on the external desktop now notify through phosh, on the phone.
- New names that took nothing from phosh are left: mutter's `org.gnome.Mutter.ScreenCast` and the others, `org.freedesktop.a11y.Manager`, `org.gnome.Shell.Introspect`, `AudioDeviceSelection` and `Wacom.PadOsd`.

## Route C: the external desktop's sound (2026-12-17)

**The maintainer asked for the sound to go with the picture.** It played on the phone's speaker.

**How:**
- **Kept apart from the phone's sound:** while the external desktop runs, a PulseAudio null sink `stone-desktop` exists (`stone-desktop.service`'s `ExecStartPre`/`ExecStopPost`). The nested shell and every app it starts get `PULSE_SINK=stone-desktop`, so they play to it. Calls and apps on the phone keep the phone's sinks.
- **`stone-audio` on the phone** (`tools/convergence/stone-audio.c`, `stone-audio.service`) records the sink's monitor at 48 kHz, 16-bit stereo, in 5 ms chunks (PulseAudio's simple API).
  - It sends them over TCP 5604 on the USB address, uncompressed: 1.5 Mbit/s, small beside the video's 40, with no codec delay. Over Wi-Fi, Opus would make sense.
  - Each chunk carries its capture time (`stone-audio.h`).
- **`stone-view` on the PC** plays the chunks through PulseAudio (PipeWire's, on the PC) from its own thread, with about 30 ms in the output buffer (`-a MS`).
  - The phone's and the PC's sample clocks drift apart, by tens of ppm, which is about 0.2 s an hour. So whenever more than two chunks wait in the socket, or the output holds more than 45 ms, a 5 ms chunk is dropped.
  - `-A`: no sound.
- **`audio=phone`** in `~/.config/stone/desktop` keeps the external desktop's sound on the phone.

**Measured** (a quiet 440 Hz tone played into the sink, `stone-view -m`):
- Capture on the phone → leaving the PC's speakers (estimated as now plus PulseAudio's output latency, corrected for the clock offset between phone and PC): 20–25 ms at the median, up to 29 ms.
- 200 chunks a second; 4 dropped as the buffer settled, none after.
- **Sync:** the picture takes 33–35 ms from an app's frame to the PC's screen in the smooth mode. An app plays its sound and shows the matching frame at about the same time, so the sound arrives about 10 ms before the picture. Sound up to about 45 ms early is not noticed (ITU-R BT.1359), so no delay is added. Not measured with a video.

**The maintainer's test:** YouTube Music in Firefox on the external desktop plays on the PC.

**The volume slider** on the external desktop moved the phone's speaker volume: GNOME Shell's slider follows the server's default sink.
- The null sink's volume does scale its monitor (a test tone's peak: 27439 at 100 %, 412 at 25 %).
- **gnome-shell patch 0009 (`48.4-1+stone3`):** with `PULSE_SINK` set, the output slider controls that sink, and the output device list is left out, because choosing an output there would move the phone's default sink.
- Checked through `G_RESOURCE_OVERLAYS`: scrolling over the volume icon took `stone-desktop` from 100 % to 90 %, and the phone's speaker stayed at 52 %.
- Installed, the maintainer confirmed the slider works. Half way sounds like about a quarter as loud: PulseAudio maps the slider cubically, so 50 % is 12.5 % amplitude (−18 dB), as on the phone's own slider. The volume is applied once (`flat-volumes = no`, and 25 % gave 25 %³ of the level). Before this change, the slider the maintainer had tried was the microphone's.

**Apps outlived the external desktop.**
- After the desktop restarted, Firefox didn't open on it any more: each start timed out ("Startup of app 'Firefox' … timed out").
- A Firefox started under the previous desktop was still running. Apps the nested shell starts run in their own systemd scopes (`app-gnome-firefox-PID.scope`), outside `stone-desktop.service`, so stopping the service didn't end them.
- Left without its display, Firefox hung instead of exiting, and kept its profile. Each new Firefox handed its window to it.
- **`stone-desktop` 3:** after the desktop stops, or its shell exits, `stop-apps` (`ExecStopPost`) ends every process of the user's with `WAYLAND_DISPLAY=wayland-1`: the apps the nested shell started, X11 ones included. The nested shell itself is a client of phoc's `wayland-0`. Checked: Text Editor started from the external desktop's overview was ended, and nothing else.

## Polishing the external desktop: the list (2026-12-18)

The maintainer's list, with what was found for each and what's planned. They are worked through in this order; each gets its own section below as it's done.

1. **Video in Firefox decoded by the hardware.** Now it's in software. *Outcome (below): no hardware decoding in Firefox; Chromium on the GPU instead, and `chromium-stone`, Chromium with a hardware decoder, built; on the phone the hardware decoder refuses to start through droidmedia, so it decodes in software for now.*
   - The phone's video decoder appears as `/dev/video32` (with the encoder probably `/dev/video33`), Qualcomm's downstream `msm_vidc` V4L2 memory-to-memory driver. Only the `android_camera` group can open them, and `droidian` isn't in it.
   - Debian's libavcodec 61, which Firefox loads, has `h264_v4l2m2m`, `hevc_v4l2m2m`, `vp9_v4l2m2m` and `vp8_v4l2m2m`.
   - Firefox 158 has a V4L2 path ("V4L2-DRM", probed by a `v4l2test` helper, behind `media.hardware-video-decoding.*`). Its frames are dma-bufs for the GPU to import, and the Android EGL through libhybris imports no dma-bufs. So the V4L2 path may need a copy through the CPU, which Firefox may not offer.
   - Also: Droidian's `hybris-gpu.js` sets `layers.acceleration.disabled`, so Firefox draws pages on the CPU too.
   - **Fallback:** if hardware decoding can't work, make software decoding cheaper by steering sites away from AV1 (the heaviest codec) toward VP9 or H.264, and measure the CPU while a video plays.
2. **GNOME extensions show as "unsupported".** *Done (below): gnome-shell 0010, tray and dock bundled.*
   - Extension Manager and GNOME's Extensions app talk to `org.gnome.Shell.Extensions`, a D-Bus service that asks `org.gnome.Shell` for the shell's version and its extensions. `org.gnome.Shell` is phosh's, so they get phosh's answers, not the nested shell's.
   - The AppIndicator extension (the system tray, `ubuntu-appindicators@ubuntu.com`) is installed, but `org.gnome.shell enabled-extensions` is empty.
   - **Plan:** have the extension service reach the nested shell, then bundle and enable the essentials: the tray (AppIndicator), and a dock or taskbar.
3. **Desktop settings with a GUI:** resolution, refresh rate, scale (DPI), text size. *Outcome (below): the External Desktop settings window, `stone-desktop` 6 and 7, and mutter +stone6; tested on the phone.*
   - Today only the phone's tile picks between two modes. The Settings app's Displays panel reaches phosh's display configuration, not the nested shell's.
   - **Where they belong:**
     - Settings of the desktop itself (scale, text size, wallpaper, theme) live on the phone, set from a settings window on the external desktop.
     - The resolution belongs to the screen at the far end. A receiver (the PC now, a single-board computer later) should tell the phone its monitor's size, and the phone should pick the nearest mode the encoder takes, with the settings window as an override.
     - The phone's tile keeps on/off and the mode.
   - The external desktop shares the phone's settings database (dconf), so a text size or theme set for it changes the phone too. A database of its own (`DCONF_PROFILE` for the nested shell and its apps) would separate them.
4. **Desktop apps.** *Outcome (below): `stone-desktop-apps` 1; with it, window buttons and title bars, and fcitx5 (`stone-desktop` 10).*
   - Droidian's phone apps are there (Portfolio as the file manager, Console, Text Editor, Loupe, Papers, Archive Manager), but no desktop file manager.
   - Available from the archive: Nautilus (Files), System Monitor, Disk Usage Analyzer, Disks.
   - **Plan:** a `stone-desktop-apps` metapackage that recommends them, checked with `apt-get -s` first so nothing of Droidian's is removed.
5. **More, found along the way:**
   1. The PC keyboard's volume and media keys on the external desktop. *`stone-desktop` 14 (below).*
   2. Copy and paste between the PC and the external desktop. *`stone-desktop` 14 (below).*
   3. Notifications from the external desktop's apps show on the phone (since gnome-shell 0008); while the desktop runs, they may belong on it.
   4. With the phone's screen off: check that the external desktop keeps full speed (mobile-power-saver's power profile, CPU limits), and turn the phone's screen off by itself while the desktop runs. *Partly done (Polishing 3, "Found while testing"): it froze the whole desktop; `stone-desktop` 7 turns screen-off power saving off while it runs. Done in `stone-desktop` 13 (below): the screen goes off when a receiver connects.*
   5. Start on connect: start the external desktop when a receiver connects (socket activation), and stop it some time after the receiver goes away. *Done: `stone-desktop` 13 (below).*
   6. The PC's microphone, for calls and meetings on the external desktop. *`stone-desktop` 14 (below).*
   7. The receiver as a package: `stone-view` for PCs (a .deb or Flatpak), and later a single-board computer's image. *In progress: "The receivers" (below).* *The maintainer (2026-12-18): the board has to be very cheap next to a $75–100 phone, an RK3566 or even an RK3528: little CPU, but hardware decoders. So that receiver decodes in hardware (V4L2 or Rockchip's MPP), shows the decoded NV12 buffers on a KMS plane with no copy and no desktop, and reads its keyboard and mouse with evdev; it shares only the protocol and the connection logic with the GTK one.*
   8. The remaining delay on the PC: about 12 ms from a decoded picture to the screen.
   9. Wi-Fi as the transport (route D), with Opus for the sound.

## Polishing 1: video in Firefox (2026-12-18)

**Hardware decoding: not possible for now, for three independent reasons.**
1. **The driver.** `/dev/video32` is Qualcomm's downstream `msm_vidc_vdec`: H.264, HEVC, VP9 and MPEG-2 in, NV12 out (`VIDIOC_QUERYCAP`/`ENUM_FMT`, with read/write on the node granted for the test). Through libavcodec's `h264_v4l2m2m` (`tools/convergence`'s test, not kept; `v4l2dec.c` in the session):
   - it has no `VIDIOC_TRY_FMT` (ENOTTY), which libavcodec's probe needs. A test shim answering it got further;
   - it refuses a 0×0 starting size ("min supported is (96)x(96)"), which a player that knows the size gets past;
   - it refuses `MMAP` buffers (`VIDIOC_REQBUFS` EINVAL): Android's codec layer gives it dma-bufs;
   - its NV12 output has a second, vendor plane (16 KB).

   Using it would mean patching FFmpeg: dma-buf allocation and the vendor layout.
2. **Capacity.** The encoder and decoder share one video core, with a budget of 489,600 macroblocks a second. `stone-cast` uses all of it in both modes (1360×768@120 and 1920×1080@60). Even a 320×240 decoder session was refused ("H/W is overloaded. needed: 498600 max: 489600", ENOMEM). A decode would fit only beside a 60 fps stream (1360×768@60 leaves room for 1080p30).
3. **Firefox's V4L2 path** ("V4L2-DRM") hands its frames over as dma-bufs to import on the GPU, and the Android EGL here imports none.

**Software decoding, measured** (Blender's "Big Buck Bunny 60fps 4K" on YouTube, 720p60 at the external desktop's window size; Firefox from the desktop mirror, muted, through Marionette: `getVideoPlaybackQuality()` and YouTube's stats for nerds; 20 s each):

| codec (how) | shown | dropped | Firefox CPU |
|---|---|---|---|
| AV1 (default) | 29 fps | 51 % | 1.4 cores |
| VP9 (`media.av1.enabled=false`) | 23 fps | 61 % | 1.5 cores |
| H.264 (also `media.webm.enabled=false`) | 25.5 fps | 55 % | 1.7 cores |
| H.264, repaints capped at 60 (`layout.frame_rate=60`) | 28 fps | 53 % | 1.7 cores |
| AV1, 24 fps video (Blender's original upload) | 15 fps | 35 % | 1.5 cores |
| H.264 / AV1, performance power profile | 26 / 33 fps | 56 / 42 % | 1.6–1.7 cores |

- **The codec doesn't decide it.** All of them land at 23–33 fps, and even a 24 fps video drops a third of its frames.
- **No thread is saturated.** In Firefox's main process, software WebRender's `Renderer` thread used 76 % of a core, the main thread 55 %, `SwComposite` 25 %. So the limit is Firefox drawing in software and handing frames over, not decoding.
- `media.mediasource.webm.enabled` and `media.mediasource.vp9.enabled` don't steer YouTube away from VP9 in Firefox 158. `media.webm.enabled=false` does (MP4: H.264 and AAC).
- **CPU clocks:** with the "balanced" power profile (mobile-power-saver's), every core is capped at 1516.8 MHz. The fast A78 cores can do 2016 MHz. "performance" raises the cap to 1651.2 MHz only. It helped a little (above).

**GPU compositing** (Droidian's `hybris-gpu.js` turns it off with `layers.acceleration.disabled`):
- With the session's environment, a Firefox with WebRender on the GPU starts on the external desktop.
- Its shaders fail on the Adreno driver ("extension 'GL_EXT_shader_texture_lod' is not supported").
- Without the session's `LD_PRELOAD` (the TLS padding libhybris needs), it aborted in libhybris' linker instead ("unregister_tls_module CHECK … failed").

**Chromium instead** (the maintainer's question).
- A local test page (`tools/convergence` session tools: `vidserve.py` serves a page that plays a 30 s 1280×720 H.264 test pattern muted in a loop, and reports `getVideoPlaybackQuality()` every 5 s), so both browsers face the same work.
- Debian's Chromium 156 was run from an extracted copy, with nothing installed.

| browser, how | shown (of 60) | dropped | CPU |
|---|---|---|---|
| Firefox (desktop mirror, software) | 38–50 fps | ~20 % | 3.1 cores |
| Chromium, Wayland, defaults | 34–35 fps | ~42 % | 1.6 cores |
| Chromium, Wayland, ANGLE on GLES (libhybris) | 31–32 fps | ~47 % | 1.6 cores |
| Chromium, Wayland, `--disable-gpu` | 28–30 fps | ~50 % | 1.7 cores |
| **Chromium, X11 (the nested Xwayland), ANGLE on Vulkan (Turnip)** | **60 fps** | **0** | **1.1 cores** |

- On Wayland, Chromium's GPU process fails through libhybris ("Failed to send GpuControl.CreateCommandBuffer"), and its Vulkan output refuses the Wayland backend ("'--ozone-platform=wayland' is not compatible with Vulkan").
- On X11 it presents through Turnip's X11 swapchain into the nested Xwayland: DRI3 and glamor, since mutter patch 0012. It works with or without the session's `LD_PRELOAD`.
- **YouTube** (the same AV1 720p60 video, through the DevTools protocol): Chromium, X11 and Vulkan: **58 fps, 3.7 % dropped**, 2.8 cores with the page. Firefox: 29 fps, 51 % dropped.
- **Firefox on X11 with Zink** (WebRender on OpenGL 4.6 over Turnip) was tried once: the phone's load average went to 145, and no result came back. Not pursued.

**Done: `stone-desktop` 4.** `/usr/share/stone-desktop/bin/stone-desktop-chromium` runs Chromium with `--ozone-platform=x11 --use-angle=vulkan --enable-features=Vulkan,DefaultANGLEVulkan,VulkanFromANGLE` and its own profile (`~/.config/chromium-stone-desktop`). A `chromium.desktop` in `/usr/share/stone-desktop` shadows the package's on the external desktop only. The package suggests `chromium`. Firefox stays, in software.

**Left:** no hardware decoding (above); Firefox in software; the CPU caps (item 5.4).

**Hardware decoding in Chromium: `chromium-stone` (2026-12-18, built, not tested yet).**
- RooTitanium, a Chromium browser for Sailfish OS, has a `media::VideoDecoder` that sends video to Android's decoder through droidmedia: `DroidVideoDecoder` (GPL-3.0-or-later, `rootfs/packages/chromium-stone/droidmedia/ORIGIN`). It runs in the renderer, ahead of Chromium's software decoders, and falls back to them when it refuses a stream. Each decoded frame is copied through the CPU (libyuv) into a Chromium frame. Their own measurement, on a MediaTek phone: VP9 1080p30 with no frames dropped, but only about 14 points less CPU than software decoding.
- `rootfs/packages/chromium-stone/`: Chromium 156.0.8078.47 (what Droidian ships) cross-built for arm64 on the build computer with depot_tools, with the decoder put in by `apply-droidmedia.sh`. Two fixes for 156: `DecoderBuffer::data()` is gone (`first(size()).data()`), and Chromium's clang plugin wants `raw_ptr<>` for two pointer members (marked `RAW_PTR_EXCLUSION`). The whole build took about 75 minutes on 28 cores.
- `package.sh` makes `chromium-stone_156.0.8078.47+stone1_arm64.deb` (126 MB, 458 MB installed) in `/usr/lib/chromium-stone`, beside Debian's `chromium`. `/usr/bin/chromium-stone` uses `stone-desktop-chromium`'s flags, its own profile and window class, and `--no-sandbox`. The renderer has to load libhybris and reach Android's media service over binder, which the sandbox forbids. `STONE_CHROMIUM_SANDBOX=1` keeps the sandbox, and video is then decoded in software.
- Not in `rootfs/stone-debs.lock` until it has been tested on the phone.
- **Tested (`apt-get -s` clean, installed):** it runs on the external desktop with the launcher's flags. The decoder sees the H.264 720p60 test video ("Initialize h264 1280x720"), but droidmedia's start fails, and Chromium falls back to its software decoder: 60 fps, nothing dropped, about 1.07 cores, the same as Debian's Chromium.
  - `dmdec` (a small test program on the phone) gets the same answer outside Chromium. Only Google's software decoder starts (`DROID_MEDIA_CODEC_SW_ONLY`). With the hardware-only flag, with no flags, and with or without ByteBuffer output, Qualcomm's decoder is created but doesn't start, for H.264 and VP9 alike, and `droid_media_init()` (the binder thread pool) makes no difference.
  - ~~So the cause is in Android's decoder setup~~ **Cause found after a reboot: the encoder and the decoder share the video hardware's capacity.** With the external desktop stopped, `dmdec` starts the hardware decoder. With it running at Smooth (1360×768 at 120 fps), start fails, and Sharp (1920×1080 at 60) fills the same budget: 489,600 macroblocks a second, the limit measured for the encoder. At 1360×768 and 60 Hz (half of it), the decoder starts for H.264 720p and 1080p and VP9 1080p. 4K isn't offered.
  - **Chromium at 1360×768 and 60 Hz**: `DroidVideoDecoder` takes the stream and delivers every frame. Compared with the same test with the decoder switched off (`RT_DROIDMEDIA=0`), Chromium's CPU in cores:

    | test video | shown | hardware | software |
    |---|---|---|---|
    | H.264 720p60 | 60 fps, <1 % dropped | 0.91 | 0.81 |
    | H.264 1080p30 | 30 fps, <1 % dropped | 0.62 | 0.64 |
    | VP9 720p60 | 59 fps, ~1.7 % dropped | 0.93 | 1.30 |

  - So for H.264 it saves nothing: the software decoder is cheap on these cores, and the hardware path's copies (droidmedia's output buffer, then libyuv into Chromium's frame) cost as much. For VP9 it saves about 0.37 cores. The test pattern is easier to decode than real video, so real savings may be larger.
  - **AV1**, which YouTube serves to Chromium for most videos, has no hardware decoder on this chip, and dav1d in software took 2.8 cores with the page (above). Chromium 156 has no switch to hide it; it's a build option (`enable_dav1d_decoder`) or a patch to `media/base/supported_types.cc`. Without it, YouTube would pick VP9, which is cheaper even in software.
- **The GPU copy (2026-12-18, `chromium-stone` +stone3).** The decoder writes into Android graphic buffers instead of byte buffers. Each buffer goes to the GPU as a dma-buf, and is copied and converted there into an RGBA image for the media pipeline. No copy through the CPU.
  - **The buffers:** droidmedia's decoder without `NO_MEDIA_BUFFER` renders into its buffer queue. On this chip each buffer is a linear NV12 dma-buf from ION, Qualcomm's `YCbCr_420_SP_VENUS`: stride 1536 and 1024 rows for 720p, CbCr at stride × rows, flags without UBWC. The layout comes from Qualcomm's gralloc handle and is checked once against a CPU lock.
  - **The import, checked outside Chromium first:** `vkimport` imported one into Turnip as a linear two-plane NV12 image (`VK_EXT_external_memory_dma_buf`, `VK_EXT_image_drm_format_modifier`). Copied back out on the GPU, it matched the CPU's view byte for byte.
  - **In Chromium:**
    - Each gralloc buffer, recognised by its allocation id, is imported once as an externally sampled NV12 shared image (`ExternalVkImageBacking`; per-plane NV12 hit a CHECK there). The decoder cycles through about 27 to 46 buffers.
    - Each frame, `CopySharedImage` copies it into an RGBA image from a pool; Skia's YUV sampling does the conversion in the same pass.
    - The decoder's buffer goes back once the GPU process has run the copy (`SignalSyncToken`, 2–4 ms).
    - The X11 platform needed three small patches to accept dma-bufs without a GBM device (`STONE_DMABUF_IMPORT`, set by the launcher); this phone has no DRM render node.
  - **Found on the way:**
    - droidmedia's buffer queue skips every callback while its data pointer is null.
    - `droid_media_codec_queue()` blocks while droidmedia's input list holds 5 buffers. On the media thread that deadlocked: the decoded frames need that thread to move on. Input now goes in from a sequence of its own, and each `Decode()`'s callback runs once its buffer is queued. Reset and teardown drain the codec to wake it (`flush()` doesn't), then recreate the codec.
    - Zero copy isn't possible: handing the decoder's buffers straight to the compositor stopped the decoder after three frames, below the four or so frames the video renderer buffers before it starts.
  - **Measured** at 1360×768 and 60 Hz, cores for Chromium (GPU copy / the CPU path / software):
    - H.264 1080p30: **0.23** / 0.62 / 0.64, at 30 fps steady.
    - VP9 720p60: **0.53** / 0.93 / 1.30, at 59.5 fps.
    - H.264 720p60: 0.56–0.71 with the phone's screen on (the CPU path 0.96 then) / 0.91 / 0.81, at 59 fps. Before the fix below, some runs slowed after the first seconds to 25–42 fps, more often with the screen on.
    - The decoder alone (`dmgpu`) ran at 215 fps. The declared frame rate matters: 30 declared gave ~32 fps, so the GPU path declares 60, and 30 if the hardware refuses that (1080p60 doesn't fit beside the stream's encoder). 120 is refused.
    - The nested desktop presents about 50 frames a second to Chromium with either path (`requestVideoFrameCallback`).
  - **The slowdowns, found in Android's log:** "BufferQueueConsumer: [DroidMediaCodecBufferQueue] acquireBuffer: max acquired buffer count reached: 3 (max 2)". droidmedia's queue lets the consumer hold at most 3 buffers. A frame that comes while 3 are held isn't acquired and stays queued, and only the next frame's callback takes one, so each overrun left one more frame stuck for good. Qualcomm's decoder then ran short of buffers ("Pending(7) i/p-done(3)" in its stats, against "Pending(3)") and slowed to its free-buffer rate.
    - Holding each buffer until the GPU had run the copy (2–4 ms, longer with the screen on and the GPU process busier) overran now and then.
    - **+stone3** gives the buffer back as soon as the copy is issued. The decoder writes a returned buffer again only after the others (27, oldest first), long after the copy.
    - Three runs with the screen on held 59 fps, and frames from the stream showed no torn or mixed pictures. `STONE_DROIDMEDIA_HOLD=1` brings the old behaviour back for comparison.
- **Copies, and what fewer would take:** today a frame may be copied inside Android (ByteBuffer output), then through the CPU into Chromium's frame, then uploaded to the GPU. Copying on the GPU, or no copy at all, would mean:
  - moving the decoder into Chromium's GPU process (the renderer could then keep its sandbox);
  - taking frames from droidmedia's buffer queue as gralloc buffers (dma-bufs), with their layout read from the gralloc handle;
  - importing them through Turnip, whose `strings` list `VK_EXT_external_memory_dma_buf`, `VK_EXT_image_drm_format_modifier` and `VK_KHR_sampler_ycbcr_conversion`;
  - for no copy at all, also fences, buffer lifetimes and more output buffers.
  This is days of work, not started.

## Polishing 2: GNOME extensions (2026-12-18)

**Why they showed as "unsupported".**
- Extension Manager and GNOME's Extensions app call the extensions service, `org.gnome.Shell.Extensions`. That's a small gjs program started by D-Bus, which relays every call to `org.gnome.Shell` at `/org/gnome/Shell`.
- Beside phosh, `org.gnome.Shell` is phosh's, and it has no extensions interface. Asked through the service, the shell version came back as an error ("Property retrieval failed"), so every extension looked incompatible.
- Asked directly on its own connection, the nested shell answered: `ShellVersion` 48.4, and the installed AppIndicator extension listed.
- A second problem waited behind it: D-Bus starts the service with the phone session's environment, so preference windows would have opened on the phone's screen.

**gnome-shell patch 0010 (`48.4-1+stone4`):**
- With `GNOME_SHELL_SKIP_DBUS=1`, the nested shell also owns `org.gnome.Shell.Nested` for its extensions object.
- The service relays to that name while it has an owner, and then opens preference windows on the nested shell's display (`GNOME_SHELL_NESTED_WAYLAND_DISPLAY`, default `wayland-1`).
- Without a nested shell, nothing changes.
- Checked through `G_RESOURCE_OVERLAYS` (the shell's `shellDBus.js`, and the service's `main.js` and `extensionsService.js`, with the service started by hand): `ShellVersion` 48.4 and the extension list came through the service, and AppIndicator's preferences opened on the external desktop.

**Bundled (`stone-desktop` 5):**
- It recommends `gnome-shell-extension-appindicator` (the system tray, 59) and `gnome-shell-extension-dashtodock` (100). Both declare GNOME 48, as does Dash to Panel 68 for a taskbar instead.
- `30_stone-desktop.gschema.override` enables the two by default (`org.gnome.shell enabled-extensions`). Phosh doesn't read that key. A list the user sets takes precedence.

## Polishing 3: the external desktop's settings (2026-12-18)

**The settings window, External Desktop** (`stone-desktop-settings`, `stone-desktop` 6). It's Python with GTK 4 and libadwaita, which Droidian already has, and it opens on the phone or on the external desktop itself.
- **Screen:**
  - Resolution and rate: Smooth and Sharp; sizes that fit the PC's screen at 60 and 120 Hz; or any size.
  - The rate is capped at what the encoder takes at that size: 489,600 macroblocks a second, so 2560×1440 gets at most 34 Hz.
  - "Fits the PC" keeps the receiver's shape within the budget, in multiples of 8. A 2560×1600 screen gets 1824×1136 at 60 Hz, and a 3440×1440 one 2232×928.
  - Scale: only the values mutter takes at that size (below).
  - Changing either restarts the external desktop, after asking, because both apply when the nested shell starts.
- **Text and style:** text size and the colour scheme, written at once to the external desktop's own settings database (below). "More Settings" opens GNOME Settings on the external desktop for the wallpaper, fonts, mouse and keyboard.
- **Sound** on the PC or on the phone (restarts the desktop), and the stream's **bitrate** (restarts only `stone-cast`).
- **The PC's screen**, as `stone-view` reports it.
- The window is a non-unique application, so one opened on the external desktop doesn't hand itself to one open on the phone.
- `stonedesktop.py` holds the settings file, the mode budget and the scales, for the window and for the helper (`shell-vars`, `monitors-xml`).

**The receiver's screen.**
- `stone-view` sends the size and rate of the monitor its window is on: a new `stone-input` message, `SI_SCREEN`, sent on connecting and when the window moves to another monitor.
- `stone-input` keeps it in `~/.cache/stone/receiver`.
- **`stone-view` now reconnects:** when the stream closes, the last picture stays and it connects again every second; input and sound come back by themselves. So a restart from the settings window needs nothing on the PC.

**Scale.**
- **Where the scale comes from:** the nested backend's monitor manager offers fractional scales in its logical layout, and mutter reads a stored configuration for the nested monitor, `WLNEST-WxH`. `monitors.xml` is also read from the XDG config dirs. So the helper writes one to `$XDG_RUNTIME_DIR/stone-desktop/xdg` and puts that first in `XDG_CONFIG_DIRS` for the nested shell, leaving the user's own `~/.config/monitors.xml` alone.
- **The values:** mutter takes only scales whose logical size is whole, found with its own 32-bit float arithmetic. `stonedesktop.py` ports `meta_monitor_calculate_supported_scales()` with float32 rounding, and gets mutter's known values: 1.25, 1.5, 1.7391304 and 2 at 1920×1080; 1.4953271 and 1.7582418 at 2560×1440. A scale asked for is snapped to the nearest one at the mode's size, so switching between Smooth and Sharp can't leave an invalid one.
- **Found: only the top-left part of the stream updated.** At 1.25 on 1920×1080, the first frame was right (a 40 px top bar instead of 32). After that, only the top-left 1536×864 pixels changed, and the rest kept the first frame.
  - FuriLabs' native-buffer screencast copies each frame's damage into its slots, and takes the damage from the stage's redraw clip. That clip is in stage (logical) coordinates; the slots are copies of the view's framebuffer, in pixels. At scale 1 the two are the same.
  - **mutter patch 0016 (`48.4-2+stone6`)** scales and offsets the damage by the view's scale and layout, rounding outwards, before accumulating it.

**The external desktop's own settings database.**
- The nested shell and its apps get `DCONF_PROFILE=/usr/share/stone-desktop/dconf-profile` (`user-db:stone_desktop`). Droidian has no `/etc/dconf/profile`, so the phone uses the default, `user`.
- The first time, the helper copies `~/.config/dconf/user` to `stone_desktop`, so the external desktop starts with the phone's settings (keyboard layout, theme, extensions), and from then on they're separate.
- The database's name can't have a dash: dconf makes it part of a D-Bus object path, and `stone-desktop` made every write fail.
- **Checked:** text size 150 % set for the external desktop made its clock larger, while the phone's `text-scaling-factor` stayed at 1.0.
- Apps that D-Bus starts (Console, Loupe, Clapper and others are `DBusActivatable`) still open on the external desktop when launched from it: GIO runs their `Exec` line with the shell's environment when they aren't running yet (checked with Console). An app already running on the phone opens its new window there.
- GNOME Settings' Displays panel on the external desktop still shows the phone's screen (`org.gnome.Mutter.DisplayConfig` is phosh's). The settings window takes its place.

**Tested on the phone** (mutter +stone6, `stone-desktop` 6, the PC's `stone-view` with three 4K monitors at scale 2, one in landscape at 120 Hz and two in portrait at 60 Hz):
- Sharp at 1.25 with patch 0016: the whole 1920×1080 picture updates, the bottom and right edges included.
- The settings window on the external desktop: the receiver's screen shows; "Fits the PC" offers 1080×1920 at 60 Hz for a portrait 4K screen; switching Sharp to Smooth snaps 125 % to 123 % (mutter's values at 1360×768 are 100, 123 and 145 %); Apply asks, writes `mode=smooth` and `scale=1`, removes the runtime `monitors.xml` and restarts the desktop, which was back in about 5 s.
- `stone-view` across a restart: the stream, input and sound came back within about 3 s, and the receiver's screen was sent again.

**Found while testing:**
- **GTK 4.22 gets a rotated monitor's scale wrong.** It divides the mode's width by the logical width without the rotation, so a 4K monitor in portrait at scale 2 came out at 3.56, and `stone-view` reported 3840×6827. `stone-view` now uses the scale the compositor gives its window (`gdk_surface_get_scale`): 2160×3840.
- After reconnecting, `stone-view` reported the monitor GTK guessed for the window (on Wayland there are no window positions), which was the landscape one. It now reports the monitor the window last entered.
- **With the phone's screen off, the external desktop froze.** 30 s after the screen went off, mobile-power-saver froze every user service that isn't on its list: the nested shell, `stone-cast`, `stone-input` and `stone-audio`, and the external desktop's apps. The PC's connections then waited unanswered. A restart with the screen off took about 65 s instead of 5 s.
  - Its `screen-off-power-saving` switch turns all of it off: the root side then puts the CPU and GPU governors back at once and ignores the screen, and the user side starts no doze.
  - **`stone-desktop` 7** turns it off before the shell starts and back on after the shell stops. A marker in `~/.local/state/stone/` records that it was on before, and `stone-desktop-power-restore.service` (enabled at login) puts it back if the phone went down meanwhile.
  - Changing the switch didn't end a doze that had already begun: it went on freezing the desktop every few minutes (seen again the same day, after a reboot with the screen going off before the desktop started), and with the switch off the power saver's root side no longer passes "screen on" along, so it never ended. **mobile-power-saver patch 0003 (+stone3)** stops dozing when the switch goes off. Checked: with the switch on and the screen off, the desktop's services froze 30 s later; switching it off thawed them within a second, and nothing froze again in the next minute with the screen still off.
- The resolution list cut its labels ("Smooth: 1360 × 768, 120 …"): libadwaita's own list ellipsizes at 20 characters. Version 7 uses a list that shows whole labels and the chosen one as the row's subtitle.

**Not done yet:**
- The quick setting still picks only Smooth or Sharp, and shows any other size as Smooth.
- The phone doesn't switch modes by itself when a different receiver connects. That belongs with starting on connect (5.5).

## Polishing 4: desktop apps, window buttons, input method (2026-12-18)

**Apps: `stone-desktop-apps` 1**, a metapackage: Files (Nautilus), System Monitor, Disk Usage Analyzer, Disks, Tweaks, Fonts, Characters. Its dependencies are Depends, because Droidian's apt installs no recommended packages (`APT::Install-Recommends "0"`). Simulated: 31 new packages, nothing removed. Files brings GNOME's file indexer.

**Window buttons and title bars.** Many windows had no title bar, or no close, minimize or maximize: Firefox, Phosh's libadwaita apps, and Qt apps such as SpeedyNote. Chromium (on X11) and LibreOffice had theirs, since the compositor draws title bars for X11 windows. Three causes, all phone settings that reach the external desktop:
- **`button-layout` is `'appmenu:'`** (Phosh: no window buttons), copied into the desktop's own database. GTK 3 apps (Firefox) read it from there: with `'appmenu:minimize,maximize,close'` written to that database, Firefox shows all three.
- **The settings portal.** GTK 4 and Qt read the setting through `org.freedesktop.portal.Settings`, and there is one portal for the D-Bus session the phone shares, reading the phone's database. With `GDK_DEBUG=no-portals` GTK 4 reads the desktop's own database: Text Editor showed its buttons, and libadwaita apps follow the desktop's own style too. GTK then uses its own file dialog; Flatpak apps don't get the variable.
- **`QT_WAYLAND_DISABLE_WINDOWDECORATION=1`** (Droidian, for the phone). GNOME's compositor draws no title bars for Wayland apps, so Qt apps had none. Unset, qtwayland's Adwaita decoration drew a title bar, but takes its buttons from the portal only, so it had none. The bradient decoration always draws them (checked with SpeedyNote). Qt's X11 plugin isn't installed.
- `stone-desktop` 10 does all three for the external desktop only; the phone keeps `'appmenu:'` and its environment.

**fcitx5.** It ran on the external desktop, with the Input Method Panel extension (kimpanel), but typed nothing:
- GNOME passes Wayland input-method traffic (text-input-v3) to IBus only, and Droidian runs no IBus. Droidian's environment also sets `QT_IM_MODULE=textinputv3`.
- So the desktop's apps need fcitx5's own toolkit modules: `GTK_IM_MODULE=fcitx`, `QT_IM_MODULE=fcitx`, `XMODIFIERS=@im=fcitx`, with `fcitx5-frontend-gtk3`, `-gtk4` and `-qt6` installed (they weren't).
- `stone-desktop` 10: `im=auto` (fcitx5 when it's installed), `im=fcitx5` or `im=none` in the settings file. With fcitx5, the shell's environment gets the modules, and `stone-desktop-im.service` starts fcitx5 on the desktop's Wayland socket and X display (the X display whose lock file holds the nested shell's pid), replacing the session's fcitx5 while the desktop runs.

## The external desktop's own D-Bus session (2026-12-18, `stone-desktop` 11)

**Seen:** local audio and video opened from Files played on the phone's screen and speaker, in Clapper and also in mpv. Chromium and the shell's sounds went to the PC.

**Cause:** the session's D-Bus log: `Activating service name='org.gnome.Nautilus' requested by … comm="gnome-shell --wayland --nested"`. Files had been started by D-Bus (probably through its search provider), and D-Bus starts services with the session's environment, the phone's (`WAYLAND_DISPLAY=wayland-0`, no `PULSE_SINK`). Clapper is D-Bus-activated too (`DBusActivatable=true`), and everything Files opened inherited its environment, mpv included.

**What FuriLabs do** (their `gnome-shell` and `external-displays`): they share the phone's D-Bus session and handle only launches from the shell.
- Patch 0002 starts D-Bus-activatable apps from their `Exec` line in the nested setup. Its message names the problem: "in nested we reuse session bus which has variables for master compositor which leads to dbus activatable apps always spawning on master rather than slave."
- Patch 0007 kills an app's instances running outside the nested shell before launching it there, the phone's included.
- Their start script changes nothing in D-Bus, and doesn't route sound.
- So on their setup too, apps started by D-Bus from elsewhere (an app opening a file, a search provider, "open with") open on the phone. stone carries both patches.

**Fix: a D-Bus session for the external desktop.**
- The helper starts a `dbus-daemon` in `stone-desktop.service` (`$XDG_RUNTIME_DIR/stone-desktop/bus`) with the desktop's environment: its Wayland socket, sound sink, settings database, toolkit and input-method settings. The shell and its apps use it, and so do `stone-cast` (the screencast service) and fcitx5.
- `stone-desktop-env.service` adds the X display and Xwayland's authority file to its activation environment once the shell is up.
- The shell owns its D-Bus names there (`GNOME_SHELL_SKIP_DBUS=0`; every check in patches 0001, 0008 and 0010 is for `1`).
- gnome-shell 0011 (+stone5) limits 0007's kill to `GNOME_SHELL_SKIP_DBUS=1`: on its own session it only closed the phone's copy of an app launched on the desktop.

**Checked on the phone:**
- On the desktop's session: the shell owns `org.gnome.Shell`, its screenshot, notification and Mutter services (`DisplayConfig`, `ScreenCast`); its own settings portal, dconf service, GVFS, accessibility bus and fcitx5 run there.
- Files and Clapper, started by D-Bus from the desktop (`gio open`, as Files opens a file), run with `WAYLAND_DISPLAY=wayland-1` and `PULSE_SINK=stone-desktop`; a video with sound played on the external desktop, its sound stream on the `stone-desktop` sink. Notifications (`notify-send`) appear on the external desktop.
- The desktop's dark style now reaches its shell (its wallpaper changed to the dark variant): the shell reads it through the desktop's own portal.
- Not shared any more: the phone's keyring (saved passwords aren't unlocked on the desktop), drives mounted on the phone, calls and SMS. GNOME's app scopes (systemd on the session bus) aren't made: log warnings only.

**Qt title bars, GNOME's style (`stone-desktop` 12).** With the desktop's own session, its settings portal serves the desktop's database, so qtwayland's Adwaita decoration (Qt 6) gets the buttons it lacked before: `QT_WAYLAND_DECORATION=adwaita` replaces bradient. SpeedyNote showed GNOME's title bar with minimize, maximize and close. Qt 5 has no Adwaita plugin and falls back to one of its own, which has buttons too (no Qt 5 widget app is installed to check).

**Found: "Connection failed / Activation of network connection failed"** on the external desktop, from "System", while the network was fine. It is the nested shell's network indicator, which notifies every connection NetworkManager fails to bring up. Here that was mobile data: the gsm connection "Media" (APN `media.videotron`, roaming on Fizz EXT, two duplicate profiles, both set to connect automatically) stays in "connecting (prepare)" and fails, and NetworkManager retries it. ModemManager shows the modem registered (HSPA, roaming), oFono attached with roaming allowed, but no context comes up; Wi-Fi carried the traffic. Phosh shows nothing for this, so it only appeared on the desktop.
- gnome-shell 0012 (+stone6): beside phosh (`GNOME_SHELL_DISABLE_OSK=1`), the modem toggle's activation failures aren't notified. Mobile data is the phone's; Wi-Fi, wired, Bluetooth and VPN failures still are.
- Mobile data failing to activate while roaming is a phone-side issue, still open (it needs the radio log, as root).

**Also found: Clapper on the external desktop** said "Could not initialize supporting library". gst-droid's hardware decoder (`droidvdec`) failed to start, since Smooth gives the stream the whole video budget, and GStreamer's `playbin` doesn't fall back to software. `stone-desktop` 11 hides `droidvdec` from the desktop's apps when the stream leaves less than 720p30's worth (`GST_PLUGIN_FEATURE_RANK=droidvdec:NONE`; Smooth and Sharp leave nothing, Video half); Clapper then played in software.

## Start on connect, stop without a receiver, the phone's screen (2026-12-18, `stone-desktop` 13)

The maintainer's choices: Chromium and the desktop apps go into the image; then start on connect and the phone's screen going off.

**Into the image.** `rootfs/stone-debs.lock` now has `chromium-stone` (+stone3) and `stone-desktop-apps` 2. The image installs no Recommends, so the tray (AppIndicator) and Dash to Dock that `stone-desktop` recommends were missing from it; `stone-desktop-apps` 2 depends on them.

**Start on connect: a door, not the stream port.** stone-view reconnects every second when its stream closes. If a connection to the stream port started the desktop, stopping it from the phone's tile would start it again a second later. So a receiver asks on a separate port:
- `stone-desktop-door.socket` (TCP 5601 on the USB address, `FreeBind` since the link comes up after login, `Accept=yes`, enabled by default) runs `stone-desktop door` for each connection. It answers one line: `running`, `starting` (and starts `stone-desktop.service`), `off` (`autostart=no`) or `failed`.
- stone-view knocks when it opens, and again when the phone comes back after being unreachable (connections failing with a timeout or no route, then refused: plugged in again). A refused stream right after the stream closed means the desktop was stopped on the phone (or is restarting); then it waits, and a click in the window knocks. A line over the picture says which (starting, waiting for the phone, not running).
- Connections from stone-view now give up after 0.7–1 s; a phone that isn't there held the window for a minute or more before.

**Stop without a receiver.** `stone-cast -I SECONDS` exits with status 75 when there has been no client for that long (from its start, or from when the client left). `stone-cast.service` doesn't restart on 75 (`RestartPreventExitStatus`) and its `ExecStopPost` (`stone-desktop cast-exited`) stops the desktop; its apps close. `autostop=` minutes, default 15, 0 never. A receiver that vanishes without closing (cable pulled, PC asleep) sends nothing, and a still desktop sends nothing either, so both ends now use TCP keepalives: stone-cast after 5 s of quiet (3 probes 2 s apart, 10 s for unacknowledged data), stone-view after 3 s (3 probes 1 s apart). stone-cast also checks each second whether the client closed. With no client it encodes nothing; a client that connects gets the last frame, as before.

**The phone's screen.** `stone-cast -x COMMAND` runs `COMMAND arrived` when a client connects after none for a minute (`$XDG_RUNTIME_DIR/stone-cast-receiver` is touched each second while one is connected, so a stream restart or a settings change doesn't count) and `COMMAND left` when it goes. `stone-desktop receiver arrived` calls phosh's `org.gnome.ScreenSaver.SetActive(true)` on the phone's session bus (`phone_screen=off`, the default): the screen goes off as when the phone blanks by itself, and it locks after the phone's lock delay. The phone doesn't suspend (`sleep-inactive-*-type` is `nothing`), and screen-off power saving is already held off while the desktop runs (`stone-desktop` 7), so the desktop keeps its speed.

**The settings window** has a Connection group: start when the PC connects, stop without the PC after 5, 15, 30 or 60 minutes or never (restarts only the stream), and the phone's screen going off (both saved without restarting anything).

**Checked on the phone** (the helper, the new stone-cast and the units from a test copy, then the package built):
- Desktop stopped, a knock: `starting`; a client got the stream 4 s later; the phone's screen saver went active (`GetActive` true). A second knock: `running`.
- With `autostop=1`: the client left at 20:38:33; stone-cast logged "no receiver for 60 s: exiting" and the desktop stopped at 20:39:33. Screen-off power saving was back on afterwards.
- The cable pulled, simulated by taking the PC's end of the USB network down for 75 s with the new stone-view connected: stone-cast saw the client gone after 14 s ("Connection timed out") and stopped the desktop 60 s later. When the link came back, stone-view knocked (`starting`), the desktop started at once and the stream was back 6 s later.
- `autostart=no` with the desktop stopped: the knock answered `off` and nothing started.
- The settings window on the external desktop: the Connection group; switching the phone's screen off and on and applying wrote `phone_screen=` without restarting the stream.
- Not checked yet: a click in stone-view's window after stopping the desktop from the phone, and a real cable pull.

**Found by the maintainer: plugged in again, stone-view kept waiting for the phone.** The computer's end of the USB network never came up by itself: the phone's MAC is random on every boot, so the `stone-usb` profile matched no device and didn't autoconnect, and `tools/phone` brought it up by hand. Without 10.15.19.100 the connections went out through the default route and timed out. `tools/host-usbnet` fixes it on the computer: `10-stone-usbnet.link` (systemd) names the interface `stoneusb0` by its USB strings (`ID_VENDOR=stone-droidian`, `ID_MODEL=usbnet`), and `install.sh` ties `stone-usb` to `stoneusb0` with autoconnect. (The dock's Ethernet uses the same `cdc_ncm` driver, so the driver alone couldn't tell them apart.) A receiver package or a single-board computer's image needs the same.

## Protocol version 1: clipboard, keys, microphone, reconnects (2026-12-18, `stone-desktop` 14)

The maintainer's list: the phone's screen off by itself while the desktop runs, the clipboard both ways, media and volume keys, the receiver's microphone, a version handshake (so the single-board computer's receiver is written once against a settled protocol), and smoother reconnects.

**The phone's screen.** Its idle timeout is 0 (never), so a phone woken during a session stayed on. While the desktop runs (`phone_screen=off`), `power-hold` sets `org.gnome.desktop.session idle-delay` to 60 s unless it is shorter, keeping the phone's own value in `~/.local/state/stone/idle-delay`; `power-release` puts it back (unless it was changed meanwhile), and so does `stone-desktop-power-restore.service` after a crash. Checked first: with the delay changed live to 10 s, phosh's screen saver went active 10 s later.

**The protocol** (written down in `stone-input.h` and `stone-audio.h`):
- Version 1, capability bits (clipboard, microphone, media keys). The receiver says hello first on the input connection (`SI_HELLO`) and on the sound connection (an `SAHI` chunk); the phone answers each. An older phone doesn't answer, and the receiver then sends nothing new; an older receiver never says hello, and the phone sends it nothing new. The stream and the door are unchanged.
- **Clipboard**, on the input connection, both ways: `SI_CLIPBOARD` with the kind (UTF-8 text or PNG) and the length, then the contents (at most 16 MiB). Each side remembers what it sent and what it got, so nothing echoes back.
- **Microphone**, on the sound connection: the phone tells the receiver when an app on the desktop starts and stops recording from its microphone (`SMON`), and the receiver sends 48 kHz mono PCM (`SMIC`) only in between, so the PC's microphone is open only while it's used.
- **Keys** stay ordinary keys (`SI_KEY`); the phone acts on them.

**On the phone:**
- *The stone desktop extension* (`stone-desktop@stone-droidian`, in the package; the helper keeps it in the desktop's own `enabled-extensions`). GNOME's media keys belong to gnome-settings-daemon, which doesn't run for this desktop, and mutter offers no clipboard protocol to other programs. The extension owns `org.stone.Desktop` on the desktop's own D-Bus session: `ClipboardChanged(mime, data)` when an app copies (from `Meta.Selection`, Wayland and X11 apps alike), `SetClipboard(mime, data)`. It grabs the volume, mute, play, pause, stop, next, previous and mic mute keys: volume changes the desktop's own sink (`PULSE_SINK`) in 5 % steps with GNOME's on-screen level, media keys go to a playing MPRIS player (else the first), mic mute mutes `PULSE_SOURCE`.
- *stone-input* now runs on a GLib main loop: it answers the hello and relays the clipboard between the receiver and the extension.
- *stone-audio* answers its hello, watches the desktop microphone's recording streams (libpulse subscription) and plays the receiver's microphone into `stone-desktop-mic-sink`, a null sink whose monitor is remapped as `stone-desktop-mic` ("PC-microphone"), the desktop's default source (`PULSE_SOURCE`). The helper matches PulseAudio modules by exact argument now (`sink_name=stone-desktop` also matched `stone-desktop-mic-sink`).
- *Reconnects:* stone-input and stone-audio listen first and then wait for the nested desktop's display or sink; a receiver connecting while the desktop starts waits in the backlog instead of being refused.

**stone-view:** says hello on both connections; sends the PC's clipboard when it changes (Wayland gives a window the clipboard when it has the focus) and right after the phone's hello; puts the desktop's into the PC's; records the default input only between the phone's microphone messages (`-M`: never); and after the stream comes back, connects input and sound at once and then every quarter second for five seconds (before, every 2 s, with "Connection refused; view only for now").

**Checked on the phone** (a test copy on spare ports, so the maintainer's viewer stayed connected; Python clients on the PC):
- Hello: the phone answered protocol 1, capabilities 0x7.
- Clipboard from the PC: an X11 app on the desktop read "copied on the PC …". Copied on the desktop: it reached the client as `SI_CLIPBOARD` at once. (First try: GJS rejects `@` in a variant signature; the signal is built from child variants now.)
- Volume keys as `SI_KEY` 115/114: the desktop's sink went 66 % → 76 % → 71 %.
- Microphone: hello answered, "no app records"; `parecord` on `stone-desktop-mic` → "an app records"; a 1 kHz tone sent as `SMIC` was recorded (RMS 8485 for a 12000-peak sine); recorder gone → "no app records".
- A control connection made while the desktop restarted was accepted as soon as the new stone-input started (before the desktop was up) and answered 0.8 s later.

**Checked by the maintainer** (installed, with the new stone-view): the clipboard both ways, text and images; the PC keyboard's volume, mute and media keys on the desktop (GNOME's volume level shown there, play and pause reaching the player); the phone going dark and locking a minute after being woken during a session; input and sound coming back with the picture after desktop restarts, without "view only". The microphone wasn't checked by hand: the PC has no microphone.

**stone-view's microphone, checked with a tone:** PipeWire's PulseAudio layer has no `module-sine-source`, so a 440 Hz tone (amplitude 6000) played into a temporary null sink on the PC was the input (`PULSE_SOURCE=….monitor`). A test build of stone-view used only the sound connection, on a spare port with a second stone-audio, so the maintainer's viewer kept its connections. `parecord` on the desktop's PC-microphone: stone-view was told to record and to stop, and the recording held the tone (amplitude 5018 at 440 Hz, 2 at 300 and 1000 Hz). It also held a constant offset: the maintainer's own viewer recorded too, from the PC's default input, the dock's S/PDIF input, which gives a constant value with nothing connected (23552 when the tone source was missing and stone-view fell back to it). On a PC without a microphone, `stone-view -M` keeps it out.

## The receivers: a shared core, and one for single-board computers (2026-12-18, in progress)

The maintainer: the receiver should suit weak single-board computers, since that is the hardware people will use; for a $75–100 phone that means an RK3566 or even an RK3528 board: little CPU, hardware decoders.

**What that rules out:** decoding or converting pictures on the CPU (stone-view decodes in software and hands GTK a copy of each picture), and a desktop under the receiver. On such a board every pixel has to go from the hardware decoder to the screen without the CPU touching it.

**The split:**
- `stone-link.c` / `stone-link.h`, the core, shared by every receiver: the door, the stream (keepalives, reconnecting, cutting frames at stone-cast's delimiters), the control connection (hello, input, pings, the screen, the clipboard), the sound connection with its threads (sound out, microphone in), and the status line. GLib's main loop only, no toolkit.
- `stone-link-audio.h`: sound out and microphone in, through PulseAudio (`stone-link-audio-pulse.c`, a PC) or ALSA directly (`stone-link-audio-alsa.c`, a board without a sound server; `STONE_ALSA_OUT`, `STONE_ALSA_IN`).
- Front ends: `stone-view.c` (GTK, libavcodec, a window: the PC; now about 690 lines instead of 1060) and `stone-dock.c` (the board). `Makefile.receiver` builds both.

**stone-dock, the single-board computer's receiver:**
- Video through GStreamer: `appsrc ! h264parse ! DECODER ! kmssink`, shown at once (`sync=false`, no queues). GStreamer because every board family has its own hardware decoder interface and GStreamer has upstream elements for each: V4L2 stateless (`v4l2slh264dec`: Rockchip and Allwinner on mainline kernels), V4L2 stateful (`v4l2h264dec`: Raspberry Pi, Amlogic), Rockchip's MPP (`mppvideodec`, vendor kernels), VA (a PC); `avdec_h264` in software only as the last resort. kmssink puts the decoder's dma-buf buffers on a display plane as they are, scaled by the display controller, with no desktop. `STONE_DOCK_DECODER` and `STONE_DOCK_SINK` override the choice (a window sink to try it on a PC).
- While there is no stream, a second pipeline (`videotestsrc ! textoverlay ! kmssink`) shows the status line; the two change over only when the stream starts or stops.
- The screen's size goes to the phone from kmssink (`display-width`, `display-height`).
- Input through libinput (all of seat0): keys go as their evdev codes, which is what the phone takes; mice move an absolute position over the desktop, one desktop pixel per unit of motion; the desktop draws its own pointer. On a text console it switches to graphics mode and turns the console's keyboard off, so keys don't reach a login prompt.
- Sound and microphone through ALSA. No clipboard: a board has none of its own.

**Tried on the PC** (GStreamer 1.28.2; the maintainer's viewer closed, since the phone serves one receiver at a time):
- stone-view on stone-link: door, stream, both hellos, the screen size and the clipboard as before; after a desktop restart, stream, input and sound back within the same 5 ms.
- stone-dock in a window (`STONE_DOCK_SINK=waylandsink`): it chose `vah264dec`; the status screen came up while the desktop restarted and the video came back after. libinput opened nothing (the user isn't in the input group); it now says so after 3 s instead of staying quiet.
- `avdec_h264` showed nothing at first: its I420 pictures in system memory weren't accepted by the window sink. Only the software decoder now gets a `videoconvert`; hardware decoders stay linked straight to the sink, so their dma-bufs aren't copied.

**Found: GStreamer's H.264 decoders held every picture until the next one.** `stone-dock -m` (time from appsrc to the sink) gave 9.3–9.6 ms with `vah264dec` at about 105 frames a second, against 1.1–1.5 ms with `avdec_h264`; with a still desktop, the one frame sent never came out. The decoder had the frame 0.5 ms after it was pushed and logged it decoded ("Live source, will run on low-latency mode", "dpb size 1, max_reorder_frames 0"), and `compliance=flexible` changed nothing. The reason is in GStreamer's `gst_h264_dpb_needs_bump()` (gst-plugins-bad, `gsth264picture.c`): its low-latency rules start with `if (!gst_h264_dpb_has_empty_frame_buffer (dpb)) goto normal_bump;`, and the phone's encoder writes `max_dec_frame_buffering` 1 in the SPS, so with one picture in it the buffer is always full, and normal bumping outputs a picture only when the next one needs its place. Every decoder on `GstH264Decoder` does this (VA, V4L2 stateless, which is Rockchip's and Allwinner's on mainline kernels, NVIDIA, D3D); libavcodec and Chromium don't. A desktop's frames come only on changes, so the last change of a burst (a typed letter, a moved window) stayed off the screen.
- Fix in stone-dock: each SPS gets `max_dec_frame_buffering` 2 before GStreamer sees it (a small SPS parser, `sps_room_for_two()`; the field is the last of the VUI, the NAL is unescaped, rewritten and escaped again). A larger bound is valid; with room in the buffer, GStreamer's low-latency rules apply (no reordering), and each picture goes out as soon as it is decoded. The phone's stream is unchanged.
- After: `vah264dec` 0.2 ms median from appsrc to the sink (worst 0.6–3.1 ms) at 108–120 frames a second; the still desktop's frame shows. stone-dock took about 9 % of one PC core with the hardware decoder (`avdec_h264`: 18 %).

**On an RK3399 tablet** (the maintainer's Acer Chromebook Tab 10, postmarketOS 25.06, kernel 6.6, GStreamer 1.26.3; the closest thing at hand to the target boards; the phone on its USB port, the tablet's end at 10.15.19.100 through a NetworkManager profile, `stone-usb`, beside postmarketOS's own "USB Networking", which had taken the interface with 172.16.42.1). The desktop ran `latency-clock.py` (a picture every frame, 107–120 a second at 1360×768); `stone-dock -m`:
- The decoder: `v4l2slh264dec` on rkvdec, the V4L2 stateless path of RK3566 boards on mainline kernels. With the SPS fix, a still desktop's frame shows.
- In a window inside Plasma Mobile (waylandsink): every frame shown, 1.7–1.8 ms median from appsrc to the sink (p90 2 ms), about 13 % of one core (the decoding thread 8 %, receiving 4 %, the window 1 %).
- Without h264parse: decoders built on `GstH264Decoder` parse the stream themselves and get whole access units, so h264parse only parsed it twice; leaving it out for them saved 1.6 % of a core at the same latency. The others keep it.
- With kmssink (Plasma stopped, no desktop): first only 30 pictures a second, and the frames waited in front of the decoder, the delay growing to 7–9 s. Two fixes: a one-picture queue between decoder and sink that drops the older picture (every frame is still decoded, only the newest shown; the decoder never waits for the screen), and kmssink's `skip-vsync` (its own description: "should be used for atomic drivers to avoid double vsync"; each picture had waited two refreshes). Then: 60 pictures a second on the 60 Hz panel, 6.4–6.7 ms median from appsrc to the sink (worst 18 ms, including the wait for the next refresh), 17.3 % of one core for the video; the sound through ALSA's default (PulseAudio here) about 12 % more.
- The screen's size went to the phone (1536×2048, the panel being portrait; the desktop showed across its width).
- Touchscreens: the first finger points and holds the left button, mapped to the picture as kmssink shows it.
- Found while trying it by hand: the USB link dropped once (the tablet logged `error -71` four times re-enumerating the phone and gave up; a replug brought it back), and the tablet's end had no address afterwards: `stone-usb` didn't connect by itself, and postmarketOS's "USB Networking" profile claims `usb0`. `tools/host-usbnet/install.sh` sets the tablet up like the PC (the interface named `stoneusb0` by its USB strings, `stone-usb` connecting by itself); it now creates `/etc/systemd/network`, which postmarketOS doesn't have.
- Tried by the maintainer, with a Logitech K400 Plus (keyboard and touchpad) on the tablet: stone-dock on the panel through kmssink, no desktop; plugged in, it connected by itself; it "felt nice and responsive".
- **Found with strace: kmssink's start-up kept the main loop busy for about 2 s.** stone-dock's new counters showed no network load to speak of (the moving clock changes a strip of the screen: about 100-byte frames, 0.1 Mbit/s, one wake-up and one read per frame), yet the main thread took 7.5 % of a core. strace on it: 29,258 `newfstatat` (half failing) and 14,620 `nanosleep` in 10 s, `/dev/dri` and `/dev/dri/card2`…`card63` again and again, with 20 µs sleeps from libdrm. kmssink without a device named tries a list of drivers (`kms_open()` in gst-plugins-bad 1.26: i915, radeon, nouveau, vmwgfx, exynos, amdgpu, imx-dcss, imx-drm, imx-lcdif, then rockchip), and libdrm's `drmOpen()` looks for each absent one through every card number, waiting up to 50 × 20 µs for each card that doesn't exist. Nine absent drivers: about 2 s of busy main loop each time a kmssink starts (at launch, and at each change between the status screen and the video), with no frames handed over meanwhile; it was also behind the 150–580 ms worst cases right after connecting. (kmssink's `fd` property doesn't help: after a stop the sink forgets the descriptor and refuses a new one.)
- Fix: stone-dock finds the display itself, the first `/dev/dri/cardN` with a connector in `/sys/class/drm` (`cardN-NAME`), asks its driver name with `DRM_IOCTL_VERSION` (the structure declared in stone-dock, so neither libdrm's headers nor the kernel's are needed; postmarketOS has only libdrm's), and gives kmssink `driver-name`: the first card it tries is the right one. `STONE_DOCK_DRM_DRIVER` names another. Start-up then made 275 `stat` calls and no sleeps.
- After: the main thread 3.4 % of a core (from 7.5 %), the whole of stone-dock 13.9 % (from 17.3 %) for the video, 106–112 frames a second in and 60 shown; 4.9–6.6 ms median from appsrc to the sink, worst 17–32 ms including the first seconds.
- The idle status screen: one 960×540 picture a second instead of two at 1280×720 (it is scaled up by the display): 1.5 % of a core instead of 5.9 %.
- What's left is GStreamer's own: the decoding thread (slice headers parsed by `GstH264Decoder`, the V4L2 requests) 7.3 % at 108 frames a second, the sink 3.2 % at 60. On a 60 Hz screen half the frames were decoded and never shown.

**Matching the receiver's rate** (`stone-desktop` 15):
- stone-dock reports the screen's refresh rate: the mode of the CRTC driving the first connected connector (kmssink keeps the mode it finds), else the connector's preferred mode, through the kernel's mode ioctls (`GETRESOURCES`, `GETCONNECTOR`, `GETENCODER`, `GETCRTC`; the rate from clock / (htotal × vtotal)). The tablet: `1536x2048@60`. stone-view already sent its monitor's rate.
- stone-cast caps its frames at the receiver's rate when that is lower than the desktop's: it rereads the rate stone-input keeps (`~/.cache/stone/receiver`) when it changes, and encodes at most one frame per refresh. A frame that comes too soon waits for its turn (a timer), and then the newest picture is encoded, so the last change of a burst still goes out. No restart: switching between the PC's 120 Hz screen and a 60 Hz board changes it within a second.
- On the tablet with the moving clock: 60 frames a second in, 59 shown (was 106–112 in); 2.2–3.1 ms median from appsrc to the sink (was 4.9–6.6: frames no longer wait behind a picture that was about to be replaced); the decoding thread 4.6 % of a core (was 7.3 %), the main thread 2.2 % (3.4 %), the whole of stone-dock 10.0 % (13.9 %). On the phone the encoder went from about 110 frames a second to 60 while mutter drew 160.

**Done since:** stone-dock with kmssink on a board (the RK3399 tablet, below) and the packages ("Packaged: the receivers").

## Packaged: the receivers (2026-12-19, `stone-receiver` 6)

`receiver/` in this repository (not `rootfs/packages/`: these go on other computers), with `prepare.sh` assembling the source from `tools/convergence` and `tools/host-usbnet`:
- **`stone-usb-host`** (all architectures): the computer's end of the USB network. `/usr/lib/systemd/network/10-stone-usbnet.link` names the phone's interface `stoneusb0` by its USB strings, and a NetworkManager profile, `stone-usb` (10.15.19.100/24, autoconnect), is read-only in `/usr/lib/NetworkManager/system-connections` (mode 0600, or NetworkManager ignores it), so nothing is scripted at install. postmarketOS keeps its own "USB Networking" profile there too.
- **`stone-view`**: the PC's viewer and a desktop entry.
- **`stone-dock`**: the board's receiver and `stone-dock.service`, shipped disabled: it runs on tty7 (`TTYPath`, `StandardInput=tty`, so stone-dock can switch the console to graphics and turn its keyboard off; `chvt 7` first) as the `stone-dock` user, made by sysusers, with the video, input, audio and render groups. Settings through `systemctl edit stone-dock` (`STONE_ALSA_OUT`, `STONE_ALSA_IN`, `STONE_DOCK_DECODER`, `STONE_DOCK_DRM_DRIVER`). It builds for x86 as well (a small x86 computer as the dock).
- **Debian / Ubuntu** (`receiver/debian`, native, `dpkg-buildpackage -b`): built on the PC, amd64 (Ubuntu 26.04). debhelper's compat 13 needs `dh $@ --with installsysusers` (the sysusers step is in the default sequence only from compat 14); `dh_installsystemd --no-enable --no-start`; the profile's mode put back to 0600 after `dh_fixperms`. lintian's only complaints are the project's `stone@localhost` sign-off and the deliberate 0600. arm64 Debian packages need an arm64 Debian system to build on (the PC has no arm64 emulation).
- **postmarketOS / Alpine** (`receiver/alpine/APKBUILD`, `stone-dock` with the `stone-usb-host` subpackage; a pre-install script makes the user): built on the RK3399 tablet with `abuild -d`, aarch64. abuild wants an RFC 822 maintainer address, so the APKBUILD has the project's GitHub noreply address. Its warnings ask for `-systemd` and `-doc` subpackages (Alpine's convention), left as they are. On an OpenRC Alpine with eudev, the `.link` file isn't read; postmarketOS with systemd reads it.
- **Found installing on the tablet (`stone-receiver` 2):** stone-dock stayed at "Waiting for the phone": NetworkManager hadn't read the new profile (it reads profile files only when told, `nmcli connection reload`, or at its start), and with no profile matching `stoneusb0` it made its own DHCP "Wired connection 1", which never gets an address from the phone. `stone-usb-host` now reloads NetworkManager's profiles after install, upgrade and removal (the one script it has). Also from the service's log: "Fontconfig error: No writable cache directories" (the status screen's text; the user has no home): the unit gets `CacheDirectory=stone-dock` and `XDG_CACHE_HOME` there.
- **Checked on the tablet** (`stone-receiver` 2, replugged): `stone-usb` from `/usr/lib/NetworkManager/system-connections` active on `stoneusb0` with 10.15.19.100; `stone-dock.service` enabled, running as `stone-dock`; door, stream, input and sound connections within 0.27 s of its start; the screen reported as `1536x2048@60`; no fontconfig error. The sound card was busy ("Resource busy"): the PulseAudio and PipeWire of the stopped Plasma session still held it. Sound that can't be opened was then off for the whole connection; since `stone-receiver` 3 it is tried again every 5 s (in stone-link, so stone-view too). On a board running only the dock nothing else holds the card; on the tablet, Plasma's service has to be disabled for a dock at boot.
- **The microphone on the tablet** (`stone-receiver` 4): the tablet's own microphone (`DMIC PCM`, card 0 device 1, the generic `dmic-codec` driver) gives only zeros, also to plain `arecord` with the service stopped and its UCM profile's one switch (`Int Mic Switch`) on: this tablet's support under postmarketOS's kernel, not stone-dock. With a USB sound card and a headset (`STONE_ALSA_IN=plughw:CARD=AUDIO,DEV=0`; its headphone level set to 3 % first): stone-dock got the phone's "an app records" and opened it, and its first read failed with "I/O error". `arecord` with the same 40 ms buffer worked; stone-link-audio-alsa.c alone, as the user, failed the same way: with `snd_pcm_set_params()`'s start threshold a read of one 10 ms chunk didn't start the capture. The capture is now started explicitly when opened (`snd_pcm_start`); then 200 chunks of 10 ms read cleanly. With version 4 installed: the phone's recording from its PC-microphone carried the headset microphone's noise floor exactly (RMS 3–4, as `arecord` on the tablet), and, once an inline resistor cable between headset and sound card was taken out (it had cut the microphone too), the maintainer's voice: RMS 170–1100 a second, peaks up to 8,000 (one up to 31,463).
- **arm64 Debian** (`stone-receiver` 6), built on the phone (Droidian is Debian trixie on arm64), the RK3566/RK3528 boards' usual system being Debian or Armbian. The build dependencies were checked first (`apt-get -s`): most were installed from earlier builds; `libpulse-dev` doesn't install on Droidian (its `libpulse0` is a Droidian version) and the private copy in `~/build/pulsedev` serves, as for stone-desktop; `libavcodec-dev`, `libavutil-dev`, `libswresample-dev` and `libswscale-dev` went the same way into `~/build/avdev` (`apt-get download`, `dpkg -x`, the `.pc` paths rewritten, the `.so` links pointed at the installed libraries, which are the same version); `dpkg-buildpackage -b -d`. The packages depend on Debian trixie's libraries (`libgtk-4-1 (>= 4.12.0)`, `libavcodec61`, `libgstreamer1.0-0 (>= 1.20.0)`…), nothing of Droidian's.
- **stone-view with GTK before 4.20:** it didn't build there (Debian trixie has GTK 4.18, Ubuntu 24.04 4.14): GTK's YUV textures (`GDK_MEMORY_G8_B8_R8_420`, per-plane strides) are new in 4.20, and the colour states (`GdkCicpParams`) in 4.16. With an older GTK, libswscale converts each picture to RGB on the CPU (BT.709, narrow range in), a plain RGB texture; 4.20 and later keep the GPU path. The Makefiles add libswscale only when GTK is older than 4.20.
- **The dock's own keys** (`stone-receiver` 5), taken by stone-dock and not passed to the phone, whatever the connection's state: Ctrl+Alt+Backspace restarts it (it exits; the service starts it again after 2 s; run by hand it just quits), Ctrl+Alt+Esc quits until the next boot (exit status 3: `SuccessExitStatus=3`, `RestartPreventExitStatus=3`), giving the console back its keyboard and text mode, so Ctrl+Alt+F1… reach a login prompt on the board. A release of everything held goes to the desktop first. Neither does anything on a default GNOME desktop. The maintainer skipped the tablet's own microphone: the tablet was only a stand-in for a board.
- On postmarketOS, ALSA's default device goes through PulseAudio, which the service's user can't reach: the service needs the card named (`STONE_ALSA_OUT=plughw:CARD=rk3399grusound,DEV=0` on the tablet).

## Renamed: the receivers are PocketDesk (2026-12-19)

The receivers aren't specific to stone: the protocol, the viewer and the dock work with any Droidian phone that has the phone side, and 10.15.19.82 is Droidian's USB address everywhere. The maintainer chose the name **PocketDesk** and a repository of its own, `~/Documents/GitHub/pocketdesk` (to be published as github.com/alpha-liu-01/pocketdesk), for the receiver only; the phone side keeps its name (`stone-desktop`) until it is made portable.
- The repository: `src/` (`pocketdesk-view.c`, `pocketdesk-dock.c`, the `pocketdesk-link` core and its two sound back-ends, the protocol headers `pocketdesk-input.h` and `pocketdesk-audio.h`), `data/`, `Makefile`, `debian/` (packages `pocketdesk-usb-host`, `pocketdesk-view`, `pocketdesk-dock`, which replace the `stone-*` receiver packages), `packaging/alpine/APKBUILD`, `README.md`, `docs/user-guide.md`, `docs/protocol.md` (the wire format, version 1, for porting the phone side or writing another receiver). License MIT, like stone-droidian.
- Renamed: identifiers `PD_*` (`PD_KEY`, `PD_HELLO`, `PD_CAP_*`, `struct pd_msg`, `PD_AUDIO_*`…), the API `pd_link_*`, settings `POCKETDESK_ALSA_OUT`, `POCKETDESK_ALSA_IN`, `POCKETDESK_DECODER`, `POCKETDESK_SINK`, `POCKETDESK_DRM_DRIVER`; the interface `pocketdesk0`, the profile `pocketdesk-usb`, the dock's service `pocketdesk-dock` and user `pocketdesk`; the window title "PocketDesk". The wire format is unchanged, so `stone-desktop` 14 and later work as they are (checked: door, stream, both hellos).
- **Other phones' USB:** Droidian's own gadget (`mtp-configfs`, RNDIS) takes its USB IDs and strings from the device's Android properties, so nothing about it is common across phones. PocketDesk keeps a rule for known ports (`10-pocketdesk-stone.link`) and adds `pocketdesk-pair`: with the phone plugged in, it writes `/etc/systemd/network/10-pocketdesk-SERIAL.link` naming that phone's interface `pocketdesk0` by its USB serial number and IDs (`--list`, `--forget`). On the maintainer's PC it lists two USB network devices with the same driver, the phone and the DisplayLink dock's Ethernet, which is why pairing without naming one refuses when there are several.
- Removed from stone-droidian once PocketDesk was installed on the PC (the maintainer's decision): `receiver/`, the receiver sources in `tools/convergence/` (`stone-view.c`, `stone-dock.c`, `stone-link*`, `Makefile.receiver`) and `tools/host-usbnet/` (now `pocketdesk-usb-host`). `stone-input.h` and `stone-audio.h` stay: they are the phone side's. The phone side's texts (the stone-desktop README and package description, the settings window, the quick setting's hint, the services' comments) name `pocketdesk-view`; `tools/phone` brings up `pocketdesk-usb` if it is there, else `stone-usb`. Earlier sections of this document keep the old names (stone-view, stone-dock, `stoneusb0`) as they were at the time.

## Android apps and the external desktop (2026-12-19, `stone-desktop` 16)

The maintainer asked whether Andromeda (the Android subsystem) and the external desktop harm each other. Seen: Android apps opened on the phone stay on the phone; opened from the external desktop, nothing happens.

**Why nothing happens:** the Android apps' entries (`~/.local/share/applications/android.*.desktop`, written by Andromeda) run `andromeda app launch PACKAGE`. Its `maybeLaunchLater()` looks for the Android session's service on the D-Bus session bus; on the external desktop's own bus (since `stone-desktop` 11) it isn't there, so it starts `andromeda-session.service` (already running: nothing changes) and waits for Android to be unlocked, a signal that comes only on the phone's bus, for up to 5 minutes (`SESSION_START_TIMEOUT_SEC`), then notifies "Android did not start". Seen: the launch from the desktop (01:54:39, `WAYLAND_DISPLAY=wayland-1`, the desktop's bus and sink) still waiting minutes later; `andromeda status` from the desktop's environment works (it asks the container) and shows Android drawing on `wayland-0`.

**What doesn't harm either side:**
- The Android session runs as a systemd user service (`andromeda-session.service`) with the phone session's environment: nothing launched from the desktop moves it to the desktop's display, and `stop-apps` (processes on `wayland-1`) never ends it.
- The phone's screen going off when a receiver connects is an ordinary screen-off for Android ("Screen state: Off"); screen-off power saving being off while the desktop runs means Android isn't dozed either (some battery).
- Memory, with both running: 4.0 GB of 7.4 GB available, no memory pressure (`/proc/pressure/memory`); the desktop about 440 MB, Android about 1–1.5 GB (`system_server`, its system UI, settings, zygote).
- Sound, microphone and clipboard are separate: Android uses the phone's.

**The shared resource:** the video hardware. On this phone (Venus, Snapdragon 4 Gen 1) encoding and decoding share about one 1080p60 stream (489,600 macroblocks a second). Android apps decode in hardware through the host's Qualcomm Codec2 store: H.264 (NewPipe, `c2.qti.avc.decoder`), VP9 (NewPipe, `vp9d` sessions in the kernel's log) and HEVC (Glimpse, `h265d`), checked 2026-12-19 (`docs/android-apps.md`). In Smooth or Sharp the stream takes all of it: a video in Chromium or an Android app may then not get the hardware decoder (most players decode in software instead), and a video holding the hardware can keep the stream's encoder from starting until it lets go (stone-cast retries). Video mode leaves half. Phones with bigger video hardware may not run into this.

**`stone-desktop` 16:**
- The stone desktop extension hides Android apps and Andromeda's own entries (its full UI, its store, its APK installer: the id `android.*`, or a command that is `andromeda`) from the external desktop's app grid, search, dock and app menus: it wraps the shell's `ParentalControlsManager.shouldShowApp()`, which they all ask, and emits `app-filter-changed` so they redraw; disabling puts the class's own back. The phone (Phosh doesn't load the extension) keeps them. An APK opened in the desktop's Files would still go to Andromeda's installer and wait the same way.
- The settings window's Screen description and the README explain the video hardware's sharing, as this phone's limit.
- Checked by the maintainer (installed, the desktop restarted): the Android apps are gone from the external desktop's app grid; the phone keeps them.

## Found: phoc crashed once when the desktop stopped (2026-12-18, open)

**Seen:** stopping the external desktop from the tile took the whole phone session down; it came back at the lock screen.

**What the logs show:**
- `phosh.service: Main process exited, code=killed, status=11/SEGV`: phoc segfaulted at 21:10:03.53, 0.7 s after the external desktop's GNOME Shell began shutting down, and within 10 ms of a touch ending on the phone's screen (probably closing the quick-settings panel). phosh and every phone app then lost their display, and systemd restarted the session 7 s later. The phone didn't reboot.
- phoc logged nothing first. There was no core dump: `systemd-coredump` wasn't installed (it is now, with `libwlroots12a-dbgsym` +stone5).
- phosh.service's restart counter was at 3, so phoc had failed twice before since that morning's boot; those entries had already rotated out of the journal.
- The desktop had stopped about ten times that evening without this.

**Not reproduced:** 12 deliberate stops, 6 by `systemctl` with taps on the screen around each and 6 by the maintainer with the tile followed at once by a tap to close the panel. phoc kept running, and there was no core dump.

**Suspects, unconfirmed:** the external desktop's shell allocates its buffers through phoc's `android_wlegl` (libhybris), and stone's wlroots patches 0004 and 0006 change those buffers' lifetimes; but they cover buffers shown on a surface, and the nested shell shows none on phoc. A backtrace is needed: after the next crash, `sudo coredumpctl info phoc`. phoc has no debug-symbol package (its +stone2 build's wasn't kept); a rebuild with `-dbgsym` would give its own frames.

## Found: blocky seconds while a video plays (2026-12-18)

**Seen:** now and then part of the external desktop turned into big blocks of colour, and cleared up a few seconds later. Not tied to whether a video was being decoded.

**In `stone-cast`'s log:** while a YouTube video played, frames kept coming at 60–80 a second, but every 20–40 s the stream's bitrate fell to 0.5–1.8 Mbit/s for about 5 s. A screenshot of the blocks (YouTube's overlay at 14:50:22) fell on the start of one of those stretches (14:50:24–28 at 0.5–0.9 Mbit/s). Even outside them the bitrate stayed far below the 40 Mbit/s asked for.

**Measured:**
- `stone-cast -o FILE` writes the stream it sends to a file. A small decoder tool (`qpstat`, libavcodec's exported per-block QP) gives each frame's mean QP, checked against x264 streams at a known QP.
- The encoder's own report (`video-qp-average`) stays 0, and its slice headers carry QP 0 or 10, with the real quantization per macroblock.
- The same YouTube video, 60 s from its start, three ways:
  - as before: whole 120-frame stretches at QP 51, the coarsest H.264 has (1.1 Mbit for 120 frames), between stretches near QP 1;
  - with real timestamps: no frame at QP 40 or above, the worst at QP 20;
  - with a QP ceiling (`video-qp-max` 36) and intra refresh (`intra-refresh-period` 120) as well: no better, and up to ~80 Mbit/s with the refresh.

**Cause:** `stone-cast` stamped each frame number × 1/FPS. Frames come only when the desktop changes, so at 120 Hz they came stamped 1/120 s apart but often 15–30 ms apart in fact, and the encoder's rate control (CBR) swung between extremes.

**Fix (`stone-desktop` 9):** each frame carries its real time. `-F` brings the fixed steps back for comparison.

## Measured: the hardware H.264 encoder

**`droidvenc` (gst-droid) cannot encode a desktop as it stands.** Its sink pad takes only `video/x-raw(memory:DroidVideoMetaData)`, the camera's buffers for recording.

The library under it, libdroidmedia, does take raw frames (`DroidMediaCodecEncoderMetaData.meta_data = 0`). The vendor's encoder lists these input formats:
- `0x15` NV12;
- `0x13` I420;
- `0x14`, `0x27` and `0x7f420888`, the flexible YUV formats;
- `0x7f000789`, Qualcomm's aligned NV12.

It takes no RGB, so the desktop's frames need a conversion to YUV first, on the GPU.

**The test:** `tools/convergence/enclat.c` feeds timed NV12 frames to the hardware H.264 encoder: CBR, a header before each sync frame, and noise with a moving block as content. It reports the time from queueing a frame to its encoded output. That includes copying the frame into the codec's input buffer, but no capture, conversion or transport. 600 frames (300 at 30 fps), the first 10 dropped from the figures.

| Mode | Bitrate | Screen on: p50 / p90 / p99 / max (ms) | Screen off: p50 / p99 (ms) | Average frame |
|---|---|---|---|---|
| 1920×1080, 60 fps | 20 Mbit/s | 19.6 / 21.5 / 22.6 / 28.4 | 31.0 / 47.5 | 41 KB |
| 1920×1080, 30 fps | 12 Mbit/s | 23.7 / 24.9 / 26.1 / 26.2 | 45.3 / 54.2 | 49 KB |
| 1280×720, 60 fps | 10 Mbit/s | 14.1 / 15.1 / 17.3 / 23.4 | 26.8 / 33.2 | 21 KB |

- **It keeps up:** every frame came out at 1080p60, about one frame time behind its input.
- **Declaring 30 fps makes it slower** than declaring 60 fps. The encoder clocks itself by the declared rate, so a low-latency stream should declare the highest rate.
- **The phone's screen state matters a lot.** With the screen off, mobile-power-saver's power settings make every step slower: the median goes from 20 to 31 ms at 1080p60. A convergence mode where the phone's own screen goes dark must keep the phone in its screen-on performance state. FuriLabs' app has a "power profile overdrive" switch for this.
- **The other steps of route C, estimated, not measured:**
  - RGB to NV12 on the GPU: a few ms;
  - the transfer of a 40 KB frame over USB 2.0: about 1–2 ms;
  - hardware decoding on a PC: a few ms;
  - waiting for the monitor's next refresh: on average half a frame, 8 ms at 60 Hz.
  
  With the encoder's 20 ms, that's roughly 35–45 ms from the composed frame to the monitor at 1080p60, and less at 720p. To be measured end to end.
- **Copies:** the frame is copied into the encoder (the test's raw path). Feeding gralloc buffers directly, as the camera path does, would remove copies and probably some milliseconds.

**For the single-board-computer decision:** with these numbers, route C at about 40 ms is close to what a DisplayLink dock should give. A DisplayLink dock also compresses, in DisplayLink Manager on the phone's CPU, but its latency on this phone is unmeasured. Test C with the PC first, end to end; that settles whether an SBC is worth buying.

## Open questions

- Apps on the nested desktop: buffer formats other than RGBA and RGBX from libhybris are still refused (none seen yet).

- Qualcomm gralloc: a linear dma-buf for the screencast's native buffers (route A or B scanout); for route C, a YUV buffer the encoder takes directly.
- The DK1522 on stone: working on DisplayPort (above). Open: why the DVI port reports no monitor; the time from a flip to the monitor; making it start by itself (a service, a udev rule, `evdi` at boot).
- The end-to-end latency of route C to the PC.

## Sources

- FuriLabs repositories, read 2026-12-17: `external-displays`, `mutter-furios-screencast-streamer`, `mutter` (commits listed above), `gnome-shell`, `input-redirector`, `widistream`, `widistreamd`. All on github.com/FuriLabs.
- FuriLabs blog, "External Display updates", 2026-11-29: https://furilabs.com/blog/external-display-updates/
- Notebookcheck on the FLH1 Convergence Hub (DL-6950, HDMI outputs), 2026-01-28: https://www.notebookcheck.net/FuriLabs-Convergence-Hub-turns-smartphones-into-PC-replacement-with-8-ports.1214461.0.html
- DisplayLink `evdi` (the kernel module and library are open; the manager is not): https://github.com/DisplayLink/evdi
- revdi, a Rust rewrite of evdi, with work towards an open DL3 stack: https://github.com/FireBurn/revdi
- libdroidmedia's codec API (`droidmediacodec.h`): https://github.com/sailfishos/droidmedia
- GUD, the Generic USB Display (host driver in Linux 5.13, gadget out of tree): https://github.com/notro/gud and https://www.phoronix.com/news/Generic-USB-Display-GUD-5.13
- Phosh docked-mode reports (external displays on the PinePhone and Librem 5): https://forums.puri.sm/t/questions-about-using-phosh-in-docked-mode-with-an-external-monitor/15831
- On the phone (2026-12-17): `/sys/class/typec/port0`, the kernel config, `apt-cache policy` for gnome-shell, mutter, evdi-dkms, wayvnc, gnome-remote-desktop and gnome-network-displays.
