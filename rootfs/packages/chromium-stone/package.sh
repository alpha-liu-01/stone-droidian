#!/bin/sh
# Make the chromium-stone .deb from a finished build (build.sh): package.sh OUT_DIR
#
# A binary package, put together with dpkg-deb on the build host: Chromium is
# cross-built there, not on the phone, so there is no Debian source package.
# The layout follows Chromium's own Linux installer
# (chrome/installer/linux/common/installer.py), in /usr/lib/chromium-stone,
# without chrome-sandbox (no setuid helper: the launcher turns the sandbox off,
# or Chromium uses user namespaces when it's kept).
#
# STONE_BUILD  work directory, as in build.sh
set -eu
HERE=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
W=${STONE_BUILD:-/run/media/alpha/YMTC/stone-droidian-build}
SRC=$W/chromium/src
O=$SRC/out/arm64
OUT=$1
STRIP=$SRC/third_party/llvm-build/Release+Asserts/bin/llvm-strip
V=$(sed -n '1s/^chromium-stone (\([^)]*\)).*/\1/p' "$HERE/changelog")
UP=${V%%+*}
. "$SRC/chrome/VERSION"
[ "$MAJOR.$MINOR.$BUILD.$PATCH" = "$UP" ] || { echo "the tree is $MAJOR.$MINOR.$BUILD.$PATCH, the changelog $UP"; exit 1; }
grep -q 'DroidVideoDecoder' "$SRC/media/renderers/default_decoder_factory.cc" ||
  { echo "the droidmedia decoder isn't in the tree (apply-droidmedia.sh)"; exit 1; }

R=$OUT/chromium-stone_${V}_arm64
DEB=$R.deb
if [ -e "$R" ] || [ -e "$DEB" ]; then echo "$R or $DEB exists"; exit 1; fi
L=$R/usr/lib/chromium-stone
mkdir -p "$L/locales" "$L/MEIPreload" "$R/DEBIAN" "$R/usr/bin" "$R/usr/share/applications" \
  "$R/usr/share/doc/chromium-stone"

# programs and libraries, stripped
for f in chrome chrome_crashpad_handler libEGL.so libGLESv2.so libvulkan.so.1 libvk_swiftshader.so; do
  "$STRIP" -o "$L/$f" "$O/$f"
done
chmod 755 "$L/chrome" "$L/chrome_crashpad_handler"
chmod 644 "$L"/*.so "$L/libvulkan.so.1"
# data
for f in resources.pak chrome_100_percent.pak chrome_200_percent.pak icudtl.dat \
         v8_context_snapshot.bin snapshot_blob.bin vk_swiftshader_icd.json; do
  install -m 644 "$O/$f" "$L/$f"
done
install -m 644 "$O"/locales/*.pak "$L/locales/"
install -m 644 "$O/MEIPreload/manifest.json" "$O/MEIPreload/preloaded_data.pb" "$L/MEIPreload/"

install -m 755 "$HERE/chromium-stone" "$R/usr/bin/chromium-stone"
install -m 644 "$HERE/chromium-stone.desktop" "$R/usr/share/applications/"
for s in 16 24 48 64 128 256; do
  d=$R/usr/share/icons/hicolor/${s}x$s/apps
  mkdir -p "$d"
  install -m 644 "$SRC/chrome/app/theme/chromium/product_logo_$s.png" "$d/chromium-stone.png"
done

# documentation: the changelog, and the licenses (Chromium's, the decoder's;
# all of Chromium's third-party notices are in the browser, at about:credits)
gzip -9n -c "$HERE/changelog" > "$R/usr/share/doc/chromium-stone/changelog.Debian.gz"
{
  cat <<'EOF'
Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/
Upstream-Name: chromium-stone
Source: https://github.com/alpha-liu-01/stone-droidian (rootfs/packages/chromium-stone),
 https://chromium.googlesource.com/chromium/src.git
Comment: Chromium bundles many third-party components (FFmpeg under the LGPL
 among them); their notices are shown by the browser at about:credits.

Files: *
Copyright: The Chromium Authors
License: BSD-3-clause

Files: usr/lib/chromium-stone/chrome
Copyright: The Chromium Authors
           2026 RootGPT (the droidmedia video decoder, media/filters/droid_video_decoder.*)
License: BSD-3-clause and GPL-3.0-or-later
Comment: The decoder is RooTitanium's (rootfs/packages/chromium-stone/droidmedia/ORIGIN
 in stone-droidian); with it the chrome program as a whole is under the
 GPL-3.0-or-later. Its source is in stone-droidian, and Chromium's at the tag
 in the changelog.

Files: usr/bin/chromium-stone usr/share/applications/chromium-stone.desktop
Copyright: 2026 alpha-liu-01
License: MIT

License: GPL-3.0-or-later
 On Debian systems, the full text of the GNU General Public License version 3
 is in /usr/share/common-licenses/GPL-3.

License: MIT
 Permission is hereby granted, free of charge, to any person obtaining a copy
 of this software and associated documentation files (the "Software"), to deal
 in the Software without restriction, including without limitation the rights
 to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 copies of the Software, and to permit persons to whom the Software is
 furnished to do so, subject to the following conditions:
 .
 The above copyright notice and this permission notice shall be included in
 all copies or substantial portions of the Software.
 .
 THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 SOFTWARE.

License: BSD-3-clause
EOF
  sed -e 's|^// \{0,1\}||' -e 's/^$/./' -e 's/^/ /' "$SRC/LICENSE"
} > "$R/usr/share/doc/chromium-stone/copyright"

SIZE=$(du -sk --exclude=DEBIAN "$R" | cut -f1)
sed -e "s/@VERSION@/$V/" -e "s/@SIZE@/$SIZE/" -e "s/@UPSTREAM@/$UP/" "$HERE/control" > "$R/DEBIAN/control"
(cd "$R" && find usr -type f -print0 | sort -z | xargs -0 md5sum) > "$R/DEBIAN/md5sums"
chmod -R u+rwX,go+rX,go-w "$R"
dpkg-deb --root-owner-group -Zxz -z6 --build "$R" "$DEB"
rm -r "$R"
echo "built $DEB"
