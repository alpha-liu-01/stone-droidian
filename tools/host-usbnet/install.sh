#!/bin/sh
# The computer's end of the phone's USB network, connected by itself when the
# phone is plugged in (docs/desktop-convergence.md, "Start on connect"):
#   - 10-stone-usbnet.link names the phone's interface stoneusb0 (by its USB
#     strings; the phone's MAC changes on every boot);
#   - NetworkManager's stone-usb profile (10.15.19.100/24) is tied to
#     stoneusb0 and connects automatically, so stone-view can reach the phone
#     (and knock) as soon as it is plugged in.
# Run as yourself; it asks for sudo for the .link file. Then plug the phone in
# again (an interface that is up isn't renamed). Works on any systemd-udev
# system (a PC, or a board or tablet as the receiver, e.g. postmarketOS).
set -eu
HERE=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
sudo install -D -m 644 "$HERE/10-stone-usbnet.link" /etc/systemd/network/10-stone-usbnet.link
sudo udevadm control --reload
if nmcli -t -f NAME connection show | grep -qx stone-usb; then
    nmcli connection modify stone-usb connection.interface-name stoneusb0 \
        connection.autoconnect yes connection.autoconnect-priority 10
else
    nmcli connection add type ethernet con-name stone-usb ifname stoneusb0 \
        ipv4.method manual ipv4.addresses 10.15.19.100/24 ipv4.never-default yes \
        ipv6.method link-local connection.autoconnect yes connection.autoconnect-priority 10
fi
echo "done: plug the phone in again; it comes up as stoneusb0 with stone-usb (10.15.19.100)"
