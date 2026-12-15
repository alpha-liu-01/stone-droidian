# Stage 1: the root filesystem image

Stage 1 of the route in `docs/feasibility.md`. Build a Droidian api34 Phosh root filesystem for this phone, as an ext4 image on the host. The stage ends with the image on disk: no flashing, no reboot, the phone is not touched.

Build work lives on the second drive, `/run/media/alpha/YMTC/stone-droidian-build/` (btrfs), not in git. Only recipes, scripts and these notes go into this repository.

## Decisions

- Build with Droidian's own recipes (`droidian-releng/rootfs-templates`, through `droidian-images/droidian`'s `generate_device_recipe.py`), at API level 34 and version `next`. Upstream publishes no api34 image, but the templates only substitute the API level into package names.
- Run debos from the official `godebos/debos` container with its fakemachine backend on `/dev/kvm`. arm64 emulation happens inside fakemachine's VM, so the host's binfmt settings stay as they are. No passwordless sudo is needed: the container runs as uid 1000 with the `kvm` group.
- Upstream first, unmodified, then the stone changes as a separate recipe layer. A failure in the first build is then upstream's, not ours.
- (Added after item 2.) Base on the stable 101 snapshot, not `next`. `next` cannot install Phosh in December 2026. The api34 pieces come from `next` as 18 local .debs, pinned at their exact versions.

## 1. Build environment

Goal: debos can run an arm64 recipe on this x86_64 host without root.

### Planned steps

1. Clone `droidian-images/droidian` (with its submodules `rootfs-templates` and `android-recovery-flashing-template`) to the build directory, and record the commits.
2. Pull `godebos/debos`.
3. Run debos as `--user 1000:1000 --group-add 992 --device /dev/kvm`, with `TMPDIR` on the second drive for fakemachine's scratch disk.

### Implementation notes

2026-12-13. The host has no passwordless sudo, and arm64 is not registered in `binfmt_misc` (only `llvm-21-runtime` and `python3.14`). The user is in the `docker` group, and `/dev/kvm` is `root:kvm` 0660 with an ACL for the user.

- `droidian-images/droidian` at `b1fe26b4da12227094a19b7665b63cfa5e7dd2c0` (2026-06-30). Submodules: `rootfs-templates` `d2212f43e8de78e3b759d94ee427e24268655aee`, `android-recovery-flashing-template` `2e70370d34715040d095e78c8bd6021a524a5b22`, `android-image-flashing-template` `b846fa1fa3ec107e4e8675f8b82ee20bbc23866b`.
- Upstream builds on GitHub's arm64 runners, with `quay.io/droidian/rootfs-builder:next-arm64` and `debos --disable-fakemachine` in a privileged container. That needs native arm64. Here, `godebos/debos:latest` runs instead with fakemachine: `docker run --user 1000:1000 --group-add 992 --device /dev/kvm -e TMPDIR=/scratch`, plus `--cpus=16 --memory=16G --scratchsize=60G`. Files on the build drive stay owned by the user.
- The recipes use only standard debos actions, so nothing from Droidian's builder image is needed.
- `rootfs/build.sh` wraps all of this. The second drive is btrfs, so symlinks, xattrs and permissions work.

### Events

- Cloned the two Droidian repositories to `/run/media/alpha/YMTC/stone-droidian-build/src/`, pulled `godebos/debos`.
- debootstrap of the `rolling` suite ran inside fakemachine without any host change.

**Update (stage 2): package cache.** Each build downloaded about 750 MB from `releases.droidian.org`, and the download is most of a build's time. On 2026-12-13 the server gave 600–700 kB/s at 02:23 and 120–240 kB/s at 07:52, so the same build took 43 min and then 93 min, with the CPU mostly idle. `rootfs/apt-cache.sh` now runs apt-cacher-ng (Ubuntu 24.04's 3.7.4, `rootfs/apt-cache/Dockerfile`) as container `stone-apt-cache`:
- it runs as the user, with its cache in `apt-cache/` on the build drive;
- it is published only on the docker bridge address, `172.17.0.1:3142`, not on the LAN.

