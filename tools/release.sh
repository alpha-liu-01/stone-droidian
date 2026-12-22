#!/bin/bash
# Gathers a stone-droidian release and creates it as a draft on GitHub
# (docs/roadmap-06-release.md, docs/install.md).
#
#   bash tools/release.sh TAG            gather into $W/release/stone-droidian-TAG, then a draft release
#   bash tools/release.sh TAG --local    gather only
#
# Assets:
#   boot-droidian.img                         out/boot/boot-droidian.img (sh boot/build.sh)
#   stone-droidian-rootfs-TAG.img.xz          out/stone-droidian-rootfs-release.img
#                                             (sh rootfs/build.sh release), xz-compressed; split
#                                             into .001, .002 ... when over GitHub's 2 GiB limit
#   SHA256SUMS                                the assets, plus the image itself once unpacked
#   (notes.md: what's new from docs/releases/TAG.md, if there is one)
#   LICENSE, NOTICE, and the texts in licenses/
#
# The release is created as a draft, on the commit main points to: push that commit
# first. Publish it on GitHub (or with gh release edit TAG --draft=false) after looking
# it over.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
W=${STONE_BUILD:-/run/media/alpha/YMTC/stone-droidian-build}
REPO=${RELEASE_REPO:-alpha-liu-01/stone-droidian}
TAG=${1:?usage: $0 TAG [--local]}
LOCAL=${2:-}
IMG=$W/out/stone-droidian-rootfs-release.img
BOOT=$W/out/boot/boot-droidian.img
# GitHub refuses assets of 2 GiB and more
PART=2000M

if [ "$LOCAL" != --local ]; then
	[ -z "$(git -C "$ROOT" status --porcelain)" ] || { echo "commit the working tree first" >&2; exit 1; }
	git -C "$ROOT" fetch -q origin main
	[ "$(git -C "$ROOT" rev-parse HEAD)" = "$(git -C "$ROOT" rev-parse origin/main)" ] ||
		{ echo "HEAD is not origin/main: push first" >&2; exit 1; }
fi

# The images, as built
(cd "$W/out" && sha256sum -c --quiet stone-droidian-rootfs-release.img.sha256)
(cd "$W/out/boot" && sha256sum -c --quiet boot-droidian.img.sha256)
# A release image carries no ssh keys (rootfs/build.sh checks this too)
for d in /etc/ssh /root/.ssh /home/droidian/.ssh; do
	if /usr/sbin/debugfs -R "ls $d" "$IMG" 2>/dev/null | grep -Eq 'ssh_host_|authorized_keys'; then
		echo "ssh keys in $d of $IMG: not a release image" >&2
		exit 1
	fi
done
[ -z "$(/usr/sbin/debugfs -R 'cat /etc/machine-id' "$IMG" 2>/dev/null)" ] ||
	{ echo "$IMG has a machine ID: not a release image" >&2; exit 1; }
/usr/sbin/debugfs -R 'cat /usr/share/stone/build-info.txt' "$IMG" 2>/dev/null | grep -q 'release build' ||
	{ echo "$IMG says it is not a release build" >&2; exit 1; }

OUT=$W/release/stone-droidian-$TAG
[ ! -e "$OUT" ] || { echo "$OUT exists already" >&2; exit 1; }
mkdir -p "$OUT"

cp --reflink=auto "$BOOT" "$OUT/boot-droidian.img"
R=stone-droidian-rootfs-$TAG.img
echo "compressing the root filesystem image"
xz -T0 -6 -c "$IMG" >"$OUT/$R.xz"
if [ "$(stat -c %s "$OUT/$R.xz")" -ge $((2 * 1024 * 1024 * 1024)) ]; then
	split -b "$PART" -d -a 3 --numeric-suffixes=1 "$OUT/$R.xz" "$OUT/$R.xz."
	rm "$OUT/$R.xz"
