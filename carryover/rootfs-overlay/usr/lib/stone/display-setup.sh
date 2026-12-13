#!/bin/sh
# Smooth 120 Hz on stone; runs before lightdm (stone-display-setup.service).
#
# 1. Mir's Android platform (graphics-android2.so.16, the system compositor's):
#    a build with tools/mir-android2-platform's patches is bind-mounted over
#    the packaged module. Without 0001, RealHwc2Wrapper::set() blocks after
#    every HWC present until the *previous* frame's present fence signals,
#    which Qualcomm's composer does a vsync late, so every frame costs two
#    vsyncs: 60 Hz on the 120 Hz panel (roadmap-hardware-2.md item 11). 0002
#    and 0003 let a refresh rate switched through the composer reach Mir,
#    Lomiri and apps without a display restart, 0004 stops screen capture
#    sessions leaking GPU memory (roadmap-release.md item 21). Until item 21
#    this was a one-instruction byte patch of the stock module (0001 only).
# 2. GPU: msm-adreno-tz sees the GPU ~60% busy while Lomiri scrolls (CPU, GPU
#    and the system compositor work one after another) and keeps it at its
#    lowest clock, 266 MHz, which takes ~16 ms per frame. mod_percent=200 makes
#    it count busy time double, so it ramps under that load and still drops
#    back when idle. (On Android, the QTI perf HAL raises the floors on touch.)
# 3. Refresh rate: if /etc/stone/refresh-rate says 60, switch the panel to its
#    60 Hz mode before the system compositor starts, so the session starts at
#    the saved rate. Later switches are live (stone-display.service). Default:
#    120 Hz.
# 4. System Settings > Brightness gets a "Refresh rate" section: a copy of the
#    stock page with a Loader for /usr/share/stone/settings/RefreshRate.qml is
#    bind-mounted over it.
# 5. Lomiri's QtMir.Application plugin (qml-module-qtmir0.1): a build with
#    tools/qtmir's two patches is bind-mounted over the packaged one. Without
#    them Lomiri deletes and rebinds textures Mir owns; with Wine's windows the
#    screen flashes to the wallpaper and Lomiri crashes (item 20). Lomiri
#    starts after lightdm, so after this.
# 6. The apps' Qt platform plugins (qtubuntu-android for Qt 5, qtubuntu-qt6):
#    builds with tools/qtubuntu's patch are bind-mounted over the packaged
#    ones. Without it every app takes its screen for 60 Hz, so on the 120 Hz
#    panel its animations run at twice their speed, and a refresh rate switch
#    never reaches it (item 21).
# 7. adbd: a build with tools/adbd's two patches is bind-mounted over the
#    packaged one. Without them adbd segfaults after an adb push (and the USB
#    gadget goes with it), and after a disconnect it never opens its USB
#    endpoints again (item 21). Not a display file, but mounted here with the
#    others, so the apt hook covers it too; adbd.service is ordered after this
#    unit (adbd.service.d/zz-stone-adbd-copy.conf).
# 8. Lomiri's and the system compositor's Mir (libmir1server.so.53) and qtmir's
#    server library (libqt5mir1server.so.1): builds with tools/mir1's and
#    tools/qtmir's patches 0003 and 0004 (from giuliac-ut) are bind-mounted
#    over the packaged ones. Mir no longer logs a line on every subsurface
#    frame (3600 a minute with a Wine game), keeps the state an X11 client
#    asks for while its window is mapped, and frees a screen capture
#    session's GPU memory; Lomiri no longer aborts when a window that
#    minimized itself is activated, and the shell's first state for a new
#    window no longer undoes a fullscreen its client set itself (item 21).
# Every copy is mounted only when the packaged file is the exact build the
# copy was made for; any other build (a package update) is left alone and
# logged.
LIB=/usr/lib/aarch64-linux-gnu/mir1/server-platform/graphics-android2.so.16
STOCK_SHA=146cf674cde6fe8590f8150b0f7120a17083e7ef32724be38f7752b30dbdb18b
LIB_COPY=/usr/lib/stone/mir/graphics-android2.so.16
LIB_COPY_SHA=ce1c1040632eaa6ea191e0361eeeb5984c4eb1475bceb0061bb0e26f6df50855
GPU=/sys/class/kgsl/kgsl-3d0/devfreq
RATE_FILE=/etc/stone/refresh-rate
PAGE=/usr/share/lomiri-system-settings/qml-plugins/brightness/PageComponent.qml
PAGE_STOCK_SHA=c7bd6ca81f0743aea02538ff33ba9b2ec6b25db5cc96d5b565b3485312404c42
PAGE_COPY=/usr/share/stone/settings/brightness-PageComponent.qml
QTMIR=/usr/lib/aarch64-linux-gnu/qt5/qml/QtMir.0.1/Application/libqtmirapplicationplugin.so
QTMIR_STOCK_SHA=0bca91be435c6fb754ceeea0dfc59f5c12cc1878367261c76c7d803891074516
QTMIR_COPY=/usr/lib/stone/qtmir/libqtmirapplicationplugin.so
QTMIR_COPY_SHA=9f37c44d4ea6f0fd0d2e4152d6a2b00d1db3d9f369a020f3114769f8ecd66fba
QPA5=/usr/lib/aarch64-linux-gnu/qt5/plugins/platforms/libqpa-ubuntumirclient.so
QPA5_STOCK_SHA=af0545bad0f3b815f0ce4a419f8e06ea8799a0f910d588b8a8962ca7ac12a372
QPA5_COPY=/usr/lib/stone/qtubuntu/qt5/libqpa-ubuntumirclient.so
QPA5_COPY_SHA=a4c482786b44be41dc0477bb6769b1c3d738ba374c09ac847967bfc16416ab38
QPA6=/usr/lib/aarch64-linux-gnu/qt6/plugins/platforms/libqpa-ubuntumirclient.so
QPA6_STOCK_SHA=433aff7edaffb80fba89bd67e9c0362d39c765a0c8cea3337b349e79423d17cf
QPA6_COPY=/usr/lib/stone/qtubuntu/qt6/libqpa-ubuntumirclient.so
QPA6_COPY_SHA=677ac93335c80df13bf919e31c34202136a4be3902bd9084e26ea79127572294
MIR1=/usr/lib/aarch64-linux-gnu/libmir1server.so.53
MIR1_STOCK_SHA=86fec11056878dfac0e04d69fc0b256d5e5148392cfa82f564fe53b056ffe863
MIR1_COPY=/usr/lib/stone/mir1/libmir1server.so.53
MIR1_COPY_SHA=1a34d94566502b27e2a5d8c46675ed8c1e8584e108a1e94e409f58f397c85a86
QTMIRSERVER=/usr/lib/aarch64-linux-gnu/libqt5mir1server.so.1
QTMIRSERVER_STOCK_SHA=0091f7ded4e3b8035bed7a3588cb54b0a1197d681ab6d59b69af3ec4aa041f46
QTMIRSERVER_COPY=/usr/lib/stone/qtmir/libqt5mir1server.so.1
QTMIRSERVER_COPY_SHA=c47cb42e7e3a6aadd17f48e9693a7416172751957d44d994c3aaa99e987174dd
ADBD=/usr/bin/adbd
ADBD_STOCK_SHA=794973fa9732ad1ec16d48f030907158857bcf6b79739d654e686848e84e8d4b
ADBD_COPY=/usr/lib/stone/adbd/adbd
ADBD_COPY_SHA=c8233e360569ae898383023370f26f9ae92a033e7de75b4231858b567da45859

