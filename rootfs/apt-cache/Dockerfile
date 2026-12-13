# apt-cacher-ng for the rootfs build (rootfs/apt-cache.sh). The cache lives on
# the build drive, bind-mounted at /cache; the container runs as the calling user.
FROM ubuntu:24.04
RUN apt-get update \
 && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends apt-cacher-ng \
 && rm -rf /var/lib/apt/lists/* \
 && chmod -R a+rX /etc/apt-cacher-ng
EXPOSE 3142
ENTRYPOINT ["/usr/sbin/apt-cacher-ng", "-c", "/etc/apt-cacher-ng", \
            "ForeGround=1", "Port=3142", "BindAddress=0.0.0.0", \
            "CacheDir=/cache/data", "LogDir=/cache/log", \
            "PidFile=/tmp/acng.pid", "SocketPath=/tmp/acng.socket"]
