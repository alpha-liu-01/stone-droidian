// RooTitanium — decodifica video hardware su SailfishOS via droidmedia.
// Copyright (C) 2026 RootGPT. SPDX-License-Identifier: GPL-3.0-or-later

#include "media/filters/droid_video_decoder.h"

#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <iterator>

#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/task/bind_post_task.h"
#include "base/synchronization/waitable_event.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "components/viz/common/gpu/raster_context_provider.h"
#include "components/viz/common/resources/shared_image_format.h"
#include "gpu/command_buffer/client/client_shared_image.h"
#include "gpu/command_buffer/client/context_support.h"
#include "gpu/command_buffer/client/raster_interface.h"
#include "gpu/command_buffer/client/shared_image_interface.h"
#include "gpu/command_buffer/common/shared_image_usage.h"
#include "media/video/gpu_video_accelerator_factories.h"
#include "ui/gfx/gpu_memory_buffer_handle.h"
#include "ui/gfx/native_pixmap_handle.h"
#include "media/base/decoder_buffer.h"
#include "media/base/decoder_status.h"
#include "media/base/limits.h"
#include "media/base/video_frame.h"
#include "media/base/video_util.h"
#include "third_party/libyuv/include/libyuv.h"

extern "C" {
#include "droidmedia.h"
#include "droidmediacodec.h"
#include "droidmediaconstants.h"
}

