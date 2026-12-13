#!/bin/sh
# stone-usbnet: a USB NCM gadget, so the computer can reach sshd at
# 10.15.19.82 (NetworkManager profile stone-usb on the phone, 10.15.19.100
# on the computer). The phone's own USB stack (Android's init.qcom.usb.rc) is
# emptied in /usr/lib/droid-vendor-overlay so it does not take the UDC.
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
    serial=stone
    for x in $(cat /proc/cmdline); do
        case "$x" in androidboot.serialno=*) serial=${x#*=} ;; esac
    done
    echo "$serial" > "$G/strings/0x409/serialnumber"
    echo stone-droidian > "$G/strings/0x409/manufacturer"
    echo usbnet > "$G/strings/0x409/product"
    echo ncm > "$G/configs/c.1/strings/0x409/configuration"
    echo 500 > "$G/configs/c.1/MaxPower"
    echo 02:00:5e:10:15:19 > "$G/functions/ncm.usb0/host_addr"
    echo 02:00:5e:10:15:82 > "$G/functions/ncm.usb0/dev_addr"
    ln -s "$G/functions/ncm.usb0" "$G/configs/c.1/"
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
echo "stone-usbnet: bound to $udc, interface $(cat $G/functions/ncm.usb0/ifname 2>/dev/null)"
