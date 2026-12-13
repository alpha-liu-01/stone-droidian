# Droidian for the Redmi Note 12 5G (stone)

Groundwork for running Droidian (Debian + Phosh on Halium) on the Redmi Note 12 5G, on the same Halium 14 base as the Ubuntu Touch port [stone-ut](../stone-ut).

Nothing here boots yet. Start with [docs/feasibility.md](docs/feasibility.md).

| Path | What |
|---|---|
| `docs/feasibility.md` | Whether Droidian can run with most features working, and the route |
| `kernel/` | Kernel patches and config from stone-ut (kernel `#21`), unchanged |
| `boot/` | stone-ut's Halium 14 initramfs and debug images, plus the first Droidian attempt's patches ([boot/README.md](boot/README.md)) |
| `carryover/` | stone-ut root filesystem files that also apply to Droidian, with what each needs changed ([carryover/README.md](carryover/README.md)) |
| `tools/` | `mkbootimg`, the ueventd-to-udev generator, the `libaudioclient` patcher, the MVNO APN helper |
| `licenses/` | Licences of the copied files: GPL-3.0 (stone-ut's own files), GPL-2.0 (kernel patches) |
