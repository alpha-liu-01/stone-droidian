#!/bin/bash
# Publishes a release of Waydroid's Android 16 images for Andromeda (andromeda-images, built
# here by tools/waydroid and rootfs/packages/andromeda-images-stone) on GitHub:
# https://github.com/alpha-liu-01/andromeda/releases (docs/android-support-packaging.md).
# Andromeda itself, its companion packages and the setup for each phone's vendor ship with
# droidian-android-addon, which takes the image package from these releases (its
# packages/andromeda-images/source); the wlroots patches are in droidian-graphics-addon
# (docs/roadmap-07-addons.md). Releases up to 2026.12.17.1 also carried andromeda,
# andromedafs, python3-gbinder, andromeda-config-stone and libwlroots12a.
#
#   bash tools/android-release.sh TAG            gather into $W/release/TAG, then a draft release
#   bash tools/android-release.sh TAG --local    gather only
#
# The image package is the one in rootfs/android-addon-debs.lock (checked against it), from
# $W/debs-stone (where andromeda-images-stone's build.sh puts it): for a new image, put its
# line there first.
# With them goes andromeda-images-source-TAG.tar.gz, the images' corresponding source:
#   manifest.xml       the LineageOS/Waydroid tree, each project at the revision it was synced to
#   tree-patches/      every commit on top of that, per project (git format-patch): Waydroid's
#                      patch set, giuliac-ut's and stone's, as applied when the images were built
#   build/             tools/waydroid (build script, device profiles, stone's patches) and
#                      giuliac-ut's patch sets, to build the tree again the same way
#   packages/          the scripts and files that make andromeda-images
#
# The release is created as a draft: publish it on GitHub (or with gh release edit --draft=false)
# after looking it over.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
W=${STONE_BUILD:-/run/media/alpha/YMTC/stone-droidian-build}
T=${WAYDROID_TREE:-/run/media/alpha/YMTC/waydroid-23.2-stone}
GIULIAC_UT=${GIULIAC_UT:-$(cd "$ROOT/.." && pwd)/giuliac-ut}
REPO=${RELEASE_REPO:-alpha-liu-01/andromeda}
TAG=${1:?usage: $0 TAG [--local]}
LOCAL=${2:-}
PACKAGES="andromeda-images"

OUT=$W/release/$TAG
[ ! -e "$OUT" ] || { echo "$OUT exists already" >&2; exit 1; }
mkdir -p "$OUT"

# The packages, as locked
for p in $PACKAGES; do
	read -r _ ver sum file < <(awk -v p="$p" '$1 == p' "$ROOT/rootfs/android-addon-debs.lock")
	[ -n "${file:-}" ] || { echo "$p is not in rootfs/android-addon-debs.lock" >&2; exit 1; }
	echo "$sum  $W/debs-stone/$file" | sha256sum -c --quiet -
	# GitHub turns ~ into . in an asset's name: name the file so, for SHA256SUMS to match
	cp --reflink=auto "$W/debs-stone/$file" "$OUT/${file//\~/.}"
done

# The images' source
SRC=$(mktemp -d)
trap 'rm -rf "$SRC"' EXIT
S=$SRC/andromeda-images-source-$TAG
mkdir -p "$S/tree-patches" "$S/build" "$S/packages"
(
	cd "$T"
	python3 .repo/repo/repo manifest -r -o "$SRC/manifest-head.xml" >/dev/null
	# Each project at the revision it was synced to (repo's m/<branch>), not at the local commits
	python3 .repo/repo/repo forall -c 'echo "$REPO_PATH $(git rev-parse "m/lineage-23.2^{commit}") $(git rev-list HEAD --not --remotes | wc -l)"' >"$SRC/revs.txt"
	while read -r path rev n; do
		[ "$n" -gt 0 ] || continue
		git -C "$path" format-patch -q -o "$S/tree-patches/${path//\//_}" "$rev..HEAD"
	done <"$SRC/revs.txt"
)
python3 - "$SRC" "$S" <<'EOF'
import sys, xml.etree.ElementTree as ET
src, s = sys.argv[1], sys.argv[2]
revs = dict(l.split()[:2] for l in open(src + "/revs.txt"))
tree = ET.parse(src + "/manifest-head.xml")
for pr in tree.getroot().iter("project"):
    pr.set("revision", revs[pr.get("path") or pr.get("name")])