`build.sh` starts the cache, passes `http_proxy` to debos, and stops the cache afterwards if it started it. debos hands `http_proxy` to fakemachine, debootstrap and apt. Droidian's `build-configuration.sh` writes `/etc/apt/apt.conf.d/01proxy` in `droidian_base.yaml`, and `polish.yaml` removes it after the stone layer. `build.sh` fails if `01proxy` is still in the image. Every source is plain HTTP, so all of it can be cached. A fetch from inside fakemachine through the cache was checked; a full build through it has not run yet. `STONE_APT_CACHE=0` downloads directly. `sh rootfs/apt-cache.sh status` shows the cache size and traffic.

## 2. Upstream api34 phone root filesystem, unmodified

Goal: find out whether Droidian `next` at api34 installs at all. A community report from December 2026 says `next` was not cleanly installable because of Debian sid package renames.

### Planned steps

1. `DROIDIAN_VERSION=next ./generate_device_recipe.py rootfs arm64 phosh phone 34`.
2. `debos generated/droidian.yaml`. Record the time and any apt failure verbatim.
3. If apt fails on a dependency, record which package. Do not patch upstream's recipe at this item.

### Implementation notes

2026-12-13, `next` = Droidian snapshot `102.devel` (Release date 2026-12-09). Log: `logs/upstream-api34.log` on the build drive. It took 15 min 49 s to the failure.

The api34 base part of the recipe installed cleanly: debootstrap, `droidian-base`, `adaptation-hybris-api34` (31), `android-system-gsi-34` (UBports CI build 460), `setup-gsi.sh`. It pulled `lxc-android` 1:40, `droidian-apex-manager` 1.0.1, `droidian-quirks-api34` 100, and libgbinder 1.1.45.

`droidian-phosh-full` then failed:

```
gnome-control-center:arm64 Depends libaccountsservice0 (>= 23.13.9)
  but none of the choices are installable: [no choices]
```

Debian sid's `accountsservice` 26.27.3-2 renamed the library package to `libaccountsservice1`. Droidian's own `gnome-control-center` 1:50.1 (built 2026-05-27, version suffix `next.gnome.50`) was not rebuilt and still depends on `libaccountsservice0`. That matches the community report: `next` cannot install Phosh in December 2026. It is an upstream archive problem, not one of this port.

What the two snapshots hold (`releases.droidian.org/snapshots/{current,next}`):

| Package | current (101, 2026-10-22) | next (102.devel, 2026-12-09) |
|---|---|---|
| `adaptation-hybris-api34*`, `droidian-quirks-api34`, `android-system-gsi-34` | absent | 31 / 100 / 14.0.0+r47 build 460 |
| `lxc-android` | 1:39 (2025-09) | 1:40 (2026-08-17, APEX support) |
| `droidian-apex-manager` | absent | 1.0.1 |
| libgbinder / libgbinder-radio | 1.1.33 / 1.5.5 | 1.1.45 / 1.6.1 |
| ofono / ofono-binder-plugin | 1.29+git11 / 1.1.15 | 1.29+git13 / 1.1.25 |
| `ofono-binder-plugin-ext-qti` | absent | 0.0.0+git20260513 |
| `python3-gbinder` | 1.1.2 (2025-02) | 1.1.2 (2026-08) |
| `gnome-control-center` | 1:48.2, installable | 1:50.1, not installable |
| phosh | 0.49 | 0.55 |

The gbinder group (libgbinder, libgbinder-radio, ofono, ofono-binder-plugin and its QTI extension) is the `upgrade-gbinder` branch that the feasibility research found unmerged. By the 102.devel snapshot it is in `next`. python3-gbinder is in both archives; `docs/feasibility.md` was wrong to say Droidian does not ship it (the 101 image just does not install it).

**Decision:** build on the stable 101 snapshot. Install the 18 packages listed in `rootfs/next-debs.txt` from `next` as local .debs, right after the base and before the rest of upstream's recipe. They are the api34 adaptation, `lxc-android` 1:40 with `droidian-apex-manager`, and the gbinder group. Their dependencies are all satisfiable from 101 (libc6 2.43, glib 2.84, python3 3.13.5). Both snapshots carry the same Origin, Label and Suite, and Droidian's sources go through its own `droidian+http` transport, so a pinned second apt source cannot tell them apart. That is why the packages are local .debs rather than a second source. Versions above 101's mean a later `apt upgrade` keeps them until 101 or 102 ships newer ones. `rootfs/fetch-debs.py` checks each .deb against the snapshot's SHA256 and writes `rootfs/next-debs.lock`.

