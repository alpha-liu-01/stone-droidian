#!/bin/sh
# stone-gpu-governor: let the GPU's governor ramp up for 120 Hz
# (docs/roadmap-05-hardware.md item 24, from stone-ut).
#
# msm-adreno-tz saw the GPU about 60 % busy while the UI scrolled and kept it
# at 266-390 MHz, too slow for a frame every 8.3 ms. Its mod_percent (10-1000,
# default 100) scales the busy time it sees; at 200 the GPU ramps to 700 MHz
# under load and still drops back to 266 MHz when idle. A test app went from
# about 90 to 114 fps at 120 Hz. mobile-power-saver leaves this governor alone
# (devfreq-blacklist), since every governor change resets mod_percent to 100.
D=/sys/class/devfreq/5900000.qcom,kgsl-3d0
i=0
while [ ! -w "$D/mod_percent" ] && [ $i -lt 60 ]; do
    i=$((i + 1)); sleep 0.5
done
if [ ! -w "$D/mod_percent" ]; then
    echo "stone-gpu-governor: no $D/mod_percent (governor: $(cat "$D/governor" 2>/dev/null))"
    exit 0
fi
echo 200 > "$D/mod_percent"
echo "stone-gpu-governor: mod_percent $(cat "$D/mod_percent")"
