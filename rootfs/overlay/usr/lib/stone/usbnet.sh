#!/bin/sh
# stone-usbnet: a USB NCM gadget, so the computer can reach sshd at
# 10.15.19.82 (10.15.19.100 on the computer, see tools/phone), and MTP in the
# same configuration, so the computer sees the phone's files
# (docs/roadmap-05-hardware.md item 17). The phone's own USB stack (Android's
# init.qcom.usb.rc) is emptied in /usr/lib/droid-vendor-overlay so it does not
# take the UDC.
#
# MTP is kernel patch 0007's f_mtp ("mtp" function, /dev/mtp_usb), served by
# the user's mtp-server (+stone1: storage only while the session is unlocked).
# Droidian's own mtp-configfs would build a second gadget and take the UDC;
# it does nothing here, since /usr/lib/droidian/device/mtp-supported is absent.
#
# This script sets the address itself: NetworkManager leaves gadget interfaces
# unmanaged (85-nm-unmanaged.rules, DEVTYPE=gadget). The MAC addresses are
# random on every boot: kernel #21's u_ether_configfs.h (Qualcomm) refuses
# host_addr/dev_addr before the function is bound (ENODEV) and after (EBUSY),
# so the computer finds the interface by its USB strings, not by MAC.
set -u
CFG=/sys/kernel/config
G=$CFG/usb_gadget/stone
UDC_WANT=4e00000.dwc3

mountpoint -q "$CFG" || mount -t configfs none "$CFG"

if [ ! -d "$G" ]; then
    mkdir -p "$G/strings/0x409" "$G/configs/c.1/strings/0x409" "$G/functions/ncm.usb0"
    echo 0x1d6b > "$G/idVendor"        # Linux Foundation
    echo 0x0104 > "$G/idProduct"       # Multifunction Composite Gadget
    echo 0x0100 > "$G/bcdDevice"
    echo 0x0200 > "$G/bcdUSB"
    # Miscellaneous / Common / Interface Association: a composite device whose
    # functions (NCM) use interface association descriptors; Windows wants it
    echo 0xEF > "$G/bDeviceClass"
    echo 0x02 > "$G/bDeviceSubClass"
    echo 0x01 > "$G/bDeviceProtocol"
    serial=stone
    for x in $(cat /proc/cmdline); do
        case "$x" in androidboot.serialno=*) serial=${x#*=} ;; esac
    done
    echo "$serial" > "$G/strings/0x409/serialnumber"
    echo stone-droidian > "$G/strings/0x409/manufacturer"
    echo usbnet > "$G/strings/0x409/product"
    echo ncm+mtp > "$G/configs/c.1/strings/0x409/configuration"
    echo 500 > "$G/configs/c.1/MaxPower"
    ln -s "$G/functions/ncm.usb0" "$G/configs/c.1/"
    # After NCM, so that NCM keeps interfaces 0 and 1
    if mkdir "$G/functions/mtp.gs0" 2>/dev/null; then
        ln -s "$G/functions/mtp.gs0" "$G/configs/c.1/"
    else
        echo "stone-usbnet: no MTP function in this kernel"
    fi
fi

# The controller can come up a little after this unit starts. dummy_udc.0
# (CONFIG_USB_DUMMY_HCD) also registers, so prefer the real one by name.
i=0
while [ $i -lt 60 ]; do
    udc=""
    [ -e /sys/class/udc/$UDC_WANT ] && udc=$UDC_WANT
    [ -n "$udc" ] && break
    i=$((i + 1)); sleep 0.5
done
[ -n "$udc" ] || udc=$(ls /sys/class/udc | grep -v dummy | head -n 1)
[ -n "$udc" ] || { echo "stone-usbnet: no UDC"; exit 1; }

cur=$(cat "$G/UDC" 2>/dev/null)
[ "$cur" = "$udc" ] || echo "$udc" > "$G/UDC"
ifname=$(cat "$G/functions/ncm.usb0/ifname" 2>/dev/null)
[ -n "$ifname" ] || ifname=usb0
ip addr replace 10.15.19.82/24 dev "$ifname"
ip link set "$ifname" up
echo "stone-usbnet: bound to $udc, $ifname up as 10.15.19.82/24"
