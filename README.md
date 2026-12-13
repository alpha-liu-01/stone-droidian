# Droidian for the Redmi Note 12 5G (stone)

Groundwork for running Droidian (Debian + Phosh on Halium) on the Redmi Note 12 5G, on the same Halium 14 base as the Ubuntu Touch port [stone-ut](../stone-ut).

Nothing here has booted yet. Start with [docs/feasibility.md](docs/feasibility.md). Each stage of its route has its own notes: [stage 1, the root filesystem image](docs/roadmap-01-rootfs.md); [stage 2, the boot image](docs/roadmap-02-boot.md).

| Path | What |
|---|---|
| `docs/feasibility.md` | Whether Droidian can run with most features working, and the route |
| `rootfs/` | Stage 1: builds the Droidian api34 root filesystem image (`sh rootfs/build.sh`; docker, `/dev/kvm`, no root; packages cached locally by `rootfs/apt-cache.sh`) |
| `kernel/` | Kernel patches and config from stone-ut (kernel `#21`), unchanged |
| `boot/` | Stage 2: the boot images, kernel `#21` with an init that builds Droidian's mount layout, plus debug images and an off-device test (`sh boot/build.sh`, `sh boot/test.sh`; [boot/README.md](boot/README.md)) |
| `carryover/` | stone-ut root filesystem files that also apply to Droidian, with what each needs changed ([carryover/README.md](carryover/README.md)) |
| `tools/` | `phone` (ssh over the USB gadget), `mkbootimg`, the ueventd-to-udev generator, the `libaudioclient` patcher, the MVNO APN helper |
| `licenses/` | Licences of the copied files: GPL-3.0 (stone-ut's own files), GPL-2.0 (kernel patches) |