tree.write(s + "/manifest.xml", encoding="UTF-8", xml_declaration=True)
EOF
cp -r "$ROOT/tools/waydroid" "$S/build/tools-waydroid"
cp -r "$GIULIAC_UT/tools/waydroid/patches" "$S/build/giuliac-ut-patches"
git -C "$GIULIAC_UT" rev-parse HEAD >"$S/build/giuliac-ut-revision"
cp -r "$ROOT/rootfs/packages/andromeda-images-stone" "$S/packages/andromeda-images"
# The scripts' default paths are the build computer's; they are overridable (STONE_BUILD,
# WAYDROID_TREE, GIULIAC_UT), so the archive names a placeholder instead
grep -rlZ -e /run/media/ -e /home/ "$S/build/tools-waydroid" "$S/packages" | xargs -0 -r sed -i -E 's#/run/media/[^/]+/[^/]+/#/path/to/#g; s#/home/[^/ ]+/#/path/to/#g'
cat >"$S/README.txt" <<EOF
Corresponding source of andromeda-images, release $TAG
(https://github.com/$REPO/releases/tag/$TAG).

manifest.xml      the LineageOS 23.2 / Waydroid tree (repo init with this manifest, repo sync),
                  each project at the revision the images were built from
tree-patches/     the commits applied on top, per project (directory name: the project's path
                  with / as _), to apply with git am in order: Waydroid's patch set
                  (vendor/extra/waydroid-patches, with giuliac-ut's base-patches-36), giuliac-ut's
                  and stone-droidian's
build/            the build script and device profiles (tools-waydroid/build.sh; profile generic
                  for andromeda-images), the patch sets as files, giuliac-ut's revision
packages/         how the .deb is put together from the built system.img and vendor.img

The scripts' default paths read /path/to/...: set STONE_BUILD, WAYDROID_TREE and GIULIAC_UT.

The images contain no Google apps and no Widevine. Licences: those of the Android Open Source
Project and LineageOS (mostly Apache-2.0; GPL and others for some components, whose sources are
in the projects named by manifest.xml).
EOF
tar -C "$SRC" -czf "$OUT/andromeda-images-source-$TAG.tar.gz" "andromeda-images-source-$TAG"
(cd "$OUT" && sha256sum ./*.deb ./*.tar.gz | sed 's| \./| |' >SHA256SUMS)

# Release notes
ver() { awk -v p="$1" '$1 == p {print $2}' "$ROOT/rootfs/android-addon-debs.lock"; }
cat >"$OUT/notes.md" <<EOF
Waydroid's Android 16 images (LineageOS 23.2, no Google apps) for Andromeda on Droidian, as [droidian-android-addon](https://github.com/alpha-liu-01/droidian-android-addon) installs them.

| Package | Version | Source |
|---|---|---|
| andromeda-images | $(ver andromeda-images) | \`andromeda-images-source-$TAG.tar.gz\` |

Andromeda, its companion packages and the setup for each phone's vendor come with droidian-android-addon.

The images are \`userdebug\` builds signed with the public test keys. Checksums in \`SHA256SUMS\`.
EOF
ls -la "$OUT"

[ "$LOCAL" = --local ] && exit 0
gh release create "$TAG" --repo "$REPO" --draft --target stone \
	--title "Andromeda for Droidian $TAG" --notes-file "$OUT/notes.md" \
	"$OUT"/*.deb "$OUT"/*.tar.gz "$OUT/SHA256SUMS"
