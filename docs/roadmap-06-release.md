# Stage 6: the first release

Goal: other people can install the port from a GitHub release, and get the sources the images are built from.

## Decisions

- **The maintainer asked (2026-12-17)** for a first release, a README for it and an installation guide.
- Distribution follows stone-ut's: GitHub releases of this repository, with the images, checksums and licence texts; the install guide in `docs/install.md`.

## 1. A release image with nothing personal in it

**What was there:** the image `sh rootfs/build.sh` makes is for the maintainer's own phone. It carries:
- ssh host keys made once on the build drive (`$W/secrets/overlay`), so `tools/phone` knows the phone's key before its first boot;
- the computer's public key as `authorized_keys` for root and `droidian`;
- a fixed machine ID: `/etc/machine-id` and `/var/lib/dbus/machine-id`, a regular file with the same ID, both from the build. NetworkManager derives DHCP and IPv6 identifiers from it, and the journal names its directory after it. Every phone flashed from one image would share them.

Nothing else per-install was found in the built image: no random seed, no NetworkManager `secret_key`, no Bluetooth state, an empty `/var/log/journal`.

**Fix: `sh rootfs/build.sh release`** writes `out/stone-droidian-rootfs-release.img`.
- `build.sh` gives debos an empty secrets overlay, and makes or uses no keys.
- `setup-stone.sh` sees no `authorized_keys` and treats the build as a release:
  - it removes the host keys openssh-server's postinst made in the chroot;
  - it empties `/etc/machine-id`, and links `/var/lib/dbus/machine-id` to it. With an empty file, systemd writes a new ID on the first boot. It doesn't apply the "first boot" unit presets, which only a missing file or `uninitialized` would trigger;
  - `build-info.txt` says "release build".