### Events

- Ran upstream's api34 phone recipe unmodified. The base and api34 parts installed; `droidian-phosh-full` failed on `libaccountsservice0`.
- Compared the `current` and `next` package indexes.
- Fetched the 18 `next` packages and checked them against the snapshot's SHA256.

## 3. Read the result against what this phone needs

Goal: before changing anything, know what upstream api34 already brings.

### Planned steps

1. From the dpkg database, record the versions of `android-system-gsi-34`, `droidian-quirks-api34`, `adaptation-hybris-api34*`, `lxc-android`, `droidian-apex-manager`, libhybris, libgbinder, ofono-binder-plugin, bluebinder, phoc, wlroots, sensorfw, and openssh-server.
2. Read the Halium build number of the bundled `android-rootfs.img`. The phone runs UBports CI build 586; upstream packages build 460.
3. Re-check the eight root filesystem problems from the first attempt (`docs/feasibility.md`, "Why the first attempt failed") against this image. Some may be fixed upstream by now.

### Implementation notes

Read from the `next` .debs on the host (`dpkg-deb -x`), before the stone build.

- `droidian-quirks-api34`: `/etc/gbinder.d/14-android-u.conf` (`ApiLevel=34`); `/etc/profile.d/zz-hybris-ld.sh` with `HYBRIS_LD_LIBRARY_PATH=/system/lib64:/apex/com.android.vndk.v34/lib64:/vendor/lib64/hw`; and in the vendor overlay `vndservicemanager.rc` (`LD_PRELOAD` of `libselinux_stubs.so`), `libselinux_stubs.so` and `init.time_daemon_disabled.rc`.
- `lxc-android` 1:40: `mount-android.sh` now mounts a tmpfs on `/apex` and runs `droidian-apex mount --all`. It still maps `super` with `parse-android-dynparts`.

The first attempt's eight problems, against these packages:

| # | Problem | At api34 | Fix |
|---|---|---|---|
| 1 | `parse-android-dynparts` reads metadata slot 0 | unchanged (same package version, 2024-01) | `rootfs-fixes.sh` diverts it to `/usr/lib/stone/parse-android-dynparts`: stone-ut's liblp parser, reading the booted slot from bootconfig or the command line and printing dmsetup's concise table as `dynpart-<name>`. Tested on the host against a fake two-slot `super` (slot 0 holds `_a`, slot 1 holds `_b` plus a `-cow`): `_b` gives `dynpart-vendor_b,,,ro,0 200 linear … 2048,200 10 zero;dynpart-odm_b,…`, and `_a` gives the slot 0 set. |
| 1b | `find_partition_path` looks only under `/dev/disk/by-*`, so the vendor fstab's logical `odm` is never mounted | new finding | `61-stone-dynparts.rules`: udev adds `/dev/disk/by-name/<name>` for each `dynpart-<name>`. dmsetup waits for udev, so the link exists before `mount`. Untested on the phone. |
| 2 | `/android/*` directories missing | still created by nothing | `rootfs-fixes.sh` creates them, plus `/apex`, `/odm`, `/vendor_dlkm`, `/mnt/vendor/persist` |
| 3 | `lxc.arch = armhf` | unchanged | line removed, as in UT's working config. The config is not a conffile, so it is diverted to `config.droidian` and an upgrade cannot overwrite the change. |
| 4 | `/android/data` missing | unchanged | created. With the root filesystem on userdata itself, it is persistent. |
| 5 | No `vndbinder` in the container `/dev` | config unchanged (binderfs entry only) | Not changed: UT runs the same Halium 14 image with the same binderfs entry, and its init makes the nodes. Check at stage 4. |
| 6 | Volatile journald | — | `99-stone-persistent.conf` |
| 7 | phosh only pulled in by the hwcomposer unit | unchanged | Not changed: it matters only with hwcomposer masked |
| 8 | Root filesystem full | — | image written 1 GiB larger than its contents; grown at stage 3 |

**Update (stage 2).** Fixes 2 and 4 matter less than they seemed. The stage 2 init binds the Halium image over `/android`, as Droidian's initramfs does, so the `/android/*` directories made here are hidden under it. Android's `/data` is `/userdata/android-data`, bound by the init. Fix 8: the init itself grows the filesystem on boot with `resize2fs`, so stage 3 doesn't need to. See `roadmap-02-boot.md` item 1.

