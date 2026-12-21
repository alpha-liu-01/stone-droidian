#!/bin/sh
# Build the stone-droidian root filesystem image (docs/roadmap-01-rootfs.md).
#
#   sh rootfs/build.sh            upstream recipe + stone layer -> out/stone-droidian-rootfs.img
#   sh rootfs/build.sh release    the same without any ssh keys, for publishing
#                                 -> out/stone-droidian-rootfs-release.img
#   sh rootfs/build.sh upstream   upstream's own api34 rootfs zip, unmodified
#
# Needs docker (the user in the docker group) and /dev/kvm. No root: debos runs
# in godebos/debos as the calling user, with fakemachine's VM doing the arm64
# emulation, so the host's binfmt settings are not touched.
#
# STONE_BUILD   work directory (default /run/media/alpha/YMTC/stone-droidian-build)
# STONE_GSI     Halium 14 android-rootfs.img (default: stone-ut's third_party copy)
# SSH_PUBKEY    key authorised for root and droidian (default ~/.ssh/id_ed25519.pub;
#               not used by a release build)
# The three addons' built repositories (docs/roadmap-07-addons.md), each checked
# against its lock in rootfs/:
# ADDON_REPO          droidian-graphics-addon (graphics-addon-debs.lock; default its
#                     out/repo on the build drive)
# ANDROID_ADDON_REPO  droidian-android-addon (android-addon-debs.lock; the same)
# POCKETDESK_REPO     PocketDesk's phone side (pocketdesk-debs.lock; default the
#                     pocketdesk checkout's out/repo)
set -eu

HERE=$(cd "$(dirname "$0")" && pwd)
W=${STONE_BUILD:-/run/media/alpha/YMTC/stone-droidian-build}
GSI=${STONE_GSI:-$HERE/../../stone-ut/third_party/halium14/system/var/lib/lxc/android/android-rootfs.img}
PUBKEY=${SSH_PUBKEY:-$HOME/.ssh/id_ed25519.pub}
ADDON_REPO=${ADDON_REPO:-/run/media/alpha/YMTC/droidian-graphics-addon/out/repo}
ANDROID_ADDON_REPO=${ANDROID_ADDON_REPO:-/run/media/alpha/YMTC/droidian-android-addon/out/repo}
POCKETDESK_REPO=${POCKETDESK_REPO:-$HOME/Documents/GitHub/pocketdesk/out/repo}
DROIDIAN_IMAGES_COMMIT=b1fe26b4da12227094a19b7665b63cfa5e7dd2c0
API=34
SRC=$W/src/droidian
MODE=${1:-stone}
case $MODE in stone|release|upstream) ;; *) echo "usage: $0 [release|upstream]" >&2; exit 2 ;; esac

mkdir -p "$W/src" "$W/tmp" "$W/logs" "$W/secrets"

if [ ! -d "$SRC/.git" ]; then
    git clone https://github.com/droidian-images/droidian.git "$SRC"
fi
git -C "$SRC" fetch -q --depth 1 origin "$DROIDIAN_IMAGES_COMMIT" 2>/dev/null || true
git -C "$SRC" checkout -q "$DROIDIAN_IMAGES_COMMIT"
git -C "$SRC" submodule update -q --init --depth 1

(cd "$SRC" && DROIDIAN_VERSION=next python3 -W ignore generate_device_recipe.py rootfs arm64 phosh phone $API)

