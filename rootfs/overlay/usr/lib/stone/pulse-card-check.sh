#!/bin/sh
# stone: run after PulseAudio starts (pulseaudio.service ExecStartPost). An
# instance started while the desktop session was going down came up, now and
# then, with the built-in card's profile active but no sink or source on it,
# so the null sink became the default output (docs/roadmap-05-hardware.md
# item 32). Loading the profile again makes them; then make them the defaults.
i=0
until pactl info >/dev/null 2>&1 || [ $i -ge 20 ]; do
	sleep 0.5; i=$((i + 1))
done
pactl list short sinks | grep -q "[[:space:]]sink\.primary[[:space:]]" && exit 0

echo "the built-in card has no sink: loading its profile again"
pactl set-card-profile alsa_card.stone off
pactl set-card-profile alsa_card.stone HiFi
sleep 1
if pactl list short sinks | grep -q "[[:space:]]sink\.primary[[:space:]]"; then
	pactl set-default-sink sink.primary
	pactl set-default-source source.primary
	echo "sink.primary and source.primary back as the defaults"
else
	echo "still no sink on the built-in card"
fi
exit 0