### Events

- Unpacked `lxc-android`, `droidian-quirks-api34` and `droidian-quirks-device` from `next` and read them.
- Wrote `rootfs/rootfs-fixes.sh` and the dynparts wrapper, and tested the wrapper on a fake `super`.

## 4. The stone layer

Goal: a recipe in this repository (`rootfs/`) that runs after upstream's and makes the image fit this phone's boot path and debugging needs.

### Planned steps

1. The Halium image: use the one UT runs on this phone (UBports CI halium-14.0 build 594, internal build number 586) in place of build 460. Divert the package's file with `dpkg-divert`, so apt cannot put build 460 back.
2. libgbinder: `aidl3` protocol and service manager on `/dev/binder` and `/dev/vndbinder`, `hidl` on `/dev/hwbinder`.
3. Root filesystem fixes from item 3 that are still needed.
4. Persistent journald.
5. SSH over USB: openssh-server with keys made on the host, plus a configfs NCM gadget at 10.15.19.82, as on the first attempt. Key login only.
6. Nothing from `carryover/` yet: that is stage 5.

### Implementation notes

Files: `rootfs/stone.yaml` (recipe), `rootfs/setup-stone.sh`, `rootfs/rootfs-fixes.sh`, `rootfs/mkimage.sh`, `rootfs/overlay/`, `rootfs/next-debs.txt` + `fetch-debs.py` + `next-debs.lock`, and `rootfs/build.sh` to drive them. `build.sh` copies them into the Droidian checkout as `stone/`, so upstream's recipes and scripts resolve as `../rootfs-templates/…`.

`stone.yaml` follows upstream's `droidian_phosh.yaml` and `droidian_gsi_base.yaml` in the same order, with upstream's scripts. The differences:
- `droidian_version: current`;
- the `next` .debs and their pin file installed right after `droidian_base.yaml`;
- `adaptation-hybris-api34-phone-dual-sim` added to the phone packages (this phone is DSDS);
- no devtools bundle;
- no `android-system-gsi-34`;
- `adaptation-android-generic` through upstream's `recipes/adaptation.yaml` directly, not the generated `product.yaml`, which would build a devtools sideload zip for non-`next` versions.

1. **Halium image.** stone-ut's copy of the UBports image (SHA256 `12d1606e…`). `android-system-gsi-34` is not installed, so no package owns `/var/lib/lxc/android/android-rootfs.img` and no diversion is needed; `setup-stone.sh` diverts only if a package ever claims the path. The 124 MB GSI package is not downloaded into the image at all.
2. **libgbinder.** `/etc/gbinder.d/90-stone-aidl3.conf`: `aidl3` protocol and service manager on `/dev/binder` and `/dev/vndbinder`, after `droidian-quirks-api34`'s `14-android-u.conf` (`ApiLevel=34`). With libgbinder 1.1.45 the API 34 preset may already be `aidl3`; the explicit entries do not depend on that. This makes `aidl3` global, where UT kept it to sensorfwd. UT noted that a global setting lets audiosystem-passthrough register `media.audio_flinger`, which camera_service then talks to; UT left that untested. Watch the camera at stage 5.
3. **Root filesystem fixes:** item 3.
4. **journald:** `Storage=persistent`, `SystemMaxUse=200M`.
5. **SSH over USB.**
   - openssh-server 1:10.0p1-7 from the archive. `sshd_config.d/10-stone.conf`: keys only, root by key only.
   - Host keys (ed25519, rsa) are made on the computer in `secrets/overlay/` on the build drive, never in git. ed25519 fingerprint `SHA256:oGf1muuOpt5o5jcsNxyEmNJeATTbvkHG4BWnpja3veg`. `build.sh` writes `secrets/known_hosts`, and `tools/phone` uses it.
   - `~/.ssh/id_ed25519.pub` is authorised for root and `droidian` (uid 32011).
   - `stone-usbnet.service` + `/usr/lib/stone/usbnet.sh`: a configfs NCM gadget `stone` (1d6b:0104) on `4e00000.dwc3`. It waits up to 30 s for the controller and skips `dummy_udc`. Host MAC is `02:00:5e:10:15:19`, which the computer's `stone-usb` NetworkManager profile matches. The phone side is NetworkManager profile `stone-usb` on `usb0`: `10.15.19.82/24`, no default route, IPv6 off.
   - The vendor's `init.qcom.usb.rc` is emptied through `/usr/lib/droid-vendor-overlay`, as UT does, so Android's init does not build its own `g1` gadget and take the controller.
   - Droidian's `mtp-configfs@rndis.service` is enabled in `graphical.target`, but it exits at once on this image: `/usr/lib/droidian/device/mtp-supported` does not exist. So it does not touch the gadget. It would use the same 10.15.19.82 if it ever ran.
   - **Update (stage 3):** the NetworkManager profile and the fixed MACs above didn't work on the phone. NetworkManager leaves gadget interfaces unmanaged, and kernel #21 refuses `host_addr`/`dev_addr`. `usbnet.sh` now sets the address itself, and `tools/phone` finds the interface by its USB strings. See `roadmap-03-flash.md` item 2.
