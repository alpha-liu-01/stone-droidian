#!/bin/bash
# Publishes a release of Android app support for Droidian (Andromeda, its images, the device
# packages) on GitHub: https://github.com/alpha-liu-01/andromeda/releases
# (docs/android-support-packaging.md, "Decisions").
#
#   bash tools/android-release.sh TAG            gather into $W/release/TAG, then a draft release
#   bash tools/android-release.sh TAG --local    gather only
#
# The packages are the ones in rootfs/stone-debs.lock (checked against it), from $W/debs-stone.
# With them goes andromeda-images-source-TAG.tar.gz, the images' corresponding source:
#   manifest.xml       the LineageOS/Waydroid tree, each project at the revision it was synced to
#   tree-patches/      every commit on top of that, per project (git format-patch): Waydroid's
#                      patch set, giuliac-ut's and stone's, as applied when the images were built
#   build/             tools/waydroid (build script, device profiles, stone's patches) and
#                      giuliac-ut's patch sets, to build the tree again the same way
#   packages/          the scripts and files of andromeda-images and andromeda-config-stone
# andromeda, andromedafs and python3-gbinder come from public forks (branch stone), named in
# the release notes.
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
PACKAGES="python3-gbinder andromedafs andromeda andromeda-images andromeda-config-stone libwlroots12a"

OUT=$W/release/$TAG
[ ! -e "$OUT" ] || { echo "$OUT exists already" >&2; exit 1; }
mkdir -p "$OUT"

# The packages, as locked
for p in $PACKAGES; do
	read -r _ ver sum file < <(awk -v p="$p" '$1 == p' "$ROOT/rootfs/stone-debs.lock")
	[ -n "${file:-}" ] || { echo "$p is not in rootfs/stone-debs.lock" >&2; exit 1; }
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
cp -r "$ROOT/rootfs/packages/andromeda-config-stone" "$S/packages/andromeda-config-stone"
# libwlroots12a: Droidian's wlroots (droidian/wlroots bbe45e2, branch feature/next/backport-0.18)
# with stone-droidian's patches
mkdir -p "$S/wlroots"
cp "$ROOT"/rootfs/patches/wlroots/*.patch "$S/wlroots/"
echo "https://github.com/droidian/wlroots bbe45e2 (feature/next/backport-0.18), then these patches with git am" >"$S/wlroots/BASE"
# The scripts' default paths are the build computer's; they are overridable (STONE_BUILD,
# WAYDROID_TREE, GIULIAC_UT), so the archive names a placeholder instead
grep -rlZ -e /run/media/ -e /home/ "$S/build/tools-waydroid" "$S/packages" | xargs -0 -r sed -i -E 's#/run/media/[^/]+/[^/]+/#/path/to/#g; s#/home/[^/ ]+/#/path/to/#g'
cat >"$S/README.txt" <<EOF
Corresponding source of andromeda-images and andromeda-config-stone, release $TAG
(https://github.com/$REPO/releases/tag/$TAG).

manifest.xml      the LineageOS 23.2 / Waydroid tree (repo init with this manifest, repo sync),
                  each project at the revision the images were built from
tree-patches/     the commits applied on top, per project (directory name: the project's path
                  with / as _), to apply with git am in order: Waydroid's patch set
                  (vendor/extra/waydroid-patches, with giuliac-ut's base-patches-36), giuliac-ut's
                  and stone-droidian's
build/            the build script and device profiles (tools-waydroid/build.sh; profile generic
                  for andromeda-images), the patch sets as files, giuliac-ut's revision
packages/         how the .debs are put together from the built system.img and vendor.img
wlroots/          libwlroots12a: the patches on Droidian's wlroots (BASE names the commit)

The scripts' default paths read /path/to/...: set STONE_BUILD, WAYDROID_TREE and GIULIAC_UT.

The images contain no Google apps and no Widevine. Licences: those of the Android Open Source
Project and LineageOS (mostly Apache-2.0; GPL and others for some components, whose sources are
in the projects named by manifest.xml).
EOF
tar -C "$SRC" -czf "$OUT/andromeda-images-source-$TAG.tar.gz" "andromeda-images-source-$TAG"
(cd "$OUT" && sha256sum ./*.deb ./*.tar.gz | sed 's| \./| |' >SHA256SUMS)

# Release notes
ver() { awk -v p="$1" '$1 == p {print $2}' "$ROOT/rootfs/stone-debs.lock"; }
cat >"$OUT/notes.md" <<EOF
Android apps on Droidian (Halium 14 tested), with Waydroid's Android 16 images (LineageOS 23.2, no Google apps). See the [README](https://github.com/$REPO/tree/stone#readme) for installing, the apt pin and the Droidian-side setup.

| Package | Version | Source |
|---|---|---|
| andromeda | $(ver andromeda) | [this repository](https://github.com/$REPO/tree/stone), branch \`stone\` |
| andromedafs | $(ver andromedafs) | [alpha-liu-01/andromedafs](https://github.com/alpha-liu-01/andromedafs/tree/stone) |
| python3-gbinder | $(ver python3-gbinder) | [alpha-liu-01/gbinder-python](https://github.com/alpha-liu-01/gbinder-python/tree/stone) |
| andromeda-images | $(ver andromeda-images) | \`andromeda-images-source-$TAG.tar.gz\` |
| andromeda-config-stone | $(ver andromeda-config-stone) | \`andromeda-images-source-$TAG.tar.gz\` (Xiaomi Redmi Note 12 5G, stone) |
| libwlroots12a (optional) | $(ver libwlroots12a) | Droidian's wlroots with the patches in \`andromeda-images-source-$TAG.tar.gz\` |

The images are \`userdebug\` builds signed with the public test keys. Checksums in \`SHA256SUMS\`.
EOF
ls -la "$OUT"

[ "$LOCAL" = --local ] && exit 0
gh release create "$TAG" --repo "$REPO" --draft --target stone \
	--title "Andromeda for Droidian $TAG" --notes-file "$OUT/notes.md" \
	"$OUT"/*.deb "$OUT"/*.tar.gz "$OUT/SHA256SUMS"
