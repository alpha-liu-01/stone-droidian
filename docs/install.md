# Installing Droidian on stone

This replaces Android on the phone and **erases all data on it**. It was tested on one Redmi Note 12 5G `sunstone_cn` (China). The other variants are untested; see the [README](../README.md#variants).

## You need

- An unlocked bootloader (Xiaomi's unlock procedure).
- `adb` and `fastboot` (Android platform-tools) on a computer.
- crDroid 14.0 v10.11: `crDroidAndroid-14.0-20241212-stone-v10.11.zip` from [crDroid's downloads for stone](https://sourceforge.net/projects/crdroid/files/stone/10.x/), and the recovery for it from `https://sourceforge.net/projects/crdroid/files/stone/10.x/recovery/`.
- From the [release](https://github.com/alpha-liu-01/stone-droidian/releases):
  - `boot-droidian.img`;
  - `stone-droidian-rootfs-<release>.img.xz`, or its parts `.xz.001`, `.xz.002` …;
  - `SHA256SUMS`.
- About 9 GB of free space on the computer: the download is 1.9 GB, the unpacked image 6.6 GB.

## 1. Install crDroid 14

Droidian runs Android's hardware support in a container, from crDroid 14's `vendor` and `odm` partitions. It also keeps crDroid's device tree (`vendor_boot`, `dtbo`). Only `boot` and `userdata` are replaced. Install crDroid with its own steps ([crdroid.net/stone/10/install](https://crdroid.net/stone/10/install)):

1. Make sure the phone runs the latest HyperOS firmware for its region. crDroid needs it, and its zip carries no modem or bootloader firmware.
2. In fastboot (power off, then Volume Down + Power): `fastboot flash boot <crDroid recovery>.img`.
3. Boot into that recovery and choose "Format data". Then run `adb sideload crDroidAndroid-14.0-20241212-stone-v10.11.zip`.
4. Reboot once into crDroid, check that it starts, then turn the phone off.

Use exactly v10.11. The port's vendor fixes are pinned to that version's files and leave any other version's files alone. A phone that already runs the stone Ubuntu Touch port has this setup and can go on to step 2.

## 2. Unpack and check the image

The root filesystem comes compressed. Unpack it, then check it against `SHA256SUMS`:

```sh
# one file
xz -dk stone-droidian-rootfs-<release>.img.xz
# or parts: join them while unpacking
cat stone-droidian-rootfs-<release>.img.xz.0* | xz -d > stone-droidian-rootfs-<release>.img

sha256sum -c --ignore-missing SHA256SUMS
```

On Windows, 7-Zip unpacks the `.xz` file. For parts, open `.xz.001`, and 7-Zip reads the others in turn. `certutil -hashfile <file> SHA256` prints a checksum to compare by hand.

## 3. Flash

Put the phone into fastboot (Volume Down + Power), then:

```sh
fastboot getvar product          # sunstone (moonstone on the POCO X5 5G)
fastboot getvar current-slot     # crDroid's slot; the commands below write to it
fastboot flash userdata stone-droidian-rootfs-<release>.img
fastboot flash boot boot-droidian.img
fastboot reboot
```

- The userdata image is a raw ext4 image of 6.6 GB. fastboot first says "Invalid sparse file format at header magic", then sends it in chunks; that is expected. It takes a few minutes.
- `boot` without a slot suffix writes the current slot, the one crDroid booted from. The port boots from either slot.
- Do not flash `vendor_boot`, `dtbo`, `vbmeta` or the logical partitions: they stay crDroid 14's.

## 4. First boot

The first boot takes longer than later ones. The boot image grows the filesystem to the whole `userdata` partition (about 100 GB on the 128 GB model), makes the ssh host keys, and the Android container sets itself up once.

- Phosh's lock screen asks for the user `droidian`'s password: **`1234`**. Change it in the terminal (King's Cross) with `passwd`. A numeric password is the easiest to type on the lock screen's keypad.
- Enrol a finger in Settings → Fingerprint. A touch on the power key then unlocks the phone, with the screen off too.
- The clock comes from the network. Until the first Wi-Fi or mobile data connection, it shows the date the image was built. The phone's hardware clock can't be set, so the time is kept across reboots from the first proper shutdown on.
- Mobile data: put the SIM in slot 1. The second slot is off (see the README's known issues).

### Android apps

Android apps run in [Andromeda](https://github.com/alpha-liu-01/andromeda), a Waydroid-based container, with LineageOS 23.2 (Android 16) and no Google apps. The images are already in the root filesystem. Android stays off until you turn it on: Settings → Android, or the Android tile in the quick settings. Once it runs, GNOME Software also lists apps from the F-Droid, microG and NewPipe repositories, and the Settings panel installs APK files. "Auto start" in the same panel starts Android with the session.

### USB

A computer sees the phone as an MTP device ("Redmi Note 12 5G", Internal storage and the microSD card) while the phone is unlocked. The same USB connection is also a network link. The phone is `10.15.19.82`; give the computer's side `10.15.19.100/24`. ssh accepts keys only, and the image has none, so add yours on the phone first:

```sh
mkdir -p ~/.ssh && chmod 700 ~/.ssh
nano ~/.ssh/authorized_keys      # paste your public key
chmod 600 ~/.ssh/authorized_keys
```

Then, on the computer, run `ssh droidian@10.15.19.82`. sshd listens on Wi-Fi too, with the same rule.

### External desktop

The phone can run a full GNOME desktop on a computer's screen, next to its own, over the same USB cable. The computer needs [PocketDesk](https://github.com/alpha-liu-01/pocketdesk), the receiver:

- **A Linux computer:** install `pocketdesk-usb-host` and `pocketdesk-view` (packages on PocketDesk's releases page), plug the phone in, and open *PocketDesk* from the application menu. The phone starts its desktop, and it appears in the window.
- **A single-board computer as a dock:** `pocketdesk-usb-host` and `pocketdesk-dock`, then `sudo systemctl enable --now pocketdesk-dock`. From then on the board shows the phone's desktop whenever the phone is plugged in. PocketDesk's user guide covers choosing a board and its sound devices.

On the phone:
- The *External desktop* tile in the quick settings starts and stops it by hand.
- The *External Desktop* app (PocketDesk's phone side; [its settings](https://github.com/alpha-liu-01/pocketdesk/blob/main/docs/user-guide.md#settings-on-the-phone)) sets the resolution (Sharp: the computer's monitor's own resolution first, the default; Smooth: its refresh rate first; or a size by hand), the room left for playing video, the scale, the text size and style, where the sound plays, and the connection: whether a receiver may start it, how long it stays up without one (15 minutes by default; its windows close), and whether the phone's screen goes off meanwhile.
- **Videos:** this phone's video hardware handles about one 1080p60 stream in all, shared by the external desktop's stream and any video played, in Chromium on the external desktop or in Android apps on the phone. For watching videos, raise *Room for playing video*: the stream then takes less of it.
- The external desktop has its own settings and its own D-Bus session: its apps open there, with its sound. Android apps open on the phone only, and aren't listed on the external desktop.

## Updating

- `sudo apt update && sudo apt upgrade` updates Droidian's packages. The port's own builds of Droidian packages are pinned (`/etc/apt/preferences.d/50-stone-next`), so apt keeps them; a newer Droidian version of one of them is not taken until a release of this port moves the pin. A full upgrade has not been tested on this port yet.
- A newer boot image is flashed on its own: `fastboot flash boot boot-droidian.img`. It doesn't touch your data.
- Flashing a newer root filesystem image erases everything, like the first install.

## Recovery

Volume Up + Power starts the recovery that is part of the boot image (UBports' recovery, from the stone Ubuntu Touch port). It gives a root `adb shell` and fastbootd. It hasn't been tested with this port yet. Don't use its "Factory reset": the `userdata` partition *is* the Droidian system.

## Back to Android

Install crDroid again with step 1. "Format data" replaces the Droidian filesystem.