log() { echo "stone-display-setup: $*"; }

sha() { sha256sum < "$1" | cut -d' ' -f1; }

# bind_copy NAME TARGET STOCK_SHA COPY COPY_SHA DONE_MESSAGE
# The copies live on the root filesystem (/usr/lib/stone), not in /run: a
# library bind-mounted from a noexec mount cannot be mapped executable.
bind_copy() {
    name=$1 target=$2 stock=$3 copy=$4 copy_sha=$5 done_msg=$6
    if mountpoint -q "$target"; then
        log "$name: already in place"
        return
    fi
    if [ ! -e "$target" ]; then
        log "$name: $target is not installed"
        return
    fi
    sum=$(sha "$target")
    if [ "$sum" != "$stock" ]; then
        log "$name: $target is not the build the copy was made for ($sum); left alone"
        return
    fi
    if [ -n "$copy_sha" ] && [ "$(sha "$copy")" != "$copy_sha" ]; then
        log "$name: $copy has the wrong checksum; not used"
        return
    fi
    mount --bind "$copy" "$target" && log "$name: $done_msg"
}

compositor() {
    bind_copy compositor "$LIB" "$STOCK_SHA" "$LIB_COPY" "$LIB_COPY_SHA" \
        "present-fence wait removed, live refresh rate switch"
}