6. **No `carryover/` files.** That is stage 5.
7. **Update (stage 2): no automatic boot flashing.** `/etc/flash-bootimage/99-stone-no-flash` sets `FLASH_BOOTIMAGE=no`. Droidian's own guard (`01prevent-flashing`) is removed by `polish.yaml`; see `roadmap-02-boot.md` item 5. It is in the overlay, so it reaches the image at the next build, not in `27ecd3b7…`.

### Events

- First stone build (2026-12-13 02:02–02:22): the 18 `next` packages installed on the 101 base. Then `droidian-phosh-full` failed with `Packages were downgraded and -y was used without --allow-downgrades`: apt wanted 101's `droidian-quirks-device` 99 over the installed `next` 100. The two differ only in their docs, and nothing depends on an exact version. The cause is Droidian's `/etc/apt/preferences.d/10-droidian`, which pins `o=Droidian` at 1002. Above 1000 apt downgrades, and an installed version that is in no archive gets only 100. A later `apt full-upgrade` would therefore have downgraded every `next` package, `lxc-android` and libgbinder included. Fix: `build.sh` writes `/etc/apt/preferences.d/50-stone-next` from `next-debs.lock`, one `Pin: version <exact>` at 1003 per package, installed before the .debs. The cost is that newer versions from Droidian's archive are not taken for these 18 packages until the pin file changes.
- Second stone build (2026-12-13 02:23–03:06, 43 min, log `logs/stone-api34-20261213-0223.log`) with the pin file: no apt or dpkg errors. `setup-stone.sh` and `rootfs-fixes.sh` logged each step.

## 5. The image

Goal: an ext4 image that stage 3 can flash to userdata and grow with `resize2fs`.

### Planned steps

1. Write `rootfs.img` (ext4, label `userdata`) instead of upstream's recovery zip.
2. Check it with `debugfs`: `/sbin/init`, the Halium image and its diversion, the gbinder config, the ssh key, the gadget unit.
3. Record the size and SHA256. Do not flash.

### Implementation notes

`/run/media/alpha/YMTC/stone-droidian-build/out/stone-droidian-rootfs.img`, 5070913536 bytes (4836 MiB), SHA256 `a9079d4d0bc97b47b4532f9719336759c68a1c78fe581c36db5b6452bf73c961`. Not flashed.

- ext4, label `userdata`. Features: `has_journal ext_attr resize_inode dir_index filetype extent flex_bg sparse_super large_file huge_file dir_nlink extra_isize`; no `metadata_csum`, `64bit` or `orphan_file`, as upstream's `genzip.sh` does. 1238016 blocks of 4 KiB, 224045 free (about 875 MiB); 310080 inodes, 228133 free. `e2fsck -fn` clean.
- Written by `mkimage.sh` inside fakemachine: `mkfs.ext4`, loop mount, `rsync -aHAX`, as upstream does for its zip.
- Checked with `debugfs` on the host:
  - `/sbin/init` → `../lib/systemd/systemd`;
  - `/var/lib/lxc/android/android-rootfs.img` is 453488640 bytes, mode 0644;
  - `/var/lib/dpkg/diversions` lists `parse-android-dynparts` and `/var/lib/lxc/android/config`;
  - the container config has no `lxc.arch`;
  - `/etc/gbinder.d` has `14-android-u.conf` and `90-stone-aidl3.conf`;
  - `/etc/apt/preferences.d/50-stone-next` is present;
  - the vendor overlay has `libselinux_stubs.so`, `vndservicemanager.rc`, `init.time_daemon_disabled.rc` and the emptied `hw/init.qcom.usb.rc`;
  - `ssh.service`, `stone-usbnet.service` and `lxc@android.service` are in `multi-user.target.wants`;
  - `phosh.service` and `android-service@hwcomposer.service` are in `graphical.target.wants`;
  - the host key, the NetworkManager profile and root's `authorized_keys` are root-owned 0600, and `droidian`'s `authorized_keys` is 32011, 0600.
