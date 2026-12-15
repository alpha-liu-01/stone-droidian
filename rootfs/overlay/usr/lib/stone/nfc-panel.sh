#!/bin/sh
# stone-nfc-panel: hide Settings' NFC panel on units without an NFC chip
# (docs/roadmap-05-hardware.md item 21).
#
# Droidian's gnome-control-center shows its NFC panel ("Enable NFC Server",
# which runs systemctl enable --now nfcd) on every device. On a unit without
# a chip nfcd does not start (nfcd.service.d/zz-stone-nfc-hw.conf), so the
# switch did nothing. Settings skips a panel whose gnome-<name>-panel.desktop
# GIO cannot load, and GIO treats a Hidden=true entry earlier in
# XDG_DATA_DIRS (/usr/local/share before /usr/share) as deleted. The chip's
# node (see zz-stone-nfc-hw.conf) exists from the kernel driver's probe on.
F=/usr/local/share/applications/gnome-nfc-panel.desktop
for n in /dev/st21nfc /dev/nq-nci /dev/nfc-nci; do
    if [ -e "$n" ]; then
        rm -f "$F"
        exit 0
    fi
done
mkdir -p "${F%/*}"
cat > "$F" <<EOT
# Written by /usr/lib/stone/nfc-panel.sh: this unit has no NFC chip.
[Desktop Entry]
Type=Application
Name=NFC
Hidden=true
EOT
