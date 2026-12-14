#!/bin/sh
# Give the Bluetooth controller the same address on every boot
# (docs/roadmap-05-hardware.md item 7; from stone-ut).
#
# The vendor HAL (android.hardware.bluetooth@1.0-impl-qti) takes the address
# from the file named by ro.vendor.bt.bdaddr_path, else from
# persist.vendor.service.bdroid.bdaddr or the modem's NV storage, and writes
# what it used back into the property. The property and the modem copy hold
# the same bytes in opposite order, and under Ubuntu Touch the address came
# out byte-reversed on some boots. BlueZ keeps pairings per adapter address,
# so paired devices then seemed forgotten.
#
# The vendor init overlay (droid-vendor-overlay/etc/init/stone-bt-bdaddr.rc)
# sets ro.vendor.bt.bdaddr_path to /data/vendor/bluetooth/bdaddr. This writes
# that file with the one canonical address, kept in /var/lib/stone/bt-bdaddr.
# The canonical address is taken once: from an existing bdaddr file, else from
# the address bluebinder_post.sh recorded for BlueZ on an earlier boot
# (/var/lib/bluetooth/board-address, the controller's address as shown), else
# nothing (first boot: the HAL picks one, and the next boot keeps it).
STATE=/var/lib/stone/bt-bdaddr
DIR=/android/data/vendor/bluetooth
FILE=$DIR/bdaddr
valid() { echo "$1" | grep -Eq '^([0-9a-f]{2}:){5}[0-9a-f]{2}$'; }
log() { echo "stone-bt-address: $*"; }

addr=$(tr 'A-F' 'a-f' < "$STATE" 2>/dev/null)
if ! valid "$addr"; then
    addr=$(head -c 17 "$FILE" 2>/dev/null | tr 'A-F' 'a-f')
    valid "$addr" || addr=$(head -c 17 /var/lib/bluetooth/board-address 2>/dev/null | tr 'A-F' 'a-f')
    if ! valid "$addr"; then
        log "no address recorded yet; the HAL picks one this boot"
        exit 0
    fi
    mkdir -p "$(dirname "$STATE")"
    printf '%s\n' "$addr" > "$STATE"
    log "canonical address $addr stored"
fi

if [ ! -d "$DIR" ]; then
    log "$DIR missing; leaving the HAL's own choice"
    exit 0
fi
printf '%s\n' "$addr" > "$FILE.new" && mv "$FILE.new" "$FILE"
chown 1002:1002 "$FILE"    # AID_BLUETOOTH
chmod 0644 "$FILE"
log "HAL address file holds $addr"