- `stone-ssh-hostkeys.service` (new, in `ssh.service`'s wants) runs `ssh-keygen -A` before sshd when `/etc/ssh/ssh_host_ed25519_key` is missing. On a personal build it does nothing.
- `build.sh` checks the result with `debugfs`: no `ssh_host_*` or `authorized_keys` in `/etc/ssh`, `/root/.ssh` and `/home/droidian/.ssh`, and an empty machine ID. `tools/release.sh` checks the same again.
- sshd stays key-only (`sshd_config.d/10-stone.conf`), so a release phone accepts no ssh login until its owner adds a key. The install guide says how.
- The default user is Droidian's own: `droidian`, password `1234`. The install guide says to change it.

**Built (2026-12-17, 10:40–11:08):** `out/stone-droidian-rootfs-release.img`, 6585057280 bytes, SHA256 `a27f7b2f1aa96b73d0c9c2d2430d0a44e1db980e4c96235e92138524658ea651`.
- `build-info.txt`: "built 2026-12-17T16:08Z, release build", Droidian 101.
- No `ssh_host_*` files, no `authorized_keys`, an empty `/etc/machine-id`, `/var/lib/dbus/machine-id` a link to it, and `stone-ssh-hostkeys.service` in `ssh.service.wants`.
- All 48 packages of `rootfs/stone-debs.lock` are installed at their locked versions, with no `__pycache__` in the overlay paths.
- (`build.sh` reported a syntax error after it had finished: the script was edited while it ran, and `sh` reads a script as it goes. The image and its checks were complete by then.)

## 2. The boot image for new installs

`sh boot/build.sh` from the committed sources gives `boot-droidian.img` `49ae03625984476f25aa90d79679491b7f19969f2e540a3ec505bc4e7f4edd9b`. The phone ran `5c92db07…` (item 16 of `roadmap-05-hardware.md`). Kernel `#23` is the same in both. The ramdisks differ only in `stone-vendor-fixups.py`, which has the two vendor fixes from the Android work (`docs/android-apps.md`):
- the UFS LUNs on `mq-deadline` instead of BFQ;
- a `ueventd.rc` rule for `/dev/ttyHS0`.

The phone had both by hand in `/usr/lib/droid-vendor-overlay`; a new install gets them only from this boot image.

**Test (2026-12-17):**
- Written to `boot_b` from the running system and read back. The old image is kept on the phone as `/root/boot_b-5c92db07.img`.
- The two hand-made overlay files were moved to `/root/vendor-overlay-before/` first, so the new init had to write them.
- After the reboot, `vendor-fixups.txt` lists four edited files: `camxoverridesettings.txt`, `build.prop`, `init.qti.kernel.rc` and `ueventd.rc`. The two new ones are byte-identical to the hand-made copies.
- Every UFS LUN is on `mq-deadline`, `/dev/ttyHS0` is `bluetooth:net_bt`, no unit failed, and phosh, bluebinder and `lxc@android` are active.

## 3. The kernel's source

The boot image's kernel `#23` is stone-ut's `#21` (crDroid `42e99ef7` plus `kernel/patches/0001`–`0015`) plus `0016`. The public fork [alpha-liu-01/android_kernel_xiaomi_sm6375](https://github.com/alpha-liu-01/android_kernel_xiaomi_sm6375) has `#21`'s source: branch `stone-ut`, ending in the Halium config fragment.

**Prepared locally** in stone-ut's kernel checkout (`third_party/android_kernel_xiaomi_sm6375`):
- branch `stone-droidian`: `stone-ut` plus one commit, `0016` applied with `git am`. Author and committer are `alpha-liu-01` with the noreply address, at the patch's date.
- Its tree without the fragment file is identical to the tree `#23` was built from (`kernel22/src` with its uncommitted patches): both are `8f9032e1…`.
- Tags `boot-5c92db07` and `boot-49ae0362`: both images carry this kernel, and stone-ut's scheme names a tag after the boot image.

**Not pushed yet:** pushing the branch and tags publishes them (the maintainer's call).

## 4. The release script

`bash tools/release.sh TAG [--local]` gathers into `$W/release/stone-droidian-TAG`:
- `boot-droidian.img`;
- `stone-droidian-rootfs-TAG.img.xz`. If it is 2 GiB or more (GitHub's limit for an asset), it is split into `.xz.001`, `.xz.002` …, which 7-Zip opens as one archive;
- `GPL-2.0.txt` and `GPL-3.0.txt`;
- `SHA256SUMS`, which also lists the unpacked image, for checking before flashing;
- `notes.md`, the release notes: the files, the default password, and the sources (the kernel fork's tag, this repository at the tag, Andromeda's releases with their source archive, and Droidian's and Debian's archives for unchanged packages).

Before uploading, it checks:
- the images against their `.sha256` files;
- that the root filesystem is a release build;
- a clean working tree, with HEAD at `origin/main`, because the release's tag goes on `main`.

It then creates a draft release, as `tools/android-release.sh` does.

**Dry run** (`bash tools/release.sh dryrun --local`, 2026-12-17):
- xz took 61 s on 16 cores. The image compresses to 1893299928 bytes, 1.76 GiB, so it ships as one file.
- `SHA256SUMS` checked, and the `.xz` unpacks to `a27f7b2f…`.
- The notes link the kernel tag `boot-49ae0362`.
- The dry run's files were deleted afterwards.

## 5. README and install guide

- `README.md` now describes the port: its status, known issues, variants, install, build and layout. It replaces the stage-1 "nothing has booted" text.
- `docs/install.md` (new), after stone-ut's:
  1. crDroid 14 v10.11;
  2. unpack and check the image;
  3. `fastboot flash userdata` and `boot` to the current slot;
  4. the first boot (the filesystem grows by itself, the password), Android apps, USB (MTP and ssh), updating, recovery, going back to Android.

## 6. The repository

- **Personal data** (tracked files, 2026-12-17):
  - The phone's Bluetooth address in `roadmap-05-hardware.md` item 7 was removed. It is still in the history, in commit `95dcd67`.
  - No IMEI, IMSI, phone number, serial or location was found.
  - The e-mail addresses in the tree are the patch authors' (upstream patches).
  - All 27 commits are by `alpha-liu-01` with the noreply address.
  - The build drive's paths (`/run/media/…`, `/home/…`) appear as defaults in scripts and in the log, as in stone-ut.
- **Build leftovers:** four `__pycache__/*.pyc` files were tracked, two of them inside `rootfs/overlay`, so they went into the image. They are removed, and `.gitignore` keeps them out.
- **The repository is private.** A release on a private repository can only be downloaded by people with access, so the repository has to be made public first. stone-ut rewrote its history to drop such details before going public; here only the Bluetooth address would need it.

## 7. A fresh install of the release image

The phone has run images built before Andromeda, updated in place. The release image is the first one built with everything in it, and it has never booted from a fresh flash: the first-boot steps (filesystem growth, host keys, machine ID, `andromeda-init.service`) have only run one at a time. Testing it means flashing `userdata`, which erases the maintainer's phone.

## Events

- 2026-12-17: items 1, 2, 4, 5 and 6 done. The release image is built and checked. Item 3's push, making the repository public, and item 7 wait for the maintainer.