fi
cp "$ROOT/LICENSE" "$ROOT/NOTICE" "$ROOT"/licenses/*.txt "$OUT/"
(
	cd "$OUT"
	sha256sum boot-droidian.img "$R".xz* LICENSE NOTICE ./*.txt | sed 's| \./| |' >SHA256SUMS
	# The unpacked image, for checking it before flashing
	echo "$(cut -d' ' -f1 "$W/out/stone-droidian-rootfs-release.img.sha256")  $R" >>SHA256SUMS
)

# Release notes
boot_sum=$(cut -c1-8 "$W/out/boot/boot-droidian.img.sha256")
info=$(/usr/sbin/debugfs -R 'cat /usr/share/stone/build-info.txt' "$IMG" 2>/dev/null)
built=$(echo "$info" | sed -n 's/^built \([^,]*\).*/\1/p')
if [ -e "$OUT/$R.xz" ]; then
	unpack="\`xz -d $R.xz\` (Linux, macOS), or 7-Zip"
else
	unpack="\`cat $R.xz.0* | xz -d > $R\` (Linux, macOS), or open \`$R.xz.001\` in 7-Zip (Windows), which reads the parts in turn"
fi
cat >"$OUT/notes.md" <<EOF
Droidian (Debian trixie with Phosh, on Halium 14) for the Redmi Note 12 5G (\`stone\`).

**Install:** follow [docs/install.md](https://github.com/$REPO/blob/$TAG/docs/install.md). It erases the phone. It needs an unlocked bootloader and crDroid 14.0 v10.11 installed first.

| File | What |
|---|---|
| \`boot-droidian.img\` | The boot image (kernel \`#23\`, stone's init), for \`fastboot flash boot\` |
| \`$R.xz\`$( [ -e "$OUT/$R.xz" ] || echo '.001, .002 …') | The root filesystem for \`userdata\`. Unpack it first: $unpack |
| \`SHA256SUMS\` | Checksums, including the unpacked image |

Built $built. What works and the known issues: [README](https://github.com/$REPO/blob/$TAG/README.md#status).
$( [ -f "$ROOT/docs/releases/$TAG.md" ] && printf '\n%s\n' "$(cat "$ROOT/docs/releases/$TAG.md")" )

The default user is \`droidian\` with the password \`1234\`: change it after the first boot (\`passwd\` in the terminal).

**Sources.**
- Kernel: [alpha-liu-01/android_kernel_xiaomi_sm6375](https://github.com/alpha-liu-01/android_kernel_xiaomi_sm6375/tree/boot-$boot_sum), tag \`boot-$boot_sum\` (crDroid's 14.0 kernel with this port's patches, \`kernel/patches/\`).
- This repository at \`$TAG\`: the boot image's init, the root filesystem recipe and its overlay, and the patches for stone's own rebuilt Droidian packages (\`rootfs/patches/README.md\` names each one's upstream commit).
- The addons, at the commits named in \`rootfs/*-addon-debs.lock\` and \`rootfs/pocketdesk-debs.lock\`: [droidian-graphics-addon](https://github.com/alpha-liu-01/droidian-graphics-addon) (wlroots, phoc, phosh, Xwayland, Turnip), [droidian-android-addon](https://github.com/alpha-liu-01/droidian-android-addon) (Andromeda and its integration) and [PocketDesk](https://github.com/alpha-liu-01/pocketdesk) (the external desktop, Chromium with droidmedia), each with its patches.
- The Android image: [alpha-liu-01/andromeda releases](https://github.com/alpha-liu-01/andromeda/releases), with its source archive.
- Everything else is Droidian's and Debian's packages unchanged, from their archives.

Licences: this repository's own files MIT; the kernel and its patches GPL-2.0; the files from stone-ut GPL-3.0 (\`NOTICE\` lists them); the other parts of the images their own.
EOF
ls -la "$OUT"

[ "$LOCAL" = --local ] && exit 0
gh release create "$TAG" --repo "$REPO" --draft --target main \
	--title "stone-droidian $TAG" --notes-file "$OUT/notes.md" \
	"$OUT"/boot-droidian.img "$OUT/$R".xz* "$OUT"/LICENSE "$OUT"/NOTICE "$OUT"/*.txt "$OUT/SHA256SUMS"
