# Stage 7: the addons

Goal: stone gets its graphics stack, Android apps and external desktop from the three addons any Droidian phone can install, as spacewar-droidian (Nothing Phone (1)) does. Those addons started as this port's own packages and were made generic while bringing them to the Nothing Phone.

## Decisions

- **The maintainer asked (2026-12-21):** test the addons on stone, then move stone to the same base + addons layout as spacewar-droidian.
- Same layout as spacewar: the image installs each addon's packages as local `.deb`s, checked against a lock in `rootfs/` and pinned at 1005, above Droidian's 1002 and stone's own builds at 1003. The image has no addon apt sources.
- This repository keeps what is stone's own: the device's builds of Droidian packages (modem, power, audio, Bluetooth, sensors, camera, fingerprint, MTP, the APEX manager), the overlay, the boot image and the kernel. It also keeps the Android image build (`tools/waydroid`, `rootfs/packages/andromeda-images-stone`), whose package the Android addon takes from the andromeda releases.

## 1. What moved where

| From stone | To | Notes |
|---|---|---|
| libwlroots12a, phoc, phosh (+siblings), xwayland, mesa-vulkan-turnip-kgsl, phosh-stone-refresh-rate-quick-setting | [droidian-graphics-addon](https://github.com/alpha-liu-01/droidian-graphics-addon): the same patches, `+gfxN`; the tile as `phosh-refresh-rate-quick-setting` (plugin `droidian-refresh-rate-quick-setting`) | |
| overlay: `stone-gpu-governor`, `phosh.service.d/20-stone-nice.conf`, `display-mode.py`, `zink-run`; andromeda-config-stone's `60-stone-extra-free-kbytes.conf` | `droidian-graphics-config`: the GPU governor, the nice limit, the refresh-rate helper and the saved rate set before phosh, `zink-run`, the free-memory reserve computed from the display size (30375 kB here, against stone's fixed 28590) | the GPU's `devfreq-blacklist` now comes from the addon's override, so stone's no longer sets that key |
| andromeda, andromedafs, python3-gbinder, gnome-control-center, store-provider, gnome-software-plugin-android, phosh-android-quick-setting | [droidian-android-addon](https://github.com/alpha-liu-01/droidian-android-addon) | andromeda `+andr1` stacks the generated overlay under any device package's |
| andromeda-config-stone | the addon's `andromeda-autoconfig` (reads the vendor at each start) and `andromeda-vndk-compat-34` (Android 14's `libstagefright_bufferqueue_helper`) | |
| overlay: `stone-camera-provider-refresh`, its composer drop-in | `droidian-android-config` (`droidian-android-camera-refresh.service`) | |
| mutter, gnome-shell, stone-desktop, stone-desktop-apps, phosh-stone-desktop-quick-setting, chromium-stone | [PocketDesk](https://github.com/alpha-liu-01/pocketdesk)'s phone side: `pocketdesk-phone`, `pocketdesk-desktop-apps`, `phosh-pocketdesk-quick-setting`, `chromium-droidmedia` (`+pdN`) | `pocketdesk-phone` reads stone-desktop's settings file (`~/.config/stone/desktop`) |

`rootfs/stone-debs.lock` went from 58 packages to 29. The sources of the moved packages and their patches were removed from `rootfs/packages/` and `rootfs/patches/`; this repository's history has them up to `e1312dc`.

Not moved: the BFQ switch to `mq-deadline` stays in `boot/vendor-fixups.py`, and the addon's host fix does the same again. The vendor overlay's `ueventd.rc` (the Bluetooth UART rule, also from the boot image) is stone's own: the addon leaves such a file alone. For `/dev/goodix_fp` and `/dev/lirc0`, nodes the vendor's init gives an owner, it writes host udev rules instead.

## 2. The phone, moved in place

**Simulated first** without root: apt with its own lists and the three repositories copied to the phone, `~/addon-repos`. The result: 15 downgrades, because `+gfx1` and `+pd` sort below `+stone5`, 12 new packages, and 9 removals. The removals were stone's external desktop, `andromeda-config-stone` and four debug-symbol packages from the phoc crash hunt. Each addon's own installer stops at any removal, so one script did the move, `migrate.sh`:
- the three repositories as apt sources pinned at 1005, as their installers set them;
- the meta-packages, `andromeda-vndk-compat-34` and the addon builds of every installed package, with the removals named;
- the overlay files the addons now carry, moved to `/var/backups/stone-pre-addons`;
- `devfreq-blacklist` taken out of stone's power-saver override.

The maintainer ran it, then rebooted.

**Regressions found:**
- **The refresh-rate tile was gone.** The user's own `sm.puri.phosh.plugins quick-settings` list still named `stone-refresh-rate-quick-setting` and `stone-desktop-quick-setting`. Phosh shows only the plugins named there, and a user's list wins over every schema override. Set to Droidian's three tiles plus `droidian-refresh-rate-quick-setting`, `android-quick-setting` and `pocketdesk-quick-setting`. A fresh image has no user list, so the addons' overrides and the tiles' own enable services apply there.
- **"Stuck at 60 Hz" (the maintainer).** The composer was at config #0, 120 Hz, but frames came unevenly. A GTK window drew 78 fps with `gl` (median 14.8 ms) and 101 with `cairo`, against about 90 and 115 before. phoc's log had 1128 lines "measured vsync period" in 7 minutes, flipping between 6.9 and 8.1 ms. See item 3.

**Checked after the reboot:**
- `droidian-graphics-check`: all OK. `mod_percent` 200; mobile-power-saver leaves the GPU alone; phosh may raise threads to nice -20; `extra_free_kbytes` 30375.
- The scheduler is `mq-deadline`. `/dev/ttyHS0` is bluetooth:net_bt. After Android had run, `goodix_fp` is system:system and `lirc0` system:video, both 0666, so the fingerprint daemon and the IR tool still open them.
- **The maintainer: all tests passed:** Android apps, the camera, the external desktop with PocketDesk.

## 3. The vsync estimate (droidian-graphics-addon, wlroots +gfx2, +gfx3)

The addon's wlroots carries spacewar's patch `0006`, "schedule frames by the measured vsync period". The Nothing Phone boots its composer at 60 Hz, and a switch from outside (`IDisplayConfig`) left phoc pacing at the rate it read at start. The patch measures the period from the composer's vsync timestamps: the shortest interval that 4 of the last 16 matched within 5 %.

**On stone the timestamps jitter.** The kernel's own `vsync_event` (`/sys/class/drm/sde-crtc-0`) shows the same over 10 s: 1197 intervals, median 8.352 ms, but often a pair like 6.86 + 9.72 or 7.02 + 9.75 ms, two periods with one vsync stamped about 1.4 ms early or late. Groups of 6.9 ms then kept winning "the shortest that four match". Each flip moved phoc's frame schedule and told clients a new refresh rate (`wl_output` mode, presentation feedback).

**+gfx2:** the mean of the last 64 intervals within 30 % of their median, once 16 are known; changed only when it differs by more than 5 %. Neighbouring early and late stamps cancel in the mean, and a skipped callback (an interval twice as long) falls outside the 30 %. Tried first in Python, then in the patch's own C in a test harness, on the recorded intervals:

| Window | Changes over 1197 intervals | Range of the estimate |
|---|---|---|
| 16 (shortest of 4, the old rule) | 45 | 6.9–8.3 ms |
| 16 (mean near the median) | 3 | 8.05–8.64 ms |
| 32 | 1 | 8.20–8.49 ms |
| 64 | 1 | 8.28–8.42 ms |

A simulated switch from 60 to 120 Hz, with skipped callbacks, is followed after about 35 intervals (0.3 s).

On the phone, after the tile's switch to 60 Hz and back, it stayed at 8.66 ms (115 Hz): the window that spanned the switch left it 3.7 % off, under the 5 %. **+gfx3** also takes a change of more than 2 % once a whole window has come since the last one. From 8.66 ms the harness went to 8.37 ms after 64 intervals; on steady data, still one change.

**On the Nothing Phone** (+gfx3, 2026-12-21): one estimate at start, 8.361 ms. Then 90, 60 and 120 Hz through `display-mode.py`, with the test window (`cairo`) each time:

| Rate | Test window | Median interval | phoc's estimate |
|---|---|---|---|
| 90 Hz | 89.9 fps | 11.12 ms | 10.99 ms |
| 60 Hz | 59.9 fps | 16.68 ms | 16.69 ms |
| 120 Hz | 119.9 fps | 8.34 ms | 8.34 ms |

The switch from 120 to 90 Hz went through four intermediate estimates in the same second (8.83 to 10.99 ms), while the window held both rates. That is harmless, and was left.

**On stone (+gfx3, 2026-12-21):** phoc measured 8.354 ms once at its start (15:27:09) and kept it. The composer is at #0, 120 Hz. The test window, 6 s per renderer:

| Renderer | Before the addons (+stone5) | +gfx1 | +gfx3 |
|---|---|---|---|
| `gl` | about 90 fps | 78 fps (median 14.76 ms) | 119.5 fps (median 8.33 ms, p90 8.46) |
| `ngl` | 107 | not measured | 119.2 (8.33, 8.46) |
| `cairo` | 115 | 101 (8.39) | 119.5 (8.33, 8.47) |

The figures before the addons are from `docs/roadmap-05-hardware.md` (the present-fence fix). Why `gl` and `ngl` now reach the panel's rate, where they didn't with stone's own wlroots, was not looked into.

## 4. The repository

- `rootfs/graphics-addon-debs.lock`, `android-addon-debs.lock` and `pocketdesk-debs.lock` are new. They are each addon's lock without the -dev and similar packages. The Android one carries `andromeda-vndk-compat-34` and not `-30`.
- `rootfs/build.sh` checks and copies the addons' packages (`ADDON_REPO`, `ANDROID_ADDON_REPO`, `POCKETDESK_REPO`) with stone's own. It writes the final pin file: the next pins except the packages a stone or addon build replaces (now also `python3-gbinder`), stone's at 1003, the addons' at 1005.
- `setup-stone.sh` no longer enables `stone-gpu-governor`. `build-info.txt` lists the addons' packages too.
- `tools/android-release.sh` now releases only the image package (`andromeda-images`) and its source. Andromeda and the rest ship with droidian-android-addon.
- README, the install guide (PocketDesk's settings), NOTICE and `rootfs/patches/README.md` are updated.

## Still to do

- Commit droidian-graphics-addon (patch 0006, wlroots +gfx3, its lock), and move spacewar-droidian's `rootfs/graphics-addon-debs.lock` to +gfx3.
- A root filesystem built from the new locks, and checked as the release images are.
- The phone's apt sources point at `~/addon-repos` (the test copies). Keep them for updates, or take them out.
