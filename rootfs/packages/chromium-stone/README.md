# chromium-stone

Chromium for stone's external desktop (`docs/desktop-convergence.md`, "Polishing 1"):
Chromium 156.0.8078.47, the version Droidian ships, cross-built for arm64 with a
hardware video decoder that reaches the phone's Android decoder through
droidmedia and libhybris.

- `droidmedia/droid_video_decoder.{h,cc}`: RooTitanium's decoder
  (GPL-3.0-or-later, `droidmedia/ORIGIN`), a `media::VideoDecoder` ahead of
  Chromium's software decoders that falls back to them when it refuses.
- `apply-droidmedia.sh`: puts it into a Chromium tree, with Droidian's
  `libdroidmedia` (static shim and headers) in `third_party/droidmedia`.
- `args.gn`: the GN arguments (arm64, Chromium's own sysroot and clang).
- `build.sh`: applies the decoder, `gn gen`, `autoninja`.
- `package.sh OUT_DIR`: the `chromium-stone` .deb from the finished build, put
  together with `dpkg-deb` on the build host (no source package: it's a cross
  build). Version from `changelog`; `control` has the dependencies, written by
  hand from `chrome`'s `NEEDED` list plus what it loads at run time
  (`libhybris-common1`, `libpulse0`, `libgtk-3-0t64`). The layout follows
  Chromium's own installer, in `/usr/lib/chromium-stone`, without
  `chrome-sandbox`.
- `chromium-stone`: the launcher, `/usr/bin/chromium-stone`. The external
  desktop's flags (X11, ANGLE on Vulkan, as `stone-desktop-chromium`), its own
  profile (`~/.config/chromium-stone`) and window class, and `--no-sandbox`:
  the decoder runs in the renderer, which has to load libhybris and reach
  Android's media service over binder. `STONE_CHROMIUM_SANDBOX=1` keeps the
  sandbox, and video is then decoded in software.
- `chromium-stone.desktop`: "Chromium (hardware video)", beside Debian's
  Chromium.
- The GPU copy (+stone2; `docs/desktop-convergence.md`, "The GPU copy"): the
  decoder writes into Android graphic buffers, imported into the GPU as
  dma-bufs and copied there into RGBA images, so no frame goes through the
  CPU. The X11 platform accepts dma-bufs without a GBM device only with
  `STONE_DMABUF_IMPORT` (the launcher sets it); `apply-droidmedia.sh` patches
  `ui/ozone/platform/x11` and the Ozone backing factory for it, import only.
  For testing: `STONE_DROIDMEDIA_GPU=0` uses the CPU path,
  `STONE_DROIDMEDIA_FPS` sets the frame rate declared to the decoder (default
  60 on the GPU path, 30 if refused), `STONE_DROIDMEDIA_HOLD=1` keeps each
  decoder buffer until the GPU has run its copy (+stone2's behaviour, which
  overran droidmedia's queue), `RT_DROIDMEDIA=0` (RooTitanium's) turns
  hardware decoding off.

Build and package (about 75 minutes on 28 cores):

```
./build.sh              # chrome, with chrome_crashpad_handler
./package.sh $STONE_BUILD/chromium/pkg
```

The source: depot_tools, and a `.gclient` for the tag with arm64 hooks (the
sysroot), in `$STONE_BUILD/chromium`:

```
solutions = [{"name": "src",
  "url": "https://chromium.googlesource.com/chromium/src.git@refs/tags/156.0.8078.47",
  "managed": False, "custom_vars": {"checkout_pgo_profiles": False, "checkout_nacl": False}}]
target_os = ["linux"]
target_cpu = ["arm64"]
```

then `gclient sync --no-history --shallow --nohooks` and `gclient runhooks`.
`droidmedia-sysroot/` holds `/usr/include/droidmedia/*.h` and
`/usr/lib/aarch64-linux-gnu/libdroidmedia.a` from the phone's
`libdroidmedia-dev`.
