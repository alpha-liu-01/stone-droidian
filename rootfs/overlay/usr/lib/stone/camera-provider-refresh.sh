#!/bin/sh
# stone: restart the camera provider each time the display composer (re)starts
# (docs/roadmap-05-hardware.md items 12 and 32).
#
# CamX, in the camera provider, takes a handle to the composer's DisplayConfig
# when the provider starts and calls SetCameraLaunchStatus on it at each camera
# open. The composer restarts with phosh (android-service@hwcomposer is bound to
# phosh.service) and at boot, after which that handle is dead: the next open
# aborts the provider ("Failed HIDL return status not checked"). A provider
# started after the composer has a live handle.
#
# Android's camera service (Andromeda) finds the host's provider only when it
# starts: after the provider restarts it reports no cameras until restarted.

H="lxc-attach -n android --clear-env --"
gp() { timeout 5 $H /system/bin/getprop "$1" 2>/dev/null; }

i=0
until [ "$(gp init.svc.vendor.qti.hardware.display.composer)" = running ] || [ $i -ge 60 ]; do
	sleep 0.5; i=$((i + 1))
done
# It registers IDisplayConfig once it runs
sleep 2

old=$(gp init.svc_debug_pid.vendor.camera-provider-2-4)
$H /system/bin/setprop ctl.restart vendor.camera-provider-2-4
i=0
while :; do
	new=$(gp init.svc_debug_pid.vendor.camera-provider-2-4)
	if [ -n "$new" ] && [ "$new" != "$old" ] && [ "$(gp init.svc.vendor.camera-provider-2-4)" = running ]; then
		break
	fi
	[ $i -ge 40 ] && { echo "camera provider did not come back (pid ${old:-none})"; exit 1; }
	sleep 0.5; i=$((i + 1))
done
echo "camera provider restarted (pid ${old:-none} -> $new)"

A="lxc-attach -P /var/lib/andromeda/lxc -n andromeda --clear-env --"
if [ "$(lxc-info -P /var/lib/andromeda/lxc -n andromeda -sH 2>/dev/null)" = RUNNING ]; then
	# Android's camera service looks the provider up once, at its start: wait
	# until the new provider has registered (CamX takes a few seconds)
	i=0
	until timeout 10 $H /system/bin/lshal 2>/dev/null | grep " Y android.hardware.camera.provider@2.4::ICameraProvider/legacy/0 " | grep -q " $new *\$"; do
		[ $i -ge 30 ] && { echo "camera provider did not register; Android's camera service left alone"; exit 1; }
		sleep 1; i=$((i + 1))
	done
	timeout 10 $A /system/bin/setprop ctl.restart cameraserver && echo "Android's camera service restarted"
fi
exit 0
