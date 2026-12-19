#!/bin/sh
# Put the droidmedia video decoder into a Chromium tree (rootfs/packages/chromium-stone/README.md).
#
#   apply-droidmedia.sh CHROMIUM_SRC DROIDMEDIA_DIR
#
# DROIDMEDIA_DIR has include/droidmedia/*.h and lib/libdroidmedia.a, from
# Droidian's libdroidmedia-dev (arm64). The shim is static and needs only
# dlopen/dlsym/abort/__assert_fail from glibc, so it links against Chromium's
# own arm64 sysroot; libdroidmedia.so and the Android libraries are loaded at
# run time through libhybris.
#
# The decoder (droidmedia/droid_video_decoder.{h,cc}) is RooTitanium's
# (GPL-3.0-or-later, see droidmedia/ORIGIN), written for Qt WebEngine's
# Chromium 122/140. Like RooTitanium's own apply-droidmedia.sh, this copies it
# in, renames the APIs Chromium >= 140 renamed, adds it to media/filters and
# puts it ahead of the software decoders in DefaultDecoderFactory: if its
# Initialize() refuses (no droidmedia, codec not offered, the hardware busy),
# DecoderSelector goes on to the software ones.
#
# Idempotent.
set -eu
HERE=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
CR=$1
DM=$2
[ -f "$CR/chrome/VERSION" ] || { echo "not a Chromium tree: $CR"; exit 1; }
[ -f "$DM/lib/libdroidmedia.a" ] || { echo "no $DM/lib/libdroidmedia.a"; exit 1; }

