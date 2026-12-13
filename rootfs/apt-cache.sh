#!/bin/sh
# Local package cache for the rootfs build: apt-cacher-ng in a container, its
# cache on the build drive. rootfs/build.sh starts it and stops it again.
#
#   sh rootfs/apt-cache.sh start    build the image if needed, start, print the proxy URL
#   sh rootfs/apt-cache.sh stop
#   sh rootfs/apt-cache.sh status   cache size and hit counts
#
# The port is published on the docker bridge address only (not on the LAN):
# the debos container reaches it there, and fakemachine's VM through that.
set -eu

HERE=$(cd "$(dirname "$0")" && pwd)
W=${STONE_BUILD:-/run/media/alpha/YMTC/stone-droidian-build}
C=$W/apt-cache
NAME=stone-apt-cache
IMAGE=stone-apt-cacher-ng
BRIDGE=$(docker network inspect bridge -f '{{(index .IPAM.Config 0).Gateway}}')
URL=http://$BRIDGE:3142

case ${1:-start} in
start)
    mkdir -p "$C/data" "$C/log"
    docker image inspect "$IMAGE" >/dev/null 2>&1 || \
        docker build -q -t "$IMAGE" "$HERE/apt-cache" >/dev/null
    if [ -z "$(docker ps -q -f name="^$NAME\$")" ]; then
        docker rm -f "$NAME" >/dev/null 2>&1 || true
        docker run -d --rm --name "$NAME" --user "$(id -u):$(id -g)" \
            -p "$BRIDGE:3142:3142" -v "$C:/cache" "$IMAGE" >/dev/null
        i=0
        until [ "$(curl -s -o /dev/null -w '%{http_code}' "$URL/" || true)" != 000 ]; do
            i=$((i + 1)); [ $i -lt 30 ] || { docker logs "$NAME" >&2; exit 1; }
            sleep 1
        done
    fi
    echo "$URL"
    ;;
stop)
    docker stop "$NAME" >/dev/null 2>&1 || true
    ;;
status)
    du -sh "$C/data" 2>/dev/null || echo "no cache yet"
    # apt-cacher.log: time|I|bytes|... fetched upstream, time|O|bytes|... served
    [ -f "$C/log/apt-cacher.log" ] && awk -F'|' '
        $2 == "I" {in_ += $3} $2 == "O" {out += $3}
        END {printf "fetched from the internet %.0f MB, served to builds %.0f MB\n", in_ / 1e6, out / 1e6}' \
        "$C/log/apt-cacher.log"
    docker ps -f name="^$NAME\$" --format '{{.Names}} running, {{.Ports}}'
    ;;
*)
    echo "usage: $0 start|stop|status" >&2; exit 2 ;;
esac
