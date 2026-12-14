#!/bin/sh
# Wait (at most 30 s) until the Bluetooth UART belongs to the HAL's user.
# Android's ueventd resets /dev/ttyHS0 when the container starts, and the
# vendor's init.qcom.rc gives it back (chown bluetooth net_bt) only in its
# boot actions, after the HAL is already running. bluebinder turns Bluetooth
# on as soon as the HAL runs; in that gap the HAL got "Permission denied" on
# ttyHS0, died, and bluebinder hung until systemd's start timeout
# (docs/roadmap-05-hardware.md item 7).
i=0
# No 2>/dev/null: bluebinder.service (DevicePolicy=strict) may not open it.
while [ "$(stat -c %u /dev/ttyHS0)" != 1002 ]; do
    if [ $i -ge 60 ]; then
        echo "wait-bt-uart: /dev/ttyHS0 still not owned by the HAL user; starting anyway"
        exit 0
    fi
    sleep 0.5
    i=$((i + 1))
done
[ $i -gt 0 ] && echo "wait-bt-uart: /dev/ttyHS0 ready after $((i / 2)) s"
exit 0