# droidmedia: headers and the static shim, with a GN config
mkdir -p "$CR/third_party/droidmedia/include" "$CR/third_party/droidmedia/lib"
cp "$DM"/include/droidmedia/*.h "$CR/third_party/droidmedia/include/"
cp "$DM/lib/libdroidmedia.a" "$CR/third_party/droidmedia/lib/"
cat > "$CR/third_party/droidmedia/BUILD.gn" <<'EOF'
# stone-droidian: Droidian's libdroidmedia (static shim; the Android side is
# loaded at run time through libhybris)
config("droidmedia_config") {
  include_dirs = [ "include" ]
  libs = [
    "//third_party/droidmedia/lib/libdroidmedia.a",
    "dl",
  ]
}
EOF

# the decoder, with Chromium >= 140's names
cp "$HERE/droidmedia/droid_video_decoder.cc" "$HERE/droidmedia/droid_video_decoder.h" "$CR/media/filters/"
sed -i -e 's/->data_size()/->size()/g' \
       -e 's/VideoFrame::kYPlane/VideoFrame::kY/g' \
       -e 's/VideoFrame::kUPlane/VideoFrame::kU/g' \
       -e 's/VideoFrame::kVPlane/VideoFrame::kV/g' \
       -e 's/buffer->data()/buffer->first(buffer->size()).data()/g' \
    "$CR/media/filters/droid_video_decoder.cc" "$CR/media/filters/droid_video_decoder.h"
# Chromium's clang plugin wants raw_ptr<> for pointer members; these two point
# at the decoder that owns the bridge and at droidmedia's codec (a C struct)
sed -i -e 's|^#include "base/memory/ref_counted.h"|#include "base/memory/raw_ptr_exclusion.h"\n&|' \
       -e 's|^\( *\)DroidVideoDecoder\* decoder_ GUARDED_BY|\1RAW_PTR_EXCLUSION DroidVideoDecoder* decoder_ GUARDED_BY|' \
       -e 's|^\( *\)_DroidMediaCodec\* codec_ = nullptr;|\1RAW_PTR_EXCLUSION _DroidMediaCodec* codec_ = nullptr;|' \
    "$CR/media/filters/droid_video_decoder.h"

python3 - "$CR" <<'PY'
import sys
cr = sys.argv[1]

# media/filters/BUILD.gn: the sources, beside the other optional decoders
p = cr + '/media/filters/BUILD.gn'
s = open(p).read()
if 'droid_video_decoder' not in s:
    vpx = '''  if (media_use_libvpx) {
    sources += [
      "vpx_video_decoder.cc",
      "vpx_video_decoder.h",
    ]
    deps += [ "//third_party/libvpx" ]
  }
'''
    ours = '''
  # stone-droidian: hardware video decoding through droidmedia (libhybris),
  # RooTitanium's decoder
  if (is_linux && current_cpu == "arm64") {
    sources += [
      "droid_video_decoder.cc",
      "droid_video_decoder.h",
    ]
    configs += [ "//third_party/droidmedia:droidmedia_config" ]
    deps += [ "//third_party/libyuv" ]
  }
'''
    assert vpx in s, 'libvpx block not found in media/filters/BUILD.gn'
    s = s.replace(vpx, vpx + ours, 1)
    open(p, 'w').write(s)
    print('media/filters/BUILD.gn: wired')

# DefaultDecoderFactory: ours ahead of the software decoders
p = cr + '/media/renderers/default_decoder_factory.cc'
s = open(p).read()
if 'DroidVideoDecoder' not in s:
    inc = '#include "media/filters/decrypting_video_decoder.h"'
    assert inc in s, 'include anchor not found'
    s = s.replace(inc, inc + '''
#if BUILDFLAG(IS_LINUX) && defined(ARCH_CPU_ARM64)
#include "media/filters/droid_video_decoder.h"
#endif''', 1)
    vpx = '''#if BUILDFLAG(ENABLE_LIBVPX)
  video_decoders->push_back(std::make_unique<OffloadingVpxVideoDecoder>());
#endif'''
    ours = '''#if BUILDFLAG(IS_LINUX) && defined(ARCH_CPU_ARM64)
  // stone-droidian: the phone's hardware decoder through droidmedia, ahead of
  // the software decoders; if Initialize() refuses, DecoderSelector goes on
  if (DroidVideoDecoder::PlatformSupported()) {
    video_decoders->push_back(std::make_unique<DroidVideoDecoder>());
  }
#endif

'''
    assert vpx in s, 'libvpx anchor in the factory not found'
    s = s.replace(vpx, ours + vpx, 1)
    open(p, 'w').write(s)
    print('default_decoder_factory.cc: wired')

# stone-droidian's GPU copy (droidmedia/droid_video_decoder.cc, "The GPU
# copy"): the decoder gets the renderer's GPU access, and its target the GPU
# client libraries
s = open(p).read()
if 'std::make_unique<DroidVideoDecoder>()' in s:
    s = s.replace('std::make_unique<DroidVideoDecoder>()',
                  'std::make_unique<DroidVideoDecoder>(gpu_factories)', 1)
    open(p, 'w').write(s)
    print('default_decoder_factory.cc: GPU factories passed')
p = cr + '/media/filters/BUILD.gn'
s = open(p).read()
old = '''    configs += [ "//third_party/droidmedia:droidmedia_config" ]
    deps += [ "//third_party/libyuv" ]'''
new = '''    configs += [ "//third_party/droidmedia:droidmedia_config" ]
    deps += [
      "//gpu/command_buffer/client",
      "//gpu/command_buffer/client:raster_interface",
      "//gpu/command_buffer/common",
      "//third_party/libyuv",
    ]'''
if old in s:
    s = s.replace(old, new, 1)
    open(p, 'w').write(s)
    print('media/filters/BUILD.gn: GPU client deps')

# The X11 platform imports dma-bufs only through a GBM device, which this phone
# hasn't (Adreno through KGSL, no DRM render node). With STONE_DMABUF_IMPORT
# set (the launcher sets it) and no GBM device, the GPU process accepts
# dma-buf handles anyway and wraps them as they are; Vulkan imports them
# (VK_EXT_external_memory_dma_buf, VK_EXT_image_drm_format_modifier). Import
# only: allocations still need GBM, so they go to the other backings as before.
def patch(path, old, new, marker):
    s = open(path).read()
    if marker in s:
        return
    assert s.count(old) == 1, 'anchor not found in ' + path
    s = s.replace(old, new, 1)
    if '#include <stdlib.h>' not in s:  # getenv
        i = s.index('#include ')
        j = s.index('\n', i) + 1
        s = s[:j] + '\n#include <stdlib.h>\n' + s[j:]
    open(path, 'w').write(s)
    print(path[len(cr) + 1:] + ': dma-buf import without GBM')

patch(cr + '/ui/ozone/platform/x11/ozone_platform_x11.cc',
      '''    if (has_initialized_gpu() &&
        ui::GBMSupportX11::GetInstance()->has_gbm_device()) {''',
      '''    // stone-droidian: dma-buf import without a GBM device
    if (has_initialized_gpu() &&
        (ui::GBMSupportX11::GetInstance()->has_gbm_device() ||
         getenv("STONE_DMABUF_IMPORT"))) {''',
      'stone-droidian: dma-buf import without a GBM device')
patch(cr + '/ui/ozone/platform/x11/x11_surface_factory.cc',
      '''    gfx::NativePixmapHandle handle) {
  scoped_refptr<gfx::NativePixmapDmaBuf> pixmap;
  auto buffer = ui::GBMSupportX11::GetInstance()->CreateBufferFromHandle(''',
      '''    gfx::NativePixmapHandle handle) {
  // stone-droidian: no GBM device, but STONE_DMABUF_IMPORT: the dma-buf as it
  // is, for Vulkan to import
  if (!ui::GBMSupportX11::GetInstance()->has_gbm_device() &&
      getenv("STONE_DMABUF_IMPORT")) {
    return base::MakeRefCounted<gfx::NativePixmapDmaBuf>(size, format,
                                                         std::move(handle));
  }
  scoped_refptr<gfx::NativePixmapDmaBuf> pixmap;
  auto buffer = ui::GBMSupportX11::GetInstance()->CreateBufferFromHandle(''',
      'stone-droidian: no GBM device, but STONE_DMABUF_IMPORT')
patch(cr + '/gpu/command_buffer/service/shared_image/ozone_image_backing_factory.cc',
      '''  if (!factory->CanCreateNativePixmapForFormat(format)) {
    return false;
  }''',
      '''  // stone-droidian: without GBM on X11 nothing can be allocated here, but a
  // client's dma-buf can still be imported (STONE_DMABUF_IMPORT)
  if (!factory->CanCreateNativePixmapForFormat(format) &&
      !(gmb_type == gfx::NATIVE_PIXMAP && getenv("STONE_DMABUF_IMPORT"))) {
    return false;
  }''',
      'stone-droidian: without GBM on X11')
PY
echo "droidmedia decoder in $CR"