- apt pins checked with the host's `apt-cache policy`, run against the image's `/etc/apt` and dpkg status. Every `next` package shows its installed version at priority 1003 as the candidate. The host's apt cannot read Droidian's `droidian+http` sources, so archive versions do not appear here; Droidian's own pin puts them at 1002.
- The build record is `/usr/share/stone/build-info.txt` in the image. Droidian 101 (2026-10-23), with phosh 0.49, phoc 0.47 and libwlroots12a 0.17.4 from 101. libhybris 0.0.5.53 (2025-12-14) from 101: the `next` libhybris is a `lindroid.drm` branch build and was left out.

Not checked here, because it needs the phone: whether any of this boots. That is stages 2 to 4.

### Events

- Image written, checked with `debugfs`, `dumpe2fs` and the host's `apt-cache policy`, moved to `out/` and checksummed. The phone was not touched.

**Update (stage 2): rebuilt with e2fsprogs.** Droidian keeps e2fsprogs in its initramfs, not in the root filesystem, and the stage 2 init needs `dumpe2fs` and `resize2fs` from the root filesystem. `setup-stone.sh` now installs `e2fsprogs` (1.47.2-3+b3) and lists it in the build record. Rebuilt 2026-12-13 07:52–09:24 (log `logs/stone-api34-20261213-0752.log`, no new errors):
- `out/stone-droidian-rootfs.img`, 5073010688 bytes (4838 MiB), SHA256 `27ecd3b7b5dfd40c27843a9a21081fcac3d2a65efad078252e7b1b3847df05ec`;
- 1238528 blocks, 223964 free; 310080 inodes, 228032 free; `e2fsck -fn` clean;
- `/usr/sbin/resize2fs`, `dumpe2fs` and `e2fsck` present.

The same ssh host keys were used. The earlier image is kept as `out/stone-droidian-rootfs-a9079d4d.img`. Not flashed.

**Update (stage 5, 2026-12-15): stone's own builds in the image.** The packages patched and built in stage 5 (`rootfs/patches/README.md`, versions `+stone`) are now part of the build: `rootfs/stone-debs.lock` (30 binary packages: modem, APEX, mobile-power-saver, PulseAudio, sensorfw, camera and gst-droid, fpd-unlock, mtp-server, wlroots, phoc, Xwayland, the refresh-rate tile, Turnip). `build.sh` checks each against its SHA256 and copies it from `debs-stone/`. `stone.yaml` installs them after `droidian-extras`, as local .debs like the `next` packages. Until that step, `50-stone-next` holds only the `next` pins, so Droidian's downgrading 1002 pin (item 4's first build) cannot move them in between; the step then installs the final pin file, with the four `next` packages that a +stone build replaces pinned to the +stone versions instead. The pins were compared with the ones on the phone: the same versions, plus a pin for the refresh-rate tile, which the phone does not have and which changes nothing (no archive has the package). `build-info.txt` lists every +stone package.

Built 2026-12-15 (00:29-00:55, log `logs/stone-api34-20261215-0029.log`): the new step reported "28 upgraded, 2 newly installed, 0 to remove" (the new ones: Turnip and the refresh-rate tile). The image's final dpkg status has all 30 at the locked versions, so the later apt steps (the adaptation, `setup-stone.sh`, polish) moved none of them; `50-stone-next` has 44 pins. `out/stone-droidian-rootfs.img`, 5088739328 bytes, SHA256 `9ff9e4168f9edfd20dd7a218b3317dbb4370bc10c68cabbc5d705552897e72d7`. The previous image is kept as `out/stone-droidian-rootfs-27ecd3b7.img`. Not flashed.