gpu_governor() {
    i=0
    while [ ! -w "$GPU/mod_percent" ] && [ $i -lt 50 ]; do sleep 0.2; i=$((i + 1)); done
    if echo 200 > "$GPU/mod_percent" 2>/dev/null; then
        log "gpu: msm-adreno-tz mod_percent=200"
    else
        log "gpu: $GPU/mod_percent not available"
    fi
}

refresh_rate() {
    rate=$(cat "$RATE_FILE" 2>/dev/null)
    [ "$rate" = 60 ] || return 0
    # The composer comes up with the Android container; give it 30 s.
    i=0
    while [ $i -lt 60 ]; do
        if python3 -I /usr/lib/stone/display-mode.py set 60 >/dev/null 2>&1; then
            log "refresh rate: 60 Hz ($RATE_FILE)"
            return
        fi
        sleep 0.5; i=$((i + 1))
    done
    log "refresh rate: display config service not available; staying at 120 Hz"
}

settings_page() {
    bind_copy settings "$PAGE" "$PAGE_STOCK_SHA" "$PAGE_COPY" "" "refresh rate section added to Brightness"
}

qtmir_plugin() {
    bind_copy qtmir "$QTMIR" "$QTMIR_STOCK_SHA" "$QTMIR_COPY" "$QTMIR_COPY_SHA" "texture ownership fixes in place"
}

qt_platform_plugins() {
    bind_copy "qtubuntu (Qt 5)" "$QPA5" "$QPA5_STOCK_SHA" "$QPA5_COPY" "$QPA5_COPY_SHA" "apps get the panel's refresh rate"
    bind_copy "qtubuntu (Qt 6)" "$QPA6" "$QPA6_STOCK_SHA" "$QPA6_COPY" "$QPA6_COPY_SHA" "apps get the panel's refresh rate"
}

mir_server_libraries() {
    bind_copy mir1 "$MIR1" "$MIR1_STOCK_SHA" "$MIR1_COPY" "$MIR1_COPY_SHA" \
        "no log line per subsurface frame, X11 window state kept, capture memory freed"
    bind_copy "qtmir server" "$QTMIRSERVER" "$QTMIRSERVER_STOCK_SHA" "$QTMIRSERVER_COPY" "$QTMIRSERVER_COPY_SHA" \
        "minimize abort and first-state fullscreen fixes in place"
}

adbd_binary() {
    bind_copy adbd "$ADBD" "$ADBD_STOCK_SHA" "$ADBD_COPY" "$ADBD_COPY_SHA" "push crash and disconnect fixes in place"
}

# dpkg replaces a file by renaming a new one over it, and a rename onto a
# mount point fails (EBUSY): with these bind mounts in place, an upgrade of
# mir1-platform-graphics-android2-16, lomiri-system-settings,
# qml-module-qtmir0.1, qtubuntu-android, qtubuntu-qt6, libmir1server53,
# libqt5mir1server1 or adbd would abort.
# /etc/apt/apt.conf.d/99stone-update-fixups calls "unmount" before dpkg runs
# and "mounts" afterwards, which binds the copies again only when the newly
# installed files are still the builds they were made from. Running programs
# keep what they loaded until they restart.
unmount() {
    for f in "$LIB" "$PAGE" "$QTMIR" "$QPA5" "$QPA6" "$MIR1" "$QTMIRSERVER" "$ADBD"; do
        while mountpoint -q "$f"; do
            umount -l "$f" && log "unmounted the copy over $f"
        done
    done
}

case "${1:-boot}" in
boot)
    compositor
    gpu_governor
    refresh_rate
    settings_page
    qtmir_plugin
    qt_platform_plugins
    mir_server_libraries
    adbd_binary
    ;;
mounts)
    compositor
    settings_page
    qtmir_plugin
    qt_platform_plugins
    mir_server_libraries
    adbd_binary
    ;;
unmount)
    unmount
    ;;
*)
    echo "usage: $0 [boot|mounts|unmount]" >&2
    exit 1
    ;;
esac
exit 0
