#!/bin/sh
# Wait (at most 60 s) until ofono's SIM manager on /ril_0 knows PinRequired.
# ofono2mm (ModemManager.service on Droidian) caches the SIM properties when it
# exports the modem. ofono briefly reports Present=false while it reads the SIM;
# cached then, ofono2mm marks the modem failed (SIM missing), and when the SIM
# appears its change handler raises KeyError 'PinRequired' and the modem stays
# failed until ofono2mm is restarted (docs/roadmap-05-hardware.md item 2).
# With no SIM at all this waits the full 60 s.
i=0
while [ $i -lt 120 ]; do
    p=$(dbus-send --system --print-reply --dest=org.ofono /ril_0 \
        org.ofono.SimManager.GetProperties 2>/dev/null)
    case "$p" in *'"PinRequired"'*) exit 0 ;; esac
    sleep 0.5
    i=$((i + 1))
done
echo "wait-ofono-sim: SIM state not settled after 60 s, starting anyway"
exit 0
