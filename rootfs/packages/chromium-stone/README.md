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