if [ "$MODE" != upstream ]; then
    rm -rf "$SRC/stone"
    mkdir -p "$SRC/stone/gsi" "$SRC/stone/debs"
    cp -r "$HERE/overlay" "$HERE/stone.yaml" "$HERE/setup-stone.sh" \
          "$HERE/rootfs-fixes.sh" "$HERE/mkimage.sh" "$SRC/stone/"
    # The phone patches the container's libaudioclient.so at boot with the
    # same tool (overlay/usr/lib/stone/libaudioclient-overlay.sh).
    cp "$HERE/../tools/patch-libaudioclient.py" "$SRC/stone/overlay/usr/lib/stone/"
    # Python caches from running overlay scripts on the computer stay out
    find "$SRC/stone/overlay" -name __pycache__ -type d -prune -exec rm -r {} +
    # debos copies the modes as they are in this checkout, where a umask of 002
    # makes files group-writable. Android's init skips such .rc files ("Skipping
    # insecure file"), and nothing in the overlay is meant to be writable by
    # others (docs/roadmap-06-release.md item 7).
    chmod -R go-w "$SRC/stone/overlay"
    if [ "$MODE" = stone ]; then
        # ssh keys: host keys made here once, so the phone's host key is known
        # before its first boot. Kept on the build drive, never in git.
        S=$W/secrets/overlay
        mkdir -p "$S/etc/ssh" "$S/root/.ssh"
        for t in ed25519 rsa; do
            [ -f "$S/etc/ssh/ssh_host_${t}_key" ] || \
                ssh-keygen -q -t $t -N '' -C "root@stone-droidian" -f "$S/etc/ssh/ssh_host_${t}_key"
        done
        cp "$PUBKEY" "$S/root/.ssh/authorized_keys"
        cp -r "$S" "$SRC/stone/secrets"
    else
        # A release carries no keys: the phone makes its host keys on its
        # first boot (stone-ssh-hostkeys.service), and no login key is set.
        mkdir -p "$SRC/stone/secrets"
    fi
    cp "$GSI" "$SRC/stone/gsi/android-rootfs.img"
    # api34 adaptation, lxc-android 1:40 and the gbinder group from `next`
    python3 -I "$HERE/fetch-debs.py" "$W/debs-next" "$HERE/next-debs.lock"
    for f in $(awk '!/^#/ {print $4}' "$HERE/next-debs.lock"); do
        cp "$W/debs-next/$f" "$SRC/stone/debs/"
    done
    # Droidian pins o=Droidian at 1002 (above 1000, so apt downgrades to the
    # 101 archive's versions). Pin exactly these versions higher.
    P=$SRC/stone/apt-prefs/etc/apt/preferences.d
    mkdir -p "$P"
    {
        echo "# stone: packages from Droidian's next snapshot (rootfs/next-debs.lock)."
        echo "# Droidian's 10-droidian pins o=Droidian at 1002; this keeps these versions."
        awk '!/^#/ {printf "\nPackage: %s\nPin: version %s\nPin-Priority: 1003\n", $1, $2}' "$HERE/next-debs.lock"
    } > "$P/50-stone-next"
    # stone's own builds (+stone, rootfs/patches/README.md) from the build
    # drive, checked against rootfs/stone-debs.lock, and the three addons'
    # packages from their repositories, checked against their locks.
    # stone.yaml installs them in one step after Droidian's packages, with the
    # final pin file: the next pins above, except for packages a +stone or
    # addon build replaces, then the +stone versions (1003), then the addons'
    # (1005, as each addon's installer pins its repository). (Until then the
    # next pins hold, so the later apt steps cannot move the next packages.)
    O=$SRC/stone/stone-debs
    mkdir -p "$O"
    awk '!/^#/ {print $3 "  " $4}' "$HERE/stone-debs.lock" | (cd "$W/debs-stone" && sha256sum -c --quiet -)
    for f in $(awk '!/^#/ {print $4}' "$HERE/stone-debs.lock"); do
        cp "$W/debs-stone/$f" "$O/"
    done
    ADDON_LOCKS="$HERE/graphics-addon-debs.lock $HERE/android-addon-debs.lock $HERE/pocketdesk-debs.lock"
    for pair in "$ADDON_REPO graphics-addon" "$ANDROID_ADDON_REPO android-addon" "$POCKETDESK_REPO pocketdesk"; do
        repo=${pair% *}; lock=$HERE/${pair#* }-debs.lock
        awk '!/^#/ {print $3 "  " $4}' "$lock" | (cd "$repo" && sha256sum -c --quiet -)
        for f in $(awk '!/^#/ {print $4}' "$lock"); do
            cp "$repo/$f" "$O/"
        done
    done
    {
        echo "# stone: packages from Droidian's next snapshot (rootfs/next-debs.lock)."
        echo "# Droidian's 10-droidian pins o=Droidian at 1002; this keeps these versions."
        # shellcheck disable=SC2086
        cat "$HERE/stone-debs.lock" $ADDON_LOCKS |
            awk '!/^#/ {print $1}' > "$W/tmp/own-packages"
        awk 'NR == FNR { own[$1] = 1; next }
             !/^#/ && !($1 in own) {printf "\nPackage: %s\nPin: version %s\nPin-Priority: 1003\n", $1, $2}' \
            "$W/tmp/own-packages" "$HERE/next-debs.lock"
        echo
        echo "# stone's own builds (rootfs/stone-debs.lock, rootfs/patches/README.md)."
        awk '!/^#/ {printf "\nPackage: %s\nPin: version %s\nPin-Priority: 1003\n", $1, $2}' "$HERE/stone-debs.lock"
        echo
        echo "# droidian-graphics-addon, droidian-android-addon and PocketDesk (rootfs/graphics-addon-debs.lock,"
        echo "# rootfs/android-addon-debs.lock, rootfs/pocketdesk-debs.lock), above the rest."
        # shellcheck disable=SC2086
        awk '!/^#/ {printf "\nPackage: %s\nPin: version %s\nPin-Priority: 1005\n", $1, $2}' $ADDON_LOCKS
    } > "$O/50-stone-next"
    RECIPE=stone/stone.yaml
else
    RECIPE=generated/droidian.yaml
fi

# Package cache (rootfs/apt-cache.sh): debos passes http_proxy on to
# fakemachine, debootstrap and apt; it is not written into the image.
# Off by default: releases.droidian.org answers files under debian/ with a
# relative redirect (Location: /file/<sha256>/<name>), and apt-cacher-ng 3.7.4
# takes "file" ... as a host name and fails ("503 Host not found") for files
# it has not cached yet (docs/roadmap-05-hardware.md item 2). STONE_APT_CACHE=1
# uses it anyway. Stopped again if started here.
PROXY_ENV=
if [ "${STONE_APT_CACHE:-0}" != 0 ]; then
    if [ -z "$(docker ps -q -f name='^stone-apt-cache$')" ]; then
        trap 'sh "$HERE/apt-cache.sh" stop' EXIT
    fi
    PROXY_ENV="-e http_proxy=$(sh "$HERE/apt-cache.sh" start)"
fi

LOG=$W/logs/$MODE-api$API-$(date +%Y%m%d-%H%M).log
echo "building $RECIPE, log $LOG${PROXY_ENV:+, ${PROXY_ENV#-e }}"
docker run --rm --name "stone-debos-$MODE" \
    --user "$(id -u):$(id -g)" --group-add "$(getent group kvm | cut -d: -f3)" \
    --device /dev/kvm $PROXY_ENV \
    -e TMPDIR=/scratch -v "$W/tmp:/scratch" \
    -v "$SRC:/recipes" -w /recipes \
    godebos/debos:latest --cpus=16 --memory=16G --scratchsize=60G "$RECIPE" \
    > "$LOG" 2>&1
if [ "$MODE" != upstream ]; then
    IMG=stone-droidian-rootfs.img
    [ "$MODE" = stone ] || IMG=stone-droidian-rootfs-release.img
    mkdir -p "$W/out"
    mv "$SRC/out/stone-droidian-rootfs.img" "$W/out/$IMG"
    # Droidian's build-configuration.sh writes 01proxy and polish.yaml
    # removes it; make sure the cache address never ships.
    if /usr/sbin/debugfs -R 'ls /etc/apt/apt.conf.d' "$W/out/$IMG" 2>/dev/null \
            | grep -q 01proxy; then
        echo "error: /etc/apt/apt.conf.d/01proxy left in the image" >&2
        exit 1
    fi
    if [ "$MODE" = release ]; then
        # Nothing personal: no ssh keys, no login key.
        for d in /etc/ssh /root/.ssh /home/droidian/.ssh; do
            if /usr/sbin/debugfs -R "ls $d" "$W/out/$IMG" 2>/dev/null \
                    | grep -Eq 'ssh_host_|authorized_keys'; then
                echo "error: ssh keys left in $d of the release image" >&2
                exit 1
            fi
        done
        if [ -n "$(/usr/sbin/debugfs -R 'cat /etc/machine-id' "$W/out/$IMG" 2>/dev/null)" ]; then
            echo "error: the release image has a machine ID" >&2
            exit 1
        fi
    fi
    (cd "$W/out" && sha256sum "$IMG" > "$IMG.sha256")
    if [ "$MODE" = stone ]; then
        # The phone's host key, for tools/phone (ssh before the first boot).
        echo "10.15.19.82 $(cut -d' ' -f1,2 "$S/etc/ssh/ssh_host_ed25519_key.pub")" > "$W/secrets/known_hosts"
    fi
    cat "$W/out/$IMG.sha256"
else
    ls -1 "$SRC/out"
fi
