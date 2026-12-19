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
- All 58 packages of `rootfs/stone-debs.lock` are installed at their locked versions, with no `__pycache__` in the overlay paths.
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

**Pushed (2026-12-17, the maintainer's go-ahead):** the branch `stone-droidian` and both tags are on the fork at `cfb14bca97`. The release notes' link to `tree/boot-49ae0362` opens without logging in.

## 4. The release script

`bash tools/release.sh TAG [--local]` gathers into `$W/release/stone-droidian-TAG`:
- `boot-droidian.img`;
- `stone-droidian-rootfs-TAG.img.xz`. If it is 2 GiB or more (GitHub's limit for an asset), it is split into `.xz.001`, `.xz.002` …, which 7-Zip opens as one archive;
- `LICENSE`, `NOTICE` and the licence texts in `licenses/` (item 8);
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

**The maintainer asked for the test (2026-12-17).**

**Backup first:** `/home/droidian`, `/root`, `/etc`, `/var/crash`, `/var/log/stone` and the journal, 32.6 GB as `phone-backup-20261217/phone-before-release-test.tar` on the build drive. tar exited with 1: some files, such as the live journal, changed while it read them. The archive reads back whole.

**Getting to fastboot without the buttons:**
- `systemctl reboot --reboot-argument=bootloader` rebooted normally.
- The `reboot()` system call with `LINUX_REBOOT_CMD_RESTART2` and "bootloader", made from Python after a `sync`, reached fastboot.
- The install guide uses the buttons, so it is unaffected.

**Flash** (11:50, as `docs/install.md` step 3):
- `product: sunstone`, `current-slot: b`, `unlocked: yes`.
- `fastboot flash userdata` of the 6.6 GB image took 141 s in 7 chunks; `fastboot flash boot` wrote `boot_b`.

**First boot (image `a27f7b2f…`, boot `49ae0362…`):**
- The USB gadget appeared 15 s after `fastboot reboot`, and sshd answered at 21 s with a new host key, not the build drive's.
- Every login was refused: key-only, and no keys.
- The maintainer then followed the guide's USB step: unlocked with `1234`, opened the terminal, and fetched the computer's public key into `~/.ssh/authorized_keys`, served over the USB link for that one step.
- Over ssh:
  - `/etc/machine-id` is new (`/var/lib/dbus/machine-id` links to it), and the host keys are made;
  - `/` is 102 GB (resized by the init), the system is `running` with no failed unit, and `andromeda-init.service` succeeded;
  - Android started on request (`~/.android_enable` absent, so no autostart) and reached `RUNNING`;
  - the modem registered on Fizz (72 %), Wi-Fi was connected, and all four sensors reported.

**Found, and fixed for the rebuilt image:**
1. **Overlay files were group-writable (0664)**, 60 of them.
   - debos copies the checkout's modes, and the build machine's umask is 002.
   - Android's init skips such `.rc` files ("Skipping insecure file"), so three vendor-overlay files never loaded:
     - `stone-crash-loops.rc`: `vendor.cas-default` restarted every 5 s and `vendor.dataqti` every 10 s, the CPU drain `roadmap-05-hardware.md` item 16 had removed;
     - `stone-bt-bdaddr.rc`: the fixed Bluetooth address;
     - `ims_rtp_daemon.rc`.
   - **Fix:** `build.sh` runs `chmod -R go-w` on the overlay before debos copies it.
   - **On the phone:** the same modes were fixed, then a reboot. All three files loaded, `cas-default` and `dataqti` were stopped after their first start, and `ro.vendor.bt.bdaddr_path` is set.
   - The maintainer's phone had never shown this, because it got its overlay files by hand.
2. **The phone was called `lineage_stone`** (Bluetooth, MTP, Settings).
   - Droidian's first-boot script (runonce `hostname`, droidian-quirks-hostname) names the phone after the vendor's `ro.product.vendor.model`, unless the adaptation ships `/usr/lib/droidian/device/preferred-hostname`. That replaced the image's `PRETTY_HOSTNAME`.
   - **Fix:** the overlay ships that file with "Redmi Note 12 5G". `hostnamectl` then sets that pretty name and derives the static name `RedmiNote125G`.
   - The script also substitutes the old hostname in `/etc/hosts` with the new one, spaces included. So `setup-stone.sh` writes the final `127.0.1.1 RedmiNote125G` line at build time, and the substitution finds nothing.
   - **On the phone:** the script was run again with the file in place. Bluetooth now shows "Redmi Note 12 5G".
3. **The first boot ran in February 1970.** Droidian's `timekeeper.service` sets the clock to the RTC plus the offset saved at the last shutdown. A fresh install has none, so it set the raw RTC value (1970-02-19), over systemd's floor (August 2025, systemd's build date). That held until NTP answered after the Wi-Fi connected, about 2 minutes. `andromeda-init` ran then: its files are dated 1970, and TLS would have failed meanwhile.
   - **Fix:** a `timekeeper.service` drop-in restores only when `/userdata/android-data/time/timekeep` exists, and still saves the offset at shutdown. `setup-stone.sh` also creates `/usr/lib/clock-epoch`, so systemd's floor is the image's build time.
   - **On the phone:**
     - The second boot restored from the saved offset ("clock set to 1797528618 (RTC 4282275 + timekeep offset 1793246343)").
     - Then, with the offset moved aside (after stopping the unit, so it could not save a new one), a boot said "no saved clock offset yet, the clock stays as it is", and NTP took over at 12:45:51.
4. **`stone-nr-mode` failed once** (on the old system, before the flash): "no answer to queryNrConfig", a second after ofono started.
   - The script waited up to 120 s for qcril's service, but asked the question only once.
   - **Fix:** it now asks again every 2 s within the same 120 s.
   - The next boot with the new script got an answer at once ("already nsa"), so the retry path has not run on the phone yet.

**Seen, not changed:**
- **Slow sandboxed services with the screen off.** `systemd-timedated` and `systemd-hostnamed`, started by D-Bus with the screen off, outran their callers' 25 s timeout: `timedatectl` and `hostnamectl` failed. The service hangs in `umount` while setting up its mount namespace, in `synchronize_rcu_expedited`. With mobile-power-saver's screen-off RCU settings (`rcu_normal=1`, `jiffies_till_first_fqs` 250) timedated took 20.5 s to start, with the screen-on value (1) 2.3 s. It's the same cause as geoclue's slow start (`roadmap-05-hardware.md` item 16), and it affects any sandboxed unit started with the screen off.
- **`timedatectl` gets "Access denied"** reading `RTCTimeUSec`: `/dev/rtc0` is `system:system` 0660 (Android's ueventd), and timedated can't open it. Its other properties read fine.
- **Droidian's `getcutout` first-boot script fails** with a traceback (`getoverlay`). The port's own `halium.json` (item 24 of the hardware log) is read first, so the cutout is right.
- **With the screen off and nothing connected**, mobile-power-saver powers Bluetooth down and freezes `bluetoothd`, so `bluetoothctl` hangs until the screen comes on. This is its setting.

## 8. Licence

**The maintainer's decision (2026-12-17):** MIT for this repository's own files, and every file that was already under another licence keeps it.

- `LICENSE` is MIT, copyright 2026 alpha-liu-01, the same as giuliac-ut's.
- `NOTICE` lists the exceptions:
  - **GPL-2.0:** `kernel/patches/`, `kernel/ntsync/`, `kernel/config/`.
  - **GPL-3.0, files copied or adapted from stone-ut:** `carryover/`, `boot/from-stone-ut/`, `boot/droidian-api32-attempt/`, the inits and `vendor-fixups.py` (their `boot/README.md` says they derive from stone-ut's), three tools, and the overlay files adopted from stone-ut. These were found by path in stone-ut's tree and by git's renames out of `carryover/`.
  - **GPL-3.0-or-later:** the two phosh plugins, which build against phosh's own headers. One of them is FuriLabs' code.
  - **Apache-2.0:** AOSP's `tools/mkbootimg/`.
  - **The upstream projects' own licences:** the patches in `rootfs/patches/`, `tools/waydroid/patches/` and the Mesa package's.
- `licenses/Apache-2.0.txt` was added, copied from stone-ut.
- stone-ut is the maintainer's own GPL-3.0 project, so its files could be relicensed too. Under this decision they stay GPL-3.0.
- `README.md` and the release notes (`tools/release.sh`) now say this. A release carries `LICENSE`, `NOTICE` and the texts.

## 9. The second release, 2026.12.19

**The maintainer asked (2026-12-19)** for the next release, after the external desktop (`docs/desktop-convergence.md`) and the receiver's move to its own repository, [PocketDesk](https://github.com/alpha-liu-01/pocketdesk).

- **What changed since 2026.12.17:**
  - the external desktop: `stone-desktop` 16, gnome-shell and mutter `+stone6`, the two quick settings;
  - `chromium-stone` and `stone-desktop-apps`;
  - mobile-power-saver `+stone3`;
  - WirePlumber masked.
  
  The lock grew from 48 packages to 58. The boot image and the kernel are unchanged (`49ae0362…`, tag `boot-49ae0362`).
- **Release notes per release:** `tools/release.sh` adds `docs/releases/TAG.md`, if there is one, to `notes.md`. `docs/releases/2026.12.19.md` lists what's new, and says that updating means flashing again: the port's packages aren't in an apt repository.
- **README and install guide:** the external desktop's status and its known issues; a new *External desktop* section in `docs/install.md`.
- **The image** (`sh rootfs/build.sh release`, 2026-12-19, 02:39–03:08): `c4cdf4bd27c7d95f054da59a3ac8915c83d9702ceb7147cd1ca6849f637e72fb`, 7143948288 bytes, built 08:07Z. The 2026.12.17 image is kept as `out/stone-droidian-rootfs-release-2026.12.17.img`. Checked with `debugfs`:
  - no ssh keys and an empty machine ID;
  - `build-info.txt` says "release build";
  - all 58 locked packages are installed at their versions;
  - `wireplumber.service` is masked (a link to `/dev/null` in `/etc/systemd/user`), and WirePlumber isn't installed.
- **Dry run** (`bash tools/release.sh 2026.12.19 --local`):
  - xz took 69 s. The image compresses to 2032703144 bytes, 1.89 GiB, so it still ships as one file, 115 MB under GitHub's limit. The next release will probably be split.
  - `SHA256SUMS` checked, and the `.xz` unpacks to `c4cdf4bd…`.
  - `notes.md` includes `docs/releases/2026.12.19.md`.
  - The script refuses a release folder that exists already, so the dry run's folder was deleted before the real run.

## Events

- 2026-12-17: items 1, 2, 4, 5 and 6 done; item 3 pushed.
- 2026-12-17: item 7, the fresh install, found four problems, fixed in the sources and on the phone.
- 2026-12-17, 12:49–13:18: the release image rebuilt with the fixes: `997c68e6d3c5fcb63cc5055b8c8be00a26eb2e426852a551cb14053a660db85d`, 6585057280 bytes, built 18:17Z. Checked with `debugfs`:
  - no ssh keys and an empty machine ID;
  - the overlay files are 0644 or 0755 and root-owned;
  - `preferred-hostname` is there, and `/etc/hosts` ends in `127.0.1.1 RedmiNote125G`;
  - the timekeeper drop-in and `/usr/lib/clock-epoch` are there;
  - `nr-mode.py` has the retry;
  - all 48 locked packages are installed at their versions.
  
- 2026-12-17, 13:25: **final check, the maintainer's go-ahead.** `997c68e6…` and boot `49ae0362…` flashed as the install guide says (userdata 146 s). The maintainer added the key with the guide's USB step again.
  - The host key is new again, different from the first test install's, and logins were refused until the key was added.
  - The machine ID is new, there are 6 host key files, and `/` is 102 GB. The system is `running` with no failed unit.
  - **Hostname:** runonce `hostname` exited 0. The pretty name is "Redmi Note 12 5G" and the static name `RedmiNote125G`, `/etc/hosts` ends in `127.0.1.1 RedmiNote125G`, and Bluetooth's alias is "Redmi Note 12 5G".
  - **Clock:** "clock not set" in the init, then the journal starts at 13:17:14, the image's build time (`clock-epoch`), not 1970. timekeeper said "no saved clock offset yet". `andromeda-init` finished at 13:17:32, and its files are dated 2026-12-17. NTP took over at 13:29:39, after the Wi-Fi came up.
  - **Vendor overlay:** no file skipped as insecure. `vendor.cas-default` started 2 times and `vendor.dataqti` once, then they stayed stopped. `ro.vendor.bt.bdaddr_path` is set.
  - `stone-nr-mode`: "already nsa". Android reached `RUNNING` on request. The modem is registered (Fizz), Wi-Fi is connected, and bluetoothd is up.

**Item 7, done:** the release image `997c68e6…` with boot image `49ae0362…` installs and first-boots as `docs/install.md` describes.
- 2026-12-19: item 9, the second release: the image built and checked, and a dry run of the release script.