namespace media {

namespace {

// Percorso della libreria ANDROID, non di una .so glibc: si carica solo con il
// linker di libhybris. Sta nel namespace hybris di ogni porting con droid-hal.
constexpr char kHybrisCommon[] = "libhybris-common.so.1";
constexpr char kDroidMedia[] = "libdroidmedia.so";

// stone-droidian: Decode() calls, for the GPU copy's log
std::atomic<int> g_decodes{0};
base::TimeDelta g_decode_gap_sum;
base::TimeTicks g_last_decode;
int g_decode_gaps = 0;

// L'unico valore OMX che siamo costretti a cablare: droidmedia non lo espone
// tra le sue costanti, ma e' standard AOSP e diversi vendor lo usano.
constexpr int kOmxYuv420PackedSemiPlanar = 0x27;

// ⭐ I numeri dei color format NON si cablano: cambiano tra vendor e versioni
// della HAL. Droidmedia li fa dire al device, ed e' l'unica fonte che non
// mente. Si interroga una volta per processo, e solo DOPO che
// PlatformSupported() ha dato l'ok (prima nessuna chiamata droidmedia e' lecita).
const DroidMediaColourFormatConstants& ColourConstants() {
  static const DroidMediaColourFormatConstants c = [] {
    DroidMediaColourFormatConstants tmp;
    memset(&tmp, 0, sizeof(tmp));
    droid_media_colour_format_constants_init(&tmp);
    return tmp;
  }();
  return c;
}

// Il campo che leggiamo si chiama hal_format e, a seconda del vendor, porta un
// OMX_COLOR_* oppure un HAL_PIXEL_FORMAT_*. Interroghiamo quindi anche questa
// seconda tabella: due dei suoi formati hanno i piani in ordine INVERTITO
// (NV21 = VU invece di UV, YV12 = V prima di U) e scambiarli darebbe un video
// con i colori ribaltati, non un errore visibile nei log.
const DroidMediaPixelFormatConstants& PixelConstants() {
  static const DroidMediaPixelFormatConstants c = [] {
    DroidMediaPixelFormatConstants tmp;
    memset(&tmp, 0, sizeof(tmp));
    droid_media_pixel_format_constants_init(&tmp);
    return tmp;
  }();
  return c;
}

// Come sono disposti in memoria i piani che il codec ci consegna.
enum class PlaneLayout {
  kUnsupported,  // formati tiled/proprietari: libyuv non li sa leggere
  kSemiPlanar,   // NV12: Y poi UV interlacciati
  kSemiPlanarVU, // NV21: come sopra ma V e U scambiati
  kPlanar,       // I420: Y poi U poi V
  kPlanarVU,     // YV12: Y poi V poi U
};

PlaneLayout LayoutFor(int color_format) {
  const DroidMediaColourFormatConstants& c = ColourConstants();
  // Il confronto con 0 va escluso: un campo che droidmedia non ha risolto resta
  // a zero, e senza questa guardia un color_format 0 combacerebbe con tutti.
  auto is = [color_format](int known) {
    return known != 0 && color_format == known;
  };
  if (is(c.OMX_COLOR_FormatYUV420SemiPlanar) ||
      is(c.QOMX_COLOR_FormatYUV420PackedSemiPlanar32m) ||
      color_format == kOmxYuv420PackedSemiPlanar) {
    return PlaneLayout::kSemiPlanar;
  }
  if (is(c.OMX_COLOR_FormatYUV420Planar) ||
      is(c.OMX_COLOR_FormatYUV420PackedPlanar)) {
    return PlaneLayout::kPlanar;
  }
  const DroidMediaPixelFormatConstants& p = PixelConstants();
  auto is_hal = [color_format](int known) {
    return known != 0 && color_format == known;
  };
  if (is_hal(p.HAL_PIXEL_FORMAT_YCrCb_420_SP)) {
    return PlaneLayout::kSemiPlanarVU;
  }
  if (is_hal(p.HAL_PIXEL_FORMAT_YV12)) {
    return PlaneLayout::kPlanarVU;
  }
  // Qui finiscono i tile proprietari (il 64x32Tile2m8ka di Qualcomm, i formati
  // MediaTek): libyuv non li tratta e un de-tiling scritto a mano sarebbe
  // codice non verificabile su hardware che non abbiamo. Meglio dire di no.
  return PlaneLayout::kUnsupported;
}

// 🔴 La larghezza che il vendor dichiara NON e' sempre lo stride (12/10).
// Misurato con una sonda sull'X10 III (Qualcomm), VP9 854x480: dichiara
// buffer=856x480, ma le righe sono lunghe 864 byte; letto a 856 ogni riga
// scivola di 8 pixel e il video esce a strisce diagonali. Sullo stesso chip
// l'H.264 dichiara invece 864 (giusto), sul POCO (MediaTek) i buffer sono
// compatti: ogni vendor fa a modo suo. droidmedia esporra' lo stride vero solo
// dalla versione di agosto 2026 (commit 81db5a7b), che sui device non c'e', e
// gst-droid indovina con allineamenti fissi (128 per l'NV12 Qualcomm: qui
// darebbe 896, sbagliato anche quello).
// Quindi lo chiediamo ai pixel: fra gli stride possibili (il dichiarato e la
// larghezza allineata a 16..256, purche' ci stiano nel buffer) vince quello che
// rende piu' simili le righe adiacenti. Uno stride sbagliato fa scorrere ogni
// riga di qualche pixel rispetto alla precedente e la differenza esplode
// (misurato: 0,8 contro 8,3 di media). L'altezza dichiarata invece e' giusta:
// il colore comincia proprio a stride x altezza (verificato a 606/608 righe).
struct StimaStride {
  int stride;
  bool decisa;  // falsa su un fotogramma piatto (nero): si riprova al prossimo
};

StimaStride StimaStrideLuma(const uint8_t* y, size_t size, int dichiarato,
                            int slice_height, int w, int h) {
  int candidati[6] = {dichiarato};
  int n = 1;
  for (int a : {16, 32, 64, 128, 256}) {
    const int s = (w + a - 1) / a * a;
    if (std::find(candidati, candidati + n, s) == candidati + n) {
      candidati[n++] = s;
    }
  }
  const int passo = std::max(1, w / 256);
  float migliore = -1, secondo = -1;
  int scelto = dichiarato;
  for (int i = 0; i < n; ++i) {
    const int s = candidati[i];
    if (s < w || static_cast<size_t>(s) * slice_height * 3 / 2 > size) {
      continue;
    }
    int64_t somma = 0;
    int campioni = 0;
    for (int k = 0; k < 48; ++k) {
      const size_t r = static_cast<size_t>(k) * (h - 2) / 47;
      const uint8_t* a = y + r * s;
      const uint8_t* b = a + s;
      for (int c = 0; c < w; c += passo, ++campioni) {
        somma += std::abs(a[c] - b[c]);
      }
    }
    const float punteggio = static_cast<float>(somma) / std::max(1, campioni);
    // A parita' resta il dichiarato (e' il primo dei candidati).
    if (migliore < 0 || punteggio < migliore) {
      secondo = migliore;
      migliore = punteggio;
      scelto = s;
    } else if (secondo < 0 || punteggio < secondo) {
      secondo = punteggio;
    }
  }
  const bool decisa =
      secondo < 0 || (secondo > migliore * 1.5f && secondo - migliore > 2.0f);
  return {scelto, decisa};
}

}  // namespace

// static
bool DroidVideoDecoder::PlatformSupported() {
  // Calcolata una volta per processo: se qui rispondiamo "no", nessuno tocchera'
  // mai una funzione droidmedia, e quindi il shim non potra' mai abortire.
  static const bool supported = [] {
    // Interruttore per il collaudo: RT_DROIDMEDIA=0 spegne la decodifica
    // hardware LASCIANDO IDENTICO il resto del motore. Serve per l'unico
    // confronto onesto possibile — stesso binario, decoder acceso o spento —
    // quando si deve capire se un sintomo viene da noi o da altro (18/09).
    if (const char* env = getenv("RT_DROIDMEDIA")) {
      if (env[0] == '0') {
        LOG(INFO) << "droidmedia: spento da RT_DROIDMEDIA=0, resto in software";
        return false;
      }
    }
    // Passo 1: libhybris c'e'? Su un porting nativo (senza HAL Android) no.
    void* hybris = dlopen(kHybrisCommon, RTLD_LAZY);
    if (!hybris) {
      DVLOG(1) << "droidmedia: " << kHybrisCommon << " assente, resto in software";
      return false;
    }
    // Passo 2: espone il linker Android?
    using AndroidDlopen = void* (*)(const char*, int);
    using AndroidDlsym = void* (*)(void*, const char*);
    auto android_dlopen =
        reinterpret_cast<AndroidDlopen>(dlsym(hybris, "android_dlopen"));
    auto android_dlsym =
        reinterpret_cast<AndroidDlsym>(dlsym(hybris, "android_dlsym"));
    if (!android_dlopen || !android_dlsym) {
      DVLOG(1) << "droidmedia: libhybris senza android_dlopen/dlsym";
      return false;
    }
    // Passo 3: la libreria Android si carica davvero?
    void* handle = android_dlopen(kDroidMedia, RTLD_NOW);
    if (!handle) {
      DVLOG(1) << "droidmedia: " << kDroidMedia << " non caricabile";
      return false;
    }
    // Passo 4: i simboli che useremo esistono in QUESTA versione di droidmedia.
    // I porting vecchi possono averne di meno, e il shim aborterebbe.
    static constexpr const char* kNeeded[] = {
        "droid_media_codec_is_supported", "droid_media_codec_create_decoder",
        "droid_media_codec_set_data_callbacks", "droid_media_codec_set_callbacks",
        "droid_media_codec_start", "droid_media_codec_stop",
        "droid_media_codec_destroy", "droid_media_codec_queue",
        "droid_media_codec_flush", "droid_media_codec_drain",
        "droid_media_codec_get_output_info",
        "droid_media_colour_format_constants_init",
        "droid_media_pixel_format_constants_init",
        "droid_media_codec_get_supported_color_formats",
    };
    for (const char* sym : kNeeded) {
      if (!android_dlsym(handle, sym)) {
        DVLOG(1) << "droidmedia: manca il simbolo " << sym << ", resto in software";
        return false;
      }
    }
    return true;
  }();
  return supported;
}

namespace {
// Fascia di risoluzione: le richieste di MediaCapabilities arrivano a decine
// (YouTube ne fa 18 per video), ma al chip interessa solo il formato massimo.
int FasciaRisoluzione(int width, int height) {
  const int64_t area = static_cast<int64_t>(width) * height;
  if (area <= 1920 * 1088) return 0;
  if (area <= 2560 * 1440) return 1;
  if (area <= 3840 * 2160) return 2;
  return 3;
}
constexpr int kLatoFascia[4][2] = {
    {1920, 1080}, {2560, 1440}, {3840, 2160}, {7680, 4320}};
}  // namespace

// static
bool DroidVideoDecoder::IsHardwareCodecSupported(VideoCodec codec) {
  if (!PlatformSupported()) {
    return false;
  }
  const char* mime = AndroidMimeForCodec(codec);
  if (!mime || !*mime) {
    return false;
  }
  DroidMediaCodecMetaData meta;
  memset(&meta, 0, sizeof(meta));
  meta.type = mime;
  meta.width = 1920;
  meta.height = 1080;
  meta.fps = 30;
  meta.flags = static_cast<DroidMediaCodecFlags>(
      DROID_MEDIA_CODEC_HW_ONLY | DROID_MEDIA_CODEC_NO_MEDIA_BUFFER);
  return droid_media_codec_is_supported(&meta, /*encoder=*/false);
}

// static
bool DroidVideoDecoder::IsHardwareConfigSupported(VideoCodec codec,
                                                  int width,
                                                  int height) {
  if (!IsHardwareCodecSupported(codec)) {
    return false;
  }
  const int fascia = FasciaRisoluzione(width, height);
  // Cache per processo: 0 = non ancora chiesto, 1 = si', 2 = no.
  static std::atomic<uint8_t> cache[static_cast<int>(VideoCodec::kMaxValue) + 1]
                                   [4];
  std::atomic<uint8_t>& voce = cache[static_cast<int>(codec)][fascia];
  const uint8_t noto = voce.load();
  if (noto) {
    return noto == 1;
  }
  DroidMediaCodecDecoderMetaData meta;
  memset(&meta, 0, sizeof(meta));
  meta.parent.type = AndroidMimeForCodec(codec);
  meta.parent.width = kLatoFascia[fascia][0];
  meta.parent.height = kLatoFascia[fascia][1];
  meta.parent.fps = 30;
  meta.parent.flags = static_cast<DroidMediaCodecFlags>(
      DROID_MEDIA_CODEC_HW_ONLY | DROID_MEDIA_CODEC_NO_MEDIA_BUFFER);
  DroidMediaCodec* prova = droid_media_codec_create_decoder(&meta);
  const bool si = prova != nullptr;
  if (prova) {
    droid_media_codec_destroy(prova);
  }
  voce.store(si ? 1 : 2);
  LOG(INFO) << "droidmedia: " << GetCodecName(codec) << " fino a "
            << kLatoFascia[fascia][0] << "x" << kLatoFascia[fascia][1]
            << (si ? " in hardware" : " NON in hardware");
  return si;
}

// static
const char* DroidVideoDecoder::AndroidMimeForCodec(VideoCodec codec) {
  switch (codec) {
    case VideoCodec::kH264:
      return "video/avc";
    case VideoCodec::kHEVC:
      return "video/hevc";
    case VideoCodec::kVP8:
      return "video/x-vnd.on2.vp8";
    case VideoCodec::kVP9:
      return "video/x-vnd.on2.vp9";
    case VideoCodec::kAV1:
      // Volutamente NON provato: sui device dove l'AV1 hardware non c'e'
      // (il POCO M4 Pro per esempio) is_supported risponderebbe no comunque,
      // e dove c'e' va verificato prima di prometterlo.
      return "";
    default:
      return "";
  }
}

DroidVideoDecoder::DroidVideoDecoder(GpuVideoAcceleratorFactories* gpu_factories)
    : gpu_factories_(gpu_factories) {}

DroidVideoDecoder::~DroidVideoDecoder() {
  Teardown();
}

VideoDecoderType DroidVideoDecoder::GetDecoderType() const {
  // Sotto c'e' davvero MediaCodec di Android: riusiamo il tipo esistente invece
  // di aggiungerne uno nuovo, cosi' non si tocca l'enum ne' gli istogrammi UKM.
  return VideoDecoderType::kMediaCodec;
}

bool DroidVideoDecoder::NeedsBitstreamConversion() const {
  // H.264/HEVC arrivano in formato AVCC dal demuxer MP4; MediaCodec vuole i
  // NAL in Annex-B. Chromium fa la conversione per noi se rispondiamo true.
  return needs_bitstream_conversion_;
}

bool DroidVideoDecoder::CanReadWithoutStalling() const {
  return true;
}

int DroidVideoDecoder::GetMaxDecodeRequests() const {
  // MediaCodec e' a pipeline: tenerlo alimentato serve, ma senza esagerare
  // perche' ogni buffer in volo e' memoria del vendor.
  return 4;
}

bool DroidVideoDecoder::AvviaCodec(const VideoDecoderConfig& config) {
  DroidMediaCodecDecoderMetaData meta;
  memset(&meta, 0, sizeof(meta));
  meta.parent.type = AndroidMimeForCodec(config.codec());
  meta.parent.width = config.coded_size().width();
  meta.parent.height = config.coded_size().height();
  use_gpu_ = GpuPathPossible();  // stone-droidian: decides fps and flags below
  meta.parent.fps = 30;  // indicativo: il vendor lo usa solo per dimensionare
  // stone-droidian: with graphic-buffer output Qualcomm's decoder clocks
  // itself for the declared rate (measured with 720p60: 30 declared, ~32 fps
  // after the first seconds; 60 declared, 60 fps in most runs, ~42 in some).
  // So the GPU path asks for 60, and 30 if the hardware refuses that (beside
  // the stream's encoder, 1080p60 doesn't fit). STONE_DROIDMEDIA_FPS forces it.
  const char* fps_env = getenv("STONE_DROIDMEDIA_FPS");
  if (fps_env) {
    meta.parent.fps = atoi(fps_env);
  } else if (use_gpu_ && fps_ != 30) {
    meta.parent.fps = 60;
  }
  // stone-droidian: without NO_MEDIA_BUFFER the decoder writes into Android
  // graphic buffers (droidmedia's buffer queue), for the GPU copy.
  meta.parent.flags = static_cast<DroidMediaCodecFlags>(
      DROID_MEDIA_CODEC_HW_ONLY |
      (use_gpu_ ? 0 : DROID_MEDIA_CODEC_NO_MEDIA_BUFFER));

  // extra_data = SPS/PPS per H.264, codec-private per VP9.
  if (!config.extra_data().empty()) {
    meta.codec_data.size = config.extra_data().size();
    meta.codec_data.data = const_cast<uint8_t*>(config.extra_data().data());
  }

  // ⭐ Il rifiuto che rende la cosa portabile: e' il DEVICE a dire se sa fare
  // questo codec. Niente elenchi cablati da noi.
  if (!droid_media_codec_is_supported(&meta.parent, /*encoder=*/false)) {
    LOG(INFO) << "droidmedia: il device non supporta questo codec, resto in software";
    return false;
  }

  // ⭐ Rifiuto ANTICIPATO: chiediamo al device quali formati di uscita sa
  // produrre questo decoder e, se non ce n'e' nemmeno uno che sappiamo
  // convertire, ci togliamo di mezzo subito. Cosi' DecoderSelector scende sul
  // software prima ancora che il codec esista, invece di scoprirlo al primo
  // frame con un video gia' fermo (e' la lezione del 18/09). Se la lista
  // arrivasse vuota non concludiamo niente: decidera' il primo frame.
  uint32_t formats[32];
  const unsigned int n = droid_media_codec_get_supported_color_formats(
      &meta.parent, /*encoder=*/0, formats, std::size(formats));
  if (n > 0) {
    bool uno_buono = false;
    for (unsigned int i = 0; i < n && !uno_buono; ++i) {
      uno_buono = LayoutFor(static_cast<int>(formats[i])) != PlaneLayout::kUnsupported;
    }
    if (!uno_buono) {
      LOG(WARNING) << "droidmedia: nessuno dei " << n
                   << " formati di uscita e' convertibile, resto in software";
      return false;
    }
  }

  codec_ = droid_media_codec_create_decoder(&meta);
  if (!codec_) {
    LOG(ERROR) << "droidmedia: create_decoder ha rifiutato (vendor occupato?)";
    return false;
  }

  DroidMediaCodecCallbacks cb;
  memset(&cb, 0, sizeof(cb));
  cb.signal_eos = &DroidVideoDecoder::OnSignalEos;
  cb.error = &DroidVideoDecoder::OnError;
  cb.size_changed = &DroidVideoDecoder::OnSizeChanged;
  // Il `data` dei callback e' il Ponte, non `this`: e' lui a sapere se siamo
  // ancora vivi quando il vendor chiama.
  ponte_ = base::MakeRefCounted<Ponte>(this);
  droid_media_codec_set_callbacks(codec_, &cb, ponte_.get());

  DroidMediaCodecDataCallbacks data_cb;
  memset(&data_cb, 0, sizeof(data_cb));
  // Lambda senza cattura: si converte nel puntatore a funzione con la firma
  // esatta che droidmedia pretende, e siccome e' scritta dentro un metodo
  // membro puo' chiamare il nostro statico privato.
  data_cb.data_available = [](void* user, DroidMediaCodecData* encoded) {
    DroidVideoDecoder::OnDataAvailable(user, encoded);
  };
  droid_media_codec_set_data_callbacks(codec_, &data_cb, ponte_.get());

  if (use_gpu_) {
    DroidMediaBufferQueue* queue = droid_media_codec_get_buffer_queue(codec_);
    if (!queue) {
      GpuPathFailed("no buffer queue");
      Teardown();
      return AvviaCodec(config);  // the CPU path: use_gpu_ is false now
    }
    DroidMediaBufferQueueCallbacks qcb;
    memset(&qcb, 0, sizeof(qcb));
    qcb.buffer_created = &DroidVideoDecoder::OnBufferCreated;
    qcb.frame_available = &DroidVideoDecoder::OnFrameAvailable;
    qcb.buffers_released = &DroidVideoDecoder::OnBuffersReleased;
    // The data pointer must not be null: droidmedia skips every callback then.
    droid_media_buffer_queue_set_callbacks(queue, &qcb, ponte_.get());
    LOG(INFO) << "droidmedia: GPU copy (graphic buffers to the GPU)";
    if (!feeder_) {
      feeder_ = base::ThreadPool::CreateSequencedTaskRunner(
          {base::MayBlock(), base::TaskPriority::USER_BLOCKING,
           base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN});
    }
  }
  feeder_mode_ = use_gpu_;

  if (!droid_media_codec_start(codec_)) {
    LOG(ERROR) << "droidmedia: start fallito";
    Teardown();
    if (use_gpu_ && !fps_env && meta.parent.fps == 60) {
      LOG(INFO) << "droidmedia: again at 30 fps declared";
      fps_ = 30;
      const bool ok = AvviaCodec(config);
      fps_ = 0;
      return ok;
    }
    return false;
  }

  return true;
}

void DroidVideoDecoder::Initialize(const VideoDecoderConfig& config,
                                   bool low_delay,
                                   CdmContext* cdm_context,
                                   InitCB init_cb,
                                   const OutputCB& output_cb,
                                   const WaitingCB& waiting_cb) {
  task_runner_ = base::SequencedTaskRunner::GetCurrentDefault();
  weak_self_ = weak_factory_.GetWeakPtr();

  auto fail = [&init_cb](DecoderStatus status) {
    // Rifiuto pulito: DecoderSelector passera' al decoder successivo, cioe' al
    // software. E' il nostro unico modo di degradare, e va usato sempre.
    std::move(init_cb).Run(status);
  };

  if (config.is_encrypted() || cdm_context) {
    fail(DecoderStatus::Codes::kUnsupportedEncryptionMode);
    return;
  }
  if (!PlatformSupported()) {
    fail(DecoderStatus::Codes::kUnsupportedConfig);
    return;
  }
  const char* mime = AndroidMimeForCodec(config.codec());
  if (!mime || !*mime) {
    fail(DecoderStatus::Codes::kUnsupportedCodec);
    return;
  }

  // Traccia del ciclo di vita: su YouTube il flusso e' adattivo e Chromium
  // reinizializza il decoder a ogni cambio di qualita'. E' li' che il video si
  // bloccava (18/09), quindi questi passaggi vanno visti.
  LOG(INFO) << "droidmedia: Initialize " << GetCodecName(config.codec()) << " "
            << config.coded_size().ToString()
            << (codec_ ? " (RICONFIGURA: c'era gia' un codec)" : " (primo avvio)");

  Teardown();  // reinizializzazione a caldo: MediaCodec non si riconfigura.

  if (!AvviaCodec(config)) {
    fail(DecoderStatus::Codes::kFailedToCreateDecoder);
    return;
  }

  broken_.store(false, std::memory_order_relaxed);
  drained_.store(false, std::memory_order_relaxed);
  config_ = config;
  output_cb_ = output_cb;
  needs_bitstream_conversion_ =
      (config.codec() == VideoCodec::kH264 || config.codec() == VideoCodec::kHEVC);
  {
    base::AutoLock lock(size_lock_);
    coded_size_ = config.coded_size();
  }


  std::move(init_cb).Run(DecoderStatus::Codes::kOk);
}

void DroidVideoDecoder::Teardown() {
  const base::TimeTicks t0 = base::TimeTicks::Now();
  const bool c_era = codec_ != nullptr;
  if (codec_ && feeder_mode_) {
    // stone-droidian: a feeder task may be blocked in droid_media_codec_queue;
    // drain() wakes it (flush() wouldn't), then the feeder is waited for, so
    // nothing touches the codec once it's destroyed.
    droid_media_codec_drain(codec_);
    WaitForFeeder();
  }
  feeder_mode_ = false;
  if (ponte_) {
    // Prima si scollega (aspettando l'eventuale callback in corso), poi si
    // chiude il codec: in quest'ordine nessun fotogramma in volo puo' trovare
    // un decoder a meta' distruzione. L'ordine inverso sarebbe la corsa che
    // faceva fallire il fullscreen.
    ponte_->Scollega();
    ponte_.reset();
  }
  const base::TimeTicks t1 = base::TimeTicks::Now();
  if (codec_) {
    droid_media_codec_stop(codec_);
    droid_media_codec_destroy(codec_);
    codec_ = nullptr;
  }
  if (c_era) {
    // Quanto costa chiudere: la transizione di fullscreen su YouTube ha una
    // tolleranza di poche centinaia di ms, e questo e' l'unico nostro lavoro
    // che ci finisce dentro.
    LOG(INFO) << "droidmedia: Teardown in "
              << (base::TimeTicks::Now() - t0).InMilliseconds() << " ms (scollega "
              << (t1 - t0).InMilliseconds() << " ms, chiusura codec "
              << (base::TimeTicks::Now() - t1).InMilliseconds()
              << " ms), frame consegnati " << consegnati_;
  }
}

void DroidVideoDecoder::Decode(scoped_refptr<DecoderBuffer> buffer,
                               DecodeCB decode_cb) {
  if (!codec_) {
    std::move(decode_cb).Run(DecoderStatus::Codes::kFailed);
    return;
  }
  // Il vendor ha segnalato un errore, o ci ha consegnato un formato che non
  // sappiamo convertire. Dichiararlo QUI e' cio' che permette alla pipeline di
  // scendere sul decoder software: se tacessimo, il video resterebbe fermo per
  // sempre su un decoder che non produce un fotogramma (incidente del 18/09).
  if (broken_.load(std::memory_order_relaxed)) {
    std::move(decode_cb).Run(DecoderStatus::Codes::kPlatformDecodeFailure);
    return;
  }

  if (feeder_mode_) {
    // stone-droidian: the GPU path queues from the feeder (see the header).
    {
      const base::TimeTicks t = base::TimeTicks::Now();
      if (!g_last_decode.is_null()) {
        g_decode_gap_sum += t - g_last_decode;
        if (++g_decode_gaps == 600) {
          LOG(INFO) << "droidmedia: GPU copy input: mean gap between Decode() "
                    << g_decode_gap_sum.InMillisecondsF() / 600 << " ms, "
                    << pending_decodes_.size() << " pending";
          g_decode_gap_sum = base::TimeDelta();
          g_decode_gaps = 0;
        }
      }
      g_last_decode = t;
    }
    const uint64_t id = next_decode_id_++;
    pending_decodes_[id] = std::move(decode_cb);
    auto done = base::BindOnce(&DroidVideoDecoder::FeedDone, weak_self_,
                               decode_generation_, id);
    // As a number: the binder won't take a pointer to droidmedia's opaque
    // type. Teardown waits for the feeder before the codec goes.
    const uintptr_t codec = reinterpret_cast<uintptr_t>(codec_);
    if (buffer->end_of_stream()) {
      drained_.store(true, std::memory_order_relaxed);
      feeder_->PostTaskAndReply(
          FROM_HERE,
          base::BindOnce(
              [](uintptr_t c) {
                droid_media_codec_drain(reinterpret_cast<_DroidMediaCodec*>(c));
              },
              codec),
          std::move(done));
      return;
    }
    feeder_->PostTaskAndReply(
        FROM_HERE,
        base::BindOnce(
            [](uintptr_t c, scoped_refptr<DecoderBuffer> buffer) {
              DroidMediaCodecData data;
              memset(&data, 0, sizeof(data));
              data.data.size = buffer->data_size();
              data.data.data = const_cast<uint8_t*>(buffer->data());
              data.ts = buffer->timestamp().InMicroseconds();
              data.decoding_ts = data.ts;
              data.sync = buffer->is_key_frame();
              auto* held = new scoped_refptr<DecoderBuffer>(buffer);
              DroidMediaBufferCallbacks bcb;
              memset(&bcb, 0, sizeof(bcb));
              bcb.data = held;
              bcb.ref = [](void*) {};
              bcb.unref = [](void* d) {
                delete static_cast<scoped_refptr<DecoderBuffer>*>(d);
              };
              droid_media_codec_queue(reinterpret_cast<_DroidMediaCodec*>(c),
                                      &data, &bcb);
            },
            codec, buffer),
        std::move(done));
    return;
  }

  if (buffer->end_of_stream()) {
    // drain() fa uscire dal decoder i frame ancora dentro: arriveranno per la
    // solita strada (data_available), e signal_eos chiudera' il giro.
    // 🔴 Dopo un drain il codec NON torna operativo con un flush: resta muto
    // per sempre (misurato il 18/09: drain+flush => 0 frame, drain+ricreazione
    // => 40 frame su 40). Ce lo segniamo, e al prossimo Reset lo ricreiamo.
    droid_media_codec_drain(codec_);
    drained_.store(true, std::memory_order_relaxed);
    std::move(decode_cb).Run(DecoderStatus::Codes::kOk);
    return;
  }

  ++g_decodes;
  DroidMediaCodecData data;
  memset(&data, 0, sizeof(data));
  data.data.size = buffer->data_size();
  data.data.data = const_cast<uint8_t*>(buffer->data());
  // In INGRESSO droidmedia vuole microsecondi (e li converte lui per
  // MediaCodec). In USCITA invece riconsegna nanosecondi: l'asimmetria e'
  // verificata, vedi OnDataAvailable.
  data.ts = buffer->timestamp().InMicroseconds();
  data.decoding_ts = data.ts;
  data.sync = buffer->is_key_frame();

  // 🔴 NON passare nullptr come terzo argomento: droidmedia lo dereferenzia e il
  // processo muore di SIGSEGV. Riprodotto fuori da Chromium il 18/09, in venti
  // righe di C: con nullptr segfault alla PRIMA queue(), con callback valide i
  // frame escono. E' questo che uccideva il renderer.
  //
  // Le callback servono anche a cosa dovevano servire: tengono in vita il
  // DecoderBuffer finche' il vendor non lo rilascia, il che chiude il punto
  // debole del "ciclo di vita del buffer" segnato nel NOTE.
  auto* trattenuto = new scoped_refptr<DecoderBuffer>(buffer);
  DroidMediaBufferCallbacks bcb;
  memset(&bcb, 0, sizeof(bcb));
  bcb.data = trattenuto;
  bcb.ref = [](void*) {};  // il ref ce l'abbiamo gia': lo teniamo fino alla unref
  bcb.unref = [](void* d) { delete static_cast<scoped_refptr<DecoderBuffer>*>(d); };
  droid_media_codec_queue(codec_, &data, &bcb);
  std::move(decode_cb).Run(DecoderStatus::Codes::kOk);
}

void DroidVideoDecoder::Reset(base::OnceClosure closure) {
  LOG(INFO) << "droidmedia: Reset (codec " << (codec_ ? "presente" : "assente")
            << ", frame consegnati finora " << consegnati_ << ")";
  if (feeder_mode_) {
    // stone-droidian: drain to wake the feeder, abort what it hadn't queued,
    // and start a new codec (a drained one stays silent).
    if (codec_) {
      droid_media_codec_drain(codec_);
      WaitForFeeder();
    }
    AbortPendingDecodes();
    Teardown();
    if (!AvviaCodec(config_)) {
      LOG(ERROR) << "droidmedia: no codec after Reset, the software decoder";
      broken_.store(true, std::memory_order_relaxed);
    }
    drained_.store(false, std::memory_order_relaxed);
    std::move(closure).Run();
    return;
  }
  if (drained_.load(std::memory_order_relaxed)) {
    // Il flusso era finito (fine video, o fine di un segmento su YouTube) e ora
    // si riparte: qui il flush non basta, il codec va ricreato da zero.
    Teardown();
    if (!AvviaCodec(config_)) {
      LOG(ERROR) << "droidmedia: ricreazione dopo drain fallita, passo al software";
      broken_.store(true, std::memory_order_relaxed);
    }
    drained_.store(false, std::memory_order_relaxed);
  } else if (codec_) {
    droid_media_codec_flush(codec_);
  }
  std::move(closure).Run();
}

// static — ATTENZIONE: gira sul thread del loop di droidmedia, non su una
// sequence di Chromium. Tutto quello che tocca Chromium va rimbalzato.
void DroidVideoDecoder::OnDataAvailable(void* data, void* encoded_raw) {
  auto* ponte = static_cast<Ponte*>(data);
  auto* encoded = static_cast<DroidMediaCodecData*>(encoded_raw);
  if (!ponte || !encoded || !encoded->data.data || encoded->data.size <= 0) {
    return;
  }
  ponte->Con([encoded](DroidVideoDecoder* self) {

  DroidMediaCodecMetaData info;
  DroidMediaRect crop;
  memset(&info, 0, sizeof(info));
  memset(&crop, 0, sizeof(crop));
  droid_media_codec_get_output_info(self->codec_, &info, &crop);

  // info.width/height sono le dimensioni del BUFFER dichiarate dal vendor:
  // l'altezza vale da altezza di slice, la larghezza solo come primo candidato
  // per lo stride (vedi StimaStrideLuma). crop e' la parte davvero visibile,
  // che e' cio' che consegniamo a Chromium.
  int stride = static_cast<int>(info.width);
  const int slice_height = static_cast<int>(info.height);
  const gfx::Size visible(crop.right - crop.left, crop.bottom - crop.top);
  if (stride <= 0 || slice_height <= 0 || visible.IsEmpty()) {
    return;
  }

  // Una riga sola, al primo frame: e' l'unico modo di sapere che cosa emette
  // davvero il decoder di QUESTO vendor. Senza il numero, diagnosticare da
  // remoto un device che non abbiamo in mano e' impossibile.
  static std::atomic<bool> gia_detto{false};
  if (!gia_detto.exchange(true)) {
    LOG(INFO) << "droidmedia: primo frame — hal_format=" << info.hal_format
              << " buffer=" << info.width << "x" << info.height
              << " crop=(" << crop.left << "," << crop.top << ")-(" << crop.right
              << "," << crop.bottom << ")";
  }

  const PlaneLayout layout = LayoutFor(info.hal_format);
  if (layout == PlaneLayout::kUnsupported) {
    // Una volta sola, ma col NUMERO: senza quello, su un device che non
    // abbiamo in mano non si puo' capire quale formato ci abbia mandato.
    LOG(ERROR) << "droidmedia: color format " << info.hal_format
               << " non convertibile con libyuv, ripiego sul software";
    self->broken_.store(true, std::memory_order_relaxed);
    return;
  }

  // Lo stride si stima dai pixel finche' un fotogramma non da' un verdetto
  // netto, poi resta fisso per quella geometria (rifatto se cambia).
  const gfx::Size geometria(info.width, info.height);
  if (self->stride_per_ != geometria) {
    self->stride_per_ = geometria;
    self->stride_deciso_ = 0;
  }
  if (self->stride_deciso_ > 0) {
    stride = self->stride_deciso_;
  } else {
    const StimaStride stima = StimaStrideLuma(
        static_cast<const uint8_t*>(encoded->data.data),
        static_cast<size_t>(encoded->data.size), stride, slice_height,
        crop.right, crop.bottom);
    stride = stima.stride;
    if (stima.decisa) {
      self->stride_deciso_ = stride;
      LOG(INFO) << "droidmedia: stride " << stride << " (dichiarato "
                << info.width << ", buffer di " << encoded->data.size
                << " byte)";
    }
  }

  // Il vendor deve averci dato almeno un 4:2:0 intero: senza questo controllo
  // un buffer corto ci farebbe leggere fuori dalla sua memoria.
  const size_t attesa =
      static_cast<size_t>(stride) * slice_height * 3 / 2;
  if (static_cast<size_t>(encoded->data.size) < attesa) {
    LOG(ERROR) << "droidmedia: buffer di " << encoded->data.size
               << " byte, ne servono " << attesa << ": lo scarto";
    self->broken_.store(true, std::memory_order_relaxed);
    return;
  }

  scoped_refptr<VideoFrame> frame = VideoFrame::CreateFrame(
      PIXEL_FORMAT_I420, visible, gfx::Rect(visible), visible,
      // 🔴 NANOsecondi, non micro: droidmedia ACCETTA microsecondi in ingresso
      // ma RESTITUISCE nanosecondi in uscita. Misurato il 18/09 con una sonda:
      // frame inviato con ts=33333 us, riconsegnato con ts=33333000. Letto come
      // microsecondi, ogni frame arriva a Chromium mille volte piu' avanti nel
      // tempo: il player crede di aver passato la fine e si pianta dopo pochi
      // fotogrammi (immagine ferma, currentTime schizzato alla durata totale).
      base::Nanoseconds(encoded->ts));
  if (!frame) {
    return;
  }

  // ⭐ Niente buffer intermedio: libyuv scrive direttamente nei piani della
  // VideoFrame, con i loro stride. La "copia di troppo" che ci portavamo
  // dietro con droid_media_convert_to_i420 sparisce insieme alla dipendenza
  // dal vendor (libI420colorconvert.so), che su molti device non esiste.
  const auto* base_ptr = static_cast<const uint8_t*>(encoded->data.data);
  const uint8_t* src_y = base_ptr + crop.top * stride + crop.left;
  const uint8_t* chroma = base_ptr + static_cast<size_t>(stride) * slice_height;
  int rc = -1;

  if (layout == PlaneLayout::kSemiPlanar ||
      layout == PlaneLayout::kSemiPlanarVU) {
    // NV12: il piano UV e' interlacciato e ha meta' altezza. L'offset
    // orizzontale va portato a pari, altrimenti si scambiano U e V.
    const uint8_t* src_uv =
        chroma + (crop.top / 2) * stride + (crop.left & ~1);
    // NV21 differisce da NV12 solo per l'ordine dei due campioni di crominanza:
    // libyuv ha la funzione gemella, e usare quella giusta evita un video coi
    // colori invertiti che nessun log segnalerebbe.
    auto converti = (layout == PlaneLayout::kSemiPlanar) ? &libyuv::NV12ToI420
                                                         : &libyuv::NV21ToI420;
    rc = converti(
        src_y, stride, src_uv, stride,
        frame->writable_data(VideoFrame::kYPlane),
        frame->stride(VideoFrame::kYPlane),
        frame->writable_data(VideoFrame::kUPlane),
        frame->stride(VideoFrame::kUPlane),
        frame->writable_data(VideoFrame::kVPlane),
        frame->stride(VideoFrame::kVPlane),
        visible.width(), visible.height());
  } else {
    // I420 planare: U e V pieni, ciascuno con stride e altezza dimezzati.
    const int c_stride = stride / 2;
    const size_t piano_c = static_cast<size_t>(c_stride) * (slice_height / 2);
    const uint8_t* src_u =
        chroma + (crop.top / 2) * c_stride + crop.left / 2;
    const uint8_t* src_v = src_u + piano_c;
    // YV12 e' I420 con i due piani scambiati: si tratta passandoli al contrario.
    if (layout == PlaneLayout::kPlanarVU) {
      std::swap(src_u, src_v);
    }
    rc = libyuv::I420Copy(
        src_y, stride, src_u, c_stride, src_v, c_stride,
        frame->writable_data(VideoFrame::kYPlane),
        frame->stride(VideoFrame::kYPlane),
        frame->writable_data(VideoFrame::kUPlane),
        frame->stride(VideoFrame::kUPlane),
        frame->writable_data(VideoFrame::kVPlane),
        frame->stride(VideoFrame::kVPlane),
        visible.width(), visible.height());
  }

  if (rc != 0) {
    LOG(ERROR) << "droidmedia: conversione libyuv fallita (" << rc << ")";
    self->broken_.store(true, std::memory_order_relaxed);
    return;
  }

  ++self->consegnati_;
  // weak_self_ e' stato preso in Initialize, sulla sequence giusta: qui siamo
  // sul thread del vendor e GetWeakPtr() non si puo' chiamare.
  self->task_runner_->PostTask(
      FROM_HERE, base::BindOnce(&DroidVideoDecoder::DeliverFrameOnSequence,
                                self->weak_self_, std::move(frame)));
  });
}

void DroidVideoDecoder::DeliverFrameOnSequence(scoped_refptr<VideoFrame> frame) {
  // Decodificato dal chip: lo dice allo storico delle prestazioni (29 nov).
  frame->metadata().power_efficient = true;
  if (output_cb_) {
    output_cb_.Run(std::move(frame));
  }
}

// ---------------------------------------------------------------------------
// stone-droidian: the GPU copy.
//
// Without NO_MEDIA_BUFFER, droidmedia's decoder renders into a buffer queue of
// Android graphic buffers. On the Snapdragon 4 Gen 1 (Qualcomm gralloc) each is a
// linear NV12 buffer in one dma-buf, "YCbCr_420_SP_VENUS": luma rows `stride`
// bytes apart, `scanlines` rows, then the interleaved CbCr plane. Each buffer
// is imported once into the GPU process as an NV12 shared image (Vulkan
// imports the dma-buf: VK_EXT_external_memory_dma_buf with the linear DRM
// modifier, through the X11 platform's import-only path, STONE_DMABUF_IMPORT).
// Each frame is then copied on the GPU (CopySharedImage: Skia draws the YUV
// image, so the conversion to RGB is the same pass) into an RGBA shared image
// from a small pool, which the media pipeline gets as a VideoFrame. The
// decoder's buffer goes back to it once the GPU process has run the copy.
// Measured before this: the CPU path cost as much as software decoding.
//
// droidmedia hands each frame over with one reference of ours (buffer_created
// comes before every frame_available while no user data is set): HeldBuffer
// releases the buffer to the queue and drops that reference, whatever way the
// frame goes (the GPU done with it, a stale codec, a dropped task).

namespace {

// Qualcomm's private_handle_t (gralloc 4, QTI): fds (buffer, metadata), then
// ints: magic, flags, width (the stride), height (scanlines), unaligned width
// and height, format, buffer type, layer count, id (64 bits), usage (64 bits),
// size, ...
struct NativeHandle {
  int version;
  int num_fds;
  int num_ints;
  int data[];
};
constexpr int kQtiMagic = 0x676d736d;  // "gmsm"
constexpr int kQtiFlagUbwc = 0x08000000;
constexpr int kHalYCbCr420SpVenus = 0x7fa30c04;

// Once the GPU path has failed in this process, later decoders use the CPU.
std::atomic<bool> g_gpu_path_failed{false};

// What the GPU path did, for the log: frames, new imports, buffers given back
// to the decoder, targets given back by the media pipeline.
std::atomic<int> g_gpu_frames{0}, g_gpu_imports{0}, g_gpu_returned{0},
    g_gpu_targets_back{0}, g_gpu_targets_made{0};
bool LogNow(int n) {
  return n <= 3 || n % 1800 == 0;
}
void LogGpuCounts(const char* what, int n) {
  if (LogNow(n)) {
    LOG(INFO) << "droidmedia: GPU copy " << what << " " << n << " (frames "
              << g_gpu_frames << ", imports " << g_gpu_imports
              << ", buffers back " << g_gpu_returned << ", targets made "
              << g_gpu_targets_made << ", targets back " << g_gpu_targets_back
              << ", decodes " << g_decodes << ")";
  }
}

}  // namespace

void DroidVideoDecoder::BufferDeleter::operator()(_DroidMediaBuffer* buffer) const {
  droid_media_buffer_release(buffer, nullptr, nullptr);
  droid_media_buffer_destroy(buffer);
}

DroidVideoDecoder::Target::Target() = default;
DroidVideoDecoder::Target::Target(scoped_refptr<gpu::ClientSharedImage> i,
                                  gpu::SyncToken t)
    : image(std::move(i)), release_token(t) {}
DroidVideoDecoder::Target::Target(Target&&) = default;
DroidVideoDecoder::Target& DroidVideoDecoder::Target::operator=(Target&&) = default;
DroidVideoDecoder::Target::~Target() = default;

bool DroidVideoDecoder::GpuPathPossible() {
  if (!gpu_factories_ || g_gpu_path_failed.load()) {
    return false;
  }
  if (const char* env = getenv("STONE_DROIDMEDIA_GPU")) {
    if (env[0] == '0') {
      return false;
    }
  }
  // The GPU process imports the dma-bufs only with the launcher's switch.
  if (!getenv("STONE_DMABUF_IMPORT")) {
    return false;
  }
  auto runner = gpu_factories_->GetTaskRunner();
  if (!runner || !runner->RunsTasksInCurrentSequence()) {
    return false;
  }
  return gpu_factories_->SharedImageInterface() &&
         gpu_factories_->GetMediaContextProvider();
}

void DroidVideoDecoder::FeedDone(int generation, uint64_t id) {
  if (generation != decode_generation_) {
    return;  // aborted by a Reset
  }
  auto it = pending_decodes_.find(id);
  if (it == pending_decodes_.end()) {
    return;
  }
  DecodeCB cb = std::move(it->second);
  pending_decodes_.erase(it);
  std::move(cb).Run(broken_.load(std::memory_order_relaxed)
                        ? DecoderStatus::Codes::kPlatformDecodeFailure
                        : DecoderStatus::Codes::kOk);
}

void DroidVideoDecoder::WaitForFeeder() {
  if (!feeder_) {
    return;
  }
  base::WaitableEvent idle;
  feeder_->PostTask(FROM_HERE, base::BindOnce(&base::WaitableEvent::Signal,
                                              base::Unretained(&idle)));
  idle.Wait();
}

void DroidVideoDecoder::AbortPendingDecodes() {
  ++decode_generation_;
  auto pending = std::move(pending_decodes_);
  pending_decodes_.clear();
  for (auto& [id, cb] : pending) {
    std::move(cb).Run(DecoderStatus::Codes::kAborted);
  }
}

void DroidVideoDecoder::GpuPathFailed(const char* why) {
  LOG(ERROR) << "droidmedia: GPU copy failed (" << why
             << "), the CPU path from the next decoder on";
  g_gpu_path_failed.store(true);
  use_gpu_ = false;
}

// static, droidmedia's thread
bool DroidVideoDecoder::OnBufferCreated(void* data, _DroidMediaBuffer* buffer) {
  return true;  // keep the reference; HeldBuffer drops it
}

// static, droidmedia's thread
bool DroidVideoDecoder::OnFrameAvailable(void* data, _DroidMediaBuffer* buffer) {
  HeldBuffer held(buffer);
  auto* ponte = static_cast<Ponte*>(data);
  if (!ponte) {
    return true;  // `held` gives it back
  }
  ponte->Con([&held, ponte](DroidVideoDecoder* self) {
    self->task_runner_->PostTask(
        FROM_HERE, base::BindOnce(&DroidVideoDecoder::GpuFrame, self->weak_self_,
                                  scoped_refptr<Ponte>(ponte), std::move(held),
                                  base::TimeTicks::Now()));
  });
  return true;
}

// static, droidmedia's thread: the queue dropped its buffers (a new size)
void DroidVideoDecoder::OnBuffersReleased(void* data) {
  auto* ponte = static_cast<Ponte*>(data);
  if (!ponte) {
    return;
  }
  ponte->Con([ponte](DroidVideoDecoder* self) {
    self->task_runner_->PostTask(
        FROM_HERE, base::BindOnce(&DroidVideoDecoder::ForgetSources,
                                  self->weak_self_, scoped_refptr<Ponte>(ponte)));
  });
}

void DroidVideoDecoder::ForgetSources(scoped_refptr<Ponte> ponte) {
  if (ponte == ponte_) {
    sources_.clear();
  }
}

// static
void DroidVideoDecoder::ReturnTarget(base::WeakPtr<DroidVideoDecoder> self,
                                     scoped_refptr<gpu::ClientSharedImage> image,
                                     const gpu::SyncToken& release_token) {
  image->UpdateDestructionSyncToken(release_token);
  LogGpuCounts("target back", ++g_gpu_targets_back);
  if (self) {
    self->free_targets_.emplace_back(std::move(image), release_token);
  }
}

void DroidVideoDecoder::GpuFrame(scoped_refptr<Ponte> ponte, HeldBuffer buffer,
                                 base::TimeTicks available) {
  const base::TimeTicks started = base::TimeTicks::Now();
  // A frame of a codec that's gone (Teardown, a new Initialize): `buffer`
  // goes back as this returns.
  if (ponte != ponte_ || !use_gpu_ || !output_cb_) {
    return;
  }
  _DroidMediaBuffer* b = buffer.get();
  DroidMediaBufferInfo info;
  memset(&info, 0, sizeof(info));
  droid_media_buffer_get_info(b, &info);
  const auto* h = static_cast<const NativeHandle*>(droid_media_buffer_get_handle(b));
  if (!h || h->num_fds < 1 || h->num_ints < 14) {
    GpuPathFailed("no native handle");
    broken_.store(true, std::memory_order_relaxed);
    return;
  }
  const int* ints = h->data + h->num_fds;
  const int fd = h->data[0];
  const int stride = ints[2];
  const int scanlines = ints[3];
  const uint64_t id =
      static_cast<uint32_t>(ints[9]) |
      (static_cast<uint64_t>(static_cast<uint32_t>(ints[10])) << 32);
  const DroidMediaRect crop = info.crop_rect;
  const gfx::Rect visible_rect(crop.left, crop.top, crop.right - crop.left,
                               crop.bottom - crop.top);
  const gfx::Size coded(crop.right, crop.bottom);
  if (ints[0] != kQtiMagic || (ints[1] & kQtiFlagUbwc) ||
      info.format != kHalYCbCr420SpVenus || stride < coded.width() ||
      scanlines < coded.height() || visible_rect.IsEmpty()) {
    LOG(ERROR) << "droidmedia: graphic buffer not linear NV12 (format 0x"
               << std::hex << info.format << ", flags 0x" << ints[1] << std::dec
               << ", " << stride << "x" << scanlines << ")";
    GpuPathFailed("buffer layout");
    broken_.store(true, std::memory_order_relaxed);
    return;
  }
  // Once: the CPU's view of the buffer must agree with the layout read from
  // the handle.
  if (!layout_checked_) {
    DroidMediaBufferYCbCr ycbcr;
    memset(&ycbcr, 0, sizeof(ycbcr));
    if (!droid_media_buffer_lock_ycbcr(b, DROID_MEDIA_BUFFER_LOCK_READ, &ycbcr)) {
      GpuPathFailed("lock");
      broken_.store(true, std::memory_order_relaxed);
      return;
    }
    const auto* y = static_cast<const uint8_t*>(ycbcr.y);
    const auto* cb = static_cast<const uint8_t*>(ycbcr.cb);
    const auto* cr = static_cast<const uint8_t*>(ycbcr.cr);
    const bool ok = cb - y == static_cast<ptrdiff_t>(stride) * scanlines &&
                    cr == cb + 1 &&
                    ycbcr.ystride == static_cast<size_t>(stride) &&
                    ycbcr.cstride == static_cast<size_t>(stride) &&
                    ycbcr.chroma_step == 2;
    droid_media_buffer_unlock(b);
    if (!ok) {
      GpuPathFailed("layout check");
      broken_.store(true, std::memory_order_relaxed);
      return;
    }
    layout_checked_ = true;
    LOG(INFO) << "droidmedia: graphic buffers NV12 " << coded.ToString()
              << ", stride " << stride << ", " << scanlines << " rows";
  }

  gpu::SharedImageInterface* sii = gpu_factories_->SharedImageInterface();
  viz::RasterContextProvider* provider = gpu_factories_->GetMediaContextProvider();
  if (!sii || !provider) {
    GpuPathFailed("GPU context lost");
    broken_.store(true, std::memory_order_relaxed);
    return;
  }

  gfx::ColorSpace yuv = config_.color_space_info().ToGfxColorSpace();
  if (!yuv.IsValid()) {
    yuv = coded.height() >= 720 ? gfx::ColorSpace::CreateREC709()
                                : gfx::ColorSpace::CreateREC601();
  }

  // The source: this gralloc buffer as an NV12 shared image, made once.
  if (sources_.size() > 64 && !sources_.count(id)) {
    sources_.clear();  // buffers come and go; don't keep them all
  }
  bool new_source = false;
  scoped_refptr<gpu::ClientSharedImage>& source = sources_[id];
  if (!source) {
    const uint64_t luma = static_cast<uint64_t>(stride) * scanlines;
    gfx::NativePixmapHandle pixmap;
    pixmap.modifier = 0;  // DRM_FORMAT_MOD_LINEAR
    pixmap.planes.emplace_back(stride, 0, luma, base::ScopedFD(dup(fd)));
    pixmap.planes.emplace_back(stride, luma, luma / 2, base::ScopedFD(dup(fd)));
    // One two-plane Vulkan image sampled through a YCbCr conversion (the
    // backing that imports dma-bufs on Linux, ExternalVkImageBacking, makes
    // one image per shared image; per-plane NV12 hit its CHECK).
    viz::SharedImageFormat nv12 = viz::MultiPlaneFormat::kNV12;
    nv12.SetPrefersExternalSampler();
    source = sii->CreateSharedImage(
        gpu::SharedImageInfo(nv12, coded, yuv,
                             gpu::SHARED_IMAGE_USAGE_RASTER_READ,
                             "DroidMediaDecodedFrame"),
        gfx::GpuMemoryBufferHandle(std::move(pixmap)));
    if (!source) {
      sources_.erase(id);
      GpuPathFailed("import");
      broken_.store(true, std::memory_order_relaxed);
      return;
    }
    new_source = true;
    LogGpuCounts("import", ++g_gpu_imports);
  }

  // The target: an RGBA image of the visible size, from the pool. The one
  // given back longest ago, and only with a few spare: its release sync token
  // is then old, so the copy doesn't wait on the compositor's latest frame
  // (taking the newest one tied every copy to it, and frames missed vsync).
  // Zero copy (the decoder's buffer straight to the compositor) isn't
  // possible: the decoder stops with about three buffers out.
  constexpr size_t kSpareTargets = 3;
  std::erase_if(free_targets_, [&visible_rect](const Target& t) {
    return t.image->size() != visible_rect.size();
  });
  Target target;
  if (free_targets_.size() > kSpareTargets) {
    target = std::move(free_targets_.front());
    free_targets_.erase(free_targets_.begin());
  }
  if (!target.image) {
    target.image = sii->CreateSharedImage(
        gpu::SharedImageInfo(viz::SinglePlaneFormat::kRGBA_8888,
                             visible_rect.size(), yuv.GetAsFullRangeRGB(),
                             gpu::SHARED_IMAGE_USAGE_RASTER_WRITE |
                                 gpu::SHARED_IMAGE_USAGE_RASTER_READ |
                                 gpu::SHARED_IMAGE_USAGE_DISPLAY_READ,
                             "DroidMediaFrameRGBA"),
        gpu::kNullSurfaceHandle);
    if (!target.image) {
      GpuPathFailed("target image");
      broken_.store(true, std::memory_order_relaxed);
      return;
    }
    target.release_token = target.image->creation_sync_token();
    LogGpuCounts("target made", ++g_gpu_targets_made);
  }

  gpu::SyncToken copied;
  {
    // The media context provider is bound to this sequence: no lock needed.
    gpu::raster::RasterInterface* ri = provider->RasterInterface();
    if (new_source) {
      ri->WaitSyncTokenCHROMIUM(source->creation_sync_token().GetConstData());
    }
    ri->WaitSyncTokenCHROMIUM(target.release_token.GetConstData());
    ri->CopySharedImage(source->mailbox(), target.image->mailbox(), visible_rect,
                        gfx::Rect(visible_rect.size()));
    ri->GenSyncTokenCHROMIUM(copied.GetData());
  }
  source->UpdateDestructionSyncToken(copied);
  // When the GPU process has run the copy: the log, and the buffer if held.
  // Timing, for the log: decoder -> this sequence, and copy issued -> buffer
  // back (the GPU process ran the copy), averaged over 120 frames.
  static base::TimeDelta wait_sum, back_sum, between_sum;
  static base::TimeTicks last_available;
  static int timed = 0;
  wait_sum += started - available;
  if (!last_available.is_null()) {
    between_sum += available - last_available;
  }
  last_available = available;
  const base::TimeTicks issued = base::TimeTicks::Now();
  // The decoder's buffer goes back now, not when the GPU has run the copy:
  // droidmedia's queue lets us hold at most 3 buffers (max acquired 2), and a
  // frame that comes while we hold 3 is not acquired, stays queued and only
  // the next frame's callback takes one: each such overrun left one more frame
  // stuck for good, until the decoder ran short of buffers and slowed to
  // ~25 fps (logcat: "acquireBuffer: max acquired buffer count reached: 3
  // (max 2)", the decoder's "Pending(7)"). Holding until the copy was done
  // (2-4 ms, longer with the phone's screen on) overran now and then. The
  // copy is in the GPU process's queue already, and the decoder writes a
  // returned buffer again only after the others (27 of them, oldest first).
  // STONE_DROIDMEDIA_HOLD=1 holds until the copy is done, as before.
  static const bool hold = [] {
    const char* env = getenv("STONE_DROIDMEDIA_HOLD");
    return env && env[0] == '1';
  }();
  if (!hold) {
    buffer.reset();
  }
  provider->ContextSupport()->SignalSyncToken(
      copied, base::BindOnce(
                  [](HeldBuffer, base::TimeTicks issued) {
                    LogGpuCounts("buffer back", ++g_gpu_returned);
                    back_sum += base::TimeTicks::Now() - issued;
                    if (++timed == 600) {
                      LOG(INFO) << "droidmedia: GPU copy timing (ms, mean of 600): "
                                   "decoder->media thread "
                                << wait_sum.InMillisecondsF() / 600
                                << ", copy->buffer back "
                                << back_sum.InMillisecondsF() / 600
                                << ", between frames "
                                << between_sum.InMillisecondsF() / 600;
                      wait_sum = back_sum = between_sum = base::TimeDelta();
                      timed = 0;
                    }
                  },
                  std::move(buffer), issued));

  scoped_refptr<gpu::ClientSharedImage> image = target.image;
  scoped_refptr<VideoFrame> frame = VideoFrame::WrapSharedImage(
      PIXEL_FORMAT_ABGR, image, copied,
      base::BindPostTask(task_runner_,
                         base::BindOnce(&DroidVideoDecoder::ReturnTarget,
                                        weak_self_, image)),
      gfx::Rect(visible_rect.size()),
      config_.aspect_ratio().GetNaturalSize(gfx::Rect(visible_rect.size())),
      // droidmedia gives the buffer's timestamp in nanoseconds
      base::Nanoseconds(info.timestamp));
  if (!frame) {
    return;
  }
  frame->set_color_space(yuv.GetAsFullRangeRGB());
  LogGpuCounts("frame", ++g_gpu_frames);
  ++consegnati_;
  DeliverFrameOnSequence(std::move(frame));
}

// static
void DroidVideoDecoder::OnSignalEos(void* data) {
  // Il flusso e' finito: non c'e' niente da consegnare, i frame sono gia'
  // passati da data_available.
}

// static
void DroidVideoDecoder::OnError(void* data, int err) {
  LOG(ERROR) << "droidmedia: errore del decoder vendor: " << err;
  auto* ponte = static_cast<Ponte*>(data);
  if (!ponte) {
    return;
  }
  ponte->Con([](DroidVideoDecoder* self) {
    self->broken_.store(true, std::memory_order_relaxed);
  });
  // Gira sul thread del loop di droidmedia: si alza solo il flag, senza toccare
  // niente di Chromium. Il prossimo Decode() lo legge e fallisce, e la pipeline
  // ripiega sul software.
}

// static
int DroidVideoDecoder::OnSizeChanged(void* data, int32_t width, int32_t height) {
  if (auto* ponte = static_cast<Ponte*>(data)) {
    ponte->Con([width, height](DroidVideoDecoder* self) {
      base::AutoLock lock(self->size_lock_);
      self->coded_size_ = gfx::Size(width, height);
    });
  }
  return 0;
}

}  // namespace media
