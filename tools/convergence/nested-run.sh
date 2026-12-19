#!/bin/sh
# nested-run.sh: GNOME Shell nested beside Phosh, for the external desktop
# (docs/desktop-convergence.md). FuriLabs' start-externaldisplay environment,
# without their streamer: run it in the user session's environment.
#
#   NESTED_RES=1360x768@120 nested-run.sh
#
# NESTED_RES     the nested monitor's mode, WIDTHxHEIGHT[@RATE] (mutter's
#                default without it: 1920x1080@60)
# STONE_DESKTOP  the desktop/ directory next to this script, or else
#                /usr/share/stone-desktop (the stone-desktop package):
#                its bin/ goes first in PATH and its share/ first in
#                XDG_DATA_DIRS, for the shell and every app it starts. It
#                holds the launchers that differ on the external desktop
#                (Firefox with desktop pages); the phone's Phosh doesn't see
#                them.
HERE=$(dirname "$(readlink -f "$0")")
D=${STONE_DESKTOP:-$HERE/desktop}
[ -d "$D" ] || D=/usr/share/stone-desktop

export XDG_SESSION_TYPE=wayland
# 1 (FuriLabs' setting): the phone's D-Bus session, where Phosh owns the shell's
# names; stone-desktop gives it a session of its own and sets 0
export GNOME_SHELL_SKIP_DBUS=${GNOME_SHELL_SKIP_DBUS:-1}
export GNOME_SHELL_WAYLAND_SOCKET=wayland-1
export GNOME_SHELL_DISABLE_OSK=1
[ -n "$NESTED_RES" ] && export MUTTER_WAYLAND_NESTED_DISPLAY_RESOLUTION="$NESTED_RES"

if [ -d "$D" ]; then
  export PATH="$D/bin:$PATH"
  export XDG_DATA_DIRS="$D/share:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}"
fi

exec gnome-shell --wayland --nested
