# Patches to Droidian packages

Built on the phone with Droidian's own packaging (`dpkg-buildpackage -b`), version suffix `+stone1`. The `.deb`s, the exact source tarballs and `SHA256SUMS` are on the build drive in `debs-stone/`. The phone's apt pins (`/etc/apt/preferences.d/50-stone-next`) hold these versions. `docs/roadmap-05-hardware.md` item 3 explains why.

| Package | Droidian base | Patch | Upstream |
|---|---|---|---|
| ofono-binder-plugin, libofonobinderpluginext | `droidian/ofono-binder-plugin` `9b9e8bd` (1.1.25) | `ofono-binder-plugin/0001-…` | mer-hybris `2effb9c` (1.1.28): send the initial attach APN only once the SIM is present |
| ofono-binder-plugin-ext-qti | `droidian/ofono-binder-plugin-ext-qti` `599bb59` | `ofono-binder-plugin-ext-qti/0001-…` | UBports `ba005f3d`: tell qcril the telephony UI is ready (one-line conflict in `qti_slot.c` resolved for Droidian's `qti_radio_ext_new(radio->dev, …)`) |
| mobile-power-saver, mobile-power-saver-droidian-phosh, mobile-power-saver-gnome | `droidian/mobile-power-saver` `fea391c` (Release: 0.9.7, the version Droidian ships) | `mobile-power-saver/0001-…` | ours, not upstream yet (still in `droidian` `207b1b6`, 0.9.10): don't change the modem's technology preference when an ofono modem appears unless `radio-power-saving` is on |
| ofono2mm | `droidian/ofono2mm` `0c3d65f` (what Droidian ships) | `ofono2mm/0001-…` | ours, not upstream yet (still in `droidian` `97a792d`): WWAN off/on through NetworkManager left the radio offline |
| droidian-apex-manager | `droidian/droidian-apex-manager` `2cbb39b` (1.0.1, also upstream's latest) | `droidian-apex-manager/0001-…` | ours, not upstream yet: set up APEX loop devices with `LOOP_CONFIGURE` instead of `LOOP_SET_FD` + `LOOP_SET_STATUS64`, which could fail with EAGAIN and leave the boot at a black screen. Built with `DEB_BUILD_OPTIONS=nocheck`: upstream's `tests/test_cli.sh` fails on a device with a live `/apex`, unpatched too |
| pulseaudio, pulseaudio-utils, pulseaudio-module-bluetooth, libpulse0, libpulsedsp, libpulse-mainloop-glib0 | `droidian/pulseaudio` `dc4fdb8` (14.2) | `pulseaudio/0001-…` | upstream b1057f1a (PulseAudio 16, from Jolla): drop an ofono hands-free card only when its own device goes away. Droidian's tree doesn't apply `debian/patches` at build time, so the change goes into the source itself; built with `DEB_BUILD_OPTIONS=nocheck` and a `.tarball-version` (14.2) for `git-version-gen` |

Not yet installed by `rootfs/build.sh`; the stage 1 image still gets Droidian's builds.
