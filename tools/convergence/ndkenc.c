/* ndkenc: encoder latency through Android's NDK MediaCodec (libmediandk.so,
 * loaded through libhybris), with the format keys libdroidmedia doesn't pass
 * (docs/desktop-convergence.md). Like enclat: timed NV12 frames in, the time
 * from queueing a frame to its encoded output measured.
 *
 *   ndkenc WIDTH HEIGHT FPS BITRATE FRAMES [option...]
 *     oprate=N   operating-rate (the clock the codec plans for, fps)
 *     prio=N     priority (0 realtime, 1 best effort)
 *     latency=N  latency (frames the encoder may hold)
 *     qtill=1    vendor.qti-ext-enc-low-latency.enable
 *     key=NAME:V any int32 format key (to try vendor parameters)
 *     dup=1      queue every frame twice in its frame interval (the second
 *                copy right after the first), to raise the input rate the
 *                encoder's clock follows; latency counts the first copies
 *     (prints, per frame, the output buffers, partial ones and slice NAL
 *     units, and the first output's delay: key=vendor.qti-ext-enc-slice.mode:1
 *     key=vendor.qti-ext-enc-slice.spacing:N slices by N macroblocks)
 *     fmt=1      print the codec's output format after configure (the
 *                vendor parameters it took show up there)
 *   NDKENC_MIME=video/hevc  another codec (default video/avc)
 *
 * The frame is written straight into the codec's input buffer (no extra
 * copy). libdroidmedia's droid_media_init() starts the binder thread pool
 * the codec's callbacks need.
 *
 * Build on the phone (gcc, libdroidmedia-dev):
 *   gcc -O2 -I/usr/include/droidmedia -o ndkenc ndkenc.c -ldroidmedia \
 *       /usr/lib/aarch64-linux-gnu/libhybris-common.so.1 -ldl -lpthread
 * Run with the session's environment (the hybris preload).
 */
#include <droidmedia.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

extern void *android_dlopen(const char *filename, int flag);
extern void *android_dlsym(void *handle, const char *symbol);

typedef struct AMediaCodec AMediaCodec;
typedef struct AMediaFormat AMediaFormat;
typedef struct { int32_t offset, size; int64_t presentationTimeUs; uint32_t flags; } AMediaCodecBufferInfo;

static AMediaFormat *(*fmt_new)(void);
static void (*fmt_set_str)(AMediaFormat *, const char *, const char *);
static void (*fmt_set_i32)(AMediaFormat *, const char *, int32_t);
static void (*fmt_set_f)(AMediaFormat *, const char *, float);
static int (*fmt_get_i32)(AMediaFormat *, const char *, int32_t *);
static const char *(*fmt_to_string)(AMediaFormat *);
static AMediaCodec *(*codec_create_enc)(const char *);
static int (*codec_configure)(AMediaCodec *, const AMediaFormat *, void *, void *, uint32_t);
static int (*codec_start)(AMediaCodec *);
static ssize_t (*codec_deq_in)(AMediaCodec *, int64_t);
static uint8_t *(*codec_get_in)(AMediaCodec *, size_t, size_t *);
static int (*codec_queue_in)(AMediaCodec *, size_t, int64_t, size_t, uint64_t, uint32_t);
static ssize_t (*codec_deq_out)(AMediaCodec *, AMediaCodecBufferInfo *, int64_t);
static int (*codec_release_out)(AMediaCodec *, size_t, int);
static AMediaFormat *(*codec_get_in_fmt)(AMediaCodec *);

#define LOAD(var, name) do { var = android_dlsym(ndk, name); if (!var) { fprintf(stderr, "no %s\n", name); return 1; } } while (0)

static int64_t now_us(void) {
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t) ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

#define MAXF 4096
static int64_t t_in[MAXF], t_out[MAXF], t_first[MAXF];
static int n_bufs[MAXF], n_slices[MAXF], n_partial[MAXF];
static uint8_t *(*codec_get_out)(AMediaCodec *, size_t, size_t *);

/* slice NAL units (types 1 and 5) in an Annex B buffer */
static int count_slices(const uint8_t *p, size_t n) {
  int c = 0;
  for (size_t i = 0; i + 3 < n; i++)
    if (p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1) {
      int t = p[i + 3] & 0x1f;
      if (t == 1 || t == 5) c++;
      i += 2;
    }
  return c;
}
static long out_bytes[MAXF];
static volatile int n_out, done;
static int64_t frame_us;
static AMediaCodec *codec;

static void *out_thread(void *arg) {
  (void) arg;
  while (!done) {
    AMediaCodecBufferInfo info;
    ssize_t idx = codec_deq_out(codec, &info, 10000);
    if (idx < 0) continue;
    int64_t t = now_us();
    if (!(info.flags & 2)) {          /* not codec config */
      int f = (int) (info.presentationTimeUs / frame_us);
      if (f >= 0 && f < MAXF) {
        size_t cap; uint8_t *out = codec_get_out(codec, (size_t) idx, &cap);
        if (!t_first[f]) t_first[f] = t;
        n_bufs[f]++;
        if (info.flags & 8) n_partial[f]++;      /* BUFFER_FLAG_PARTIAL_FRAME */
        if (out) n_slices[f] += count_slices(out + info.offset, (size_t) info.size);
        out_bytes[f] += info.size;
        if (!(info.flags & 8) && !t_out[f]) { t_out[f] = t; n_out++; }   /* frame complete */
      }
    }
    codec_release_out(codec, (size_t) idx, 0);
  }
  return NULL;
}

static int cmp(const void *a, const void *b) {
  int64_t x = *(const int64_t *) a, y = *(const int64_t *) b; return x < y ? -1 : x > y;
}

int main(int argc, char **argv) {
  if (argc < 6) { fprintf(stderr, "usage: %s W H FPS BITRATE FRAMES [oprate=N prio=N latency=N qtill=1]\n", argv[0]); return 2; }
  int w = atoi(argv[1]), h = atoi(argv[2]), fps = atoi(argv[3]), br = atoi(argv[4]), frames = atoi(argv[5]);
  if (frames > MAXF) frames = MAXF;
  frame_us = 1000000 / fps;

  if (!droid_media_init()) { fprintf(stderr, "droid_media_init failed\n"); return 1; }
  void *ndk = android_dlopen("libmediandk.so", RTLD_NOW);
  if (!ndk) { fprintf(stderr, "libmediandk.so not loaded\n"); return 1; }
  LOAD(fmt_new, "AMediaFormat_new");
  LOAD(fmt_set_str, "AMediaFormat_setString");
  LOAD(fmt_set_i32, "AMediaFormat_setInt32");
  LOAD(fmt_set_f, "AMediaFormat_setFloat");
  LOAD(fmt_get_i32, "AMediaFormat_getInt32");
  LOAD(fmt_to_string, "AMediaFormat_toString");
  LOAD(codec_create_enc, "AMediaCodec_createEncoderByType");
  LOAD(codec_configure, "AMediaCodec_configure");
  LOAD(codec_start, "AMediaCodec_start");
  LOAD(codec_deq_in, "AMediaCodec_dequeueInputBuffer");
  LOAD(codec_get_in, "AMediaCodec_getInputBuffer");
  LOAD(codec_queue_in, "AMediaCodec_queueInputBuffer");
  LOAD(codec_deq_out, "AMediaCodec_dequeueOutputBuffer");
  LOAD(codec_release_out, "AMediaCodec_releaseOutputBuffer");
  LOAD(codec_get_out, "AMediaCodec_getOutputBuffer");
  LOAD(codec_get_in_fmt, "AMediaCodec_getInputFormat");

  const char *mime = getenv("NDKENC_MIME") ? getenv("NDKENC_MIME") : "video/avc";
  AMediaFormat *fmt = fmt_new();
  fmt_set_str(fmt, "mime", mime);
  fmt_set_i32(fmt, "width", w);
  fmt_set_i32(fmt, "height", h);
  fmt_set_i32(fmt, "color-format", 21);          /* NV12 */
  fmt_set_i32(fmt, "bitrate", br);
  fmt_set_i32(fmt, "bitrate-mode", 2);           /* CBR */
  fmt_set_i32(fmt, "frame-rate", fps);
  fmt_set_i32(fmt, "i-frame-interval", 2);
  fmt_set_i32(fmt, "prepend-sps-pps-to-idr-frames", 1);
  char label[512] = "";
  int print_fmt = 0, dup = 0;
  for (int i = 6; i < argc; i++) {
    char *eq = strchr(argv[i], '=');
    if (!eq) continue;
    *eq = 0; int v = atoi(eq + 1);
    if (!strcmp(argv[i], "key")) {
      char *name = eq + 1, *colon = strrchr(name, ':');
      if (!colon) { fprintf(stderr, "key=NAME:VALUE\n"); return 2; }
      *colon = 0;
      fmt_set_i32(fmt, name, atoi(colon + 1));
      snprintf(label + strlen(label), sizeof(label) - strlen(label), " %s=%d", name, atoi(colon + 1));
      continue;
    }
    if (!strcmp(argv[i], "fmt")) { print_fmt = v; continue; }
    if (!strcmp(argv[i], "dup")) { dup = v; snprintf(label + strlen(label), sizeof(label) - strlen(label), " dup=%d", v); continue; }
    if (!strcmp(argv[i], "oprate")) fmt_set_f(fmt, "operating-rate", (float) v);
    else if (!strcmp(argv[i], "prio")) fmt_set_i32(fmt, "priority", v);
    else if (!strcmp(argv[i], "latency")) fmt_set_i32(fmt, "latency", v);
    else if (!strcmp(argv[i], "qtill")) fmt_set_i32(fmt, "vendor.qti-ext-enc-low-latency.enable", v);
    else { fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
    snprintf(label + strlen(label), sizeof(label) - strlen(label), " %s=%d", argv[i], v);
  }

  codec = codec_create_enc(mime);
  if (!codec) { fprintf(stderr, "createEncoderByType %s failed\n", mime); return 1; }
  int rc = codec_configure(codec, fmt, NULL, NULL, 1 /* encoder */);
  if (rc) { fprintf(stderr, "configure failed: %d\n", rc); return 1; }
  if (print_fmt) {
    AMediaFormat *(*get_out_fmt)(AMediaCodec *) = android_dlsym(ndk, "AMediaCodec_getOutputFormat");
    AMediaFormat *of = get_out_fmt ? get_out_fmt(codec) : NULL;
    if (of) printf("output format: %s\n", fmt_to_string(of));
  }
  if (codec_start(codec)) { fprintf(stderr, "start failed\n"); return 1; }
  AMediaFormat *in_fmt = codec_get_in_fmt(codec);
  int32_t stride = w, slice = h;
  if (in_fmt) { fmt_get_i32(in_fmt, "stride", &stride); fmt_get_i32(in_fmt, "slice-height", &slice); }
  if (stride < w) stride = w;
  if (slice < h) slice = h;

  pthread_t th; pthread_create(&th, NULL, out_thread, NULL);

  srand(1);
  uint8_t *noise = malloc((size_t) w * h * 3 / 2);
  for (size_t p = 0; p < (size_t) w * h * 3 / 2; p++) noise[p] = (uint8_t) ((rand() & 0xff) >> 2 | 0x40);
  int64_t start = now_us(), missed = 0;
  for (int f = 0; f < frames; f++) {
    int64_t due = start + (int64_t) f * frame_us, t;
    while ((t = now_us()) < due) { struct timespec s = {0, (due - t) > 200000 ? 200000000 : (due - t) * 1000}; nanosleep(&s, NULL); }
    ssize_t idx = codec_deq_in(codec, 20000);
    if (idx < 0) { missed++; continue; }
    size_t cap; uint8_t *in = codec_get_in(codec, (size_t) idx, &cap);
    /* noise with a moving block, as enclat, laid out at the codec's stride */
    for (int y = 0; y < h; y++) memcpy(in + (size_t) y * stride, noise + (size_t) y * w, w);
    for (int y = 0; y < h / 2; y++) memcpy(in + (size_t) stride * slice + (size_t) y * stride, noise + (size_t) w * h + (size_t) y * w, w);
    int x0 = (f * 16) % (w - 200), y0 = (f * 8) % (h - 200);
    for (int y = 0; y < 200; y++) memset(in + (size_t) (y0 + y) * stride + x0, (f * 7) & 0xff, 200);
    t_in[f] = now_us();
    codec_queue_in(codec, (size_t) idx, 0, (size_t) stride * slice * 3 / 2, (uint64_t) f * frame_us, 0);
    if (dup) {
      /* the same picture again, half a frame time later in timestamps */
      ssize_t i2 = codec_deq_in(codec, 20000);
      if (i2 >= 0) {
        uint8_t *in2 = codec_get_in(codec, (size_t) i2, &cap);
        memcpy(in2, in, (size_t) stride * slice * 3 / 2);
        codec_queue_in(codec, (size_t) i2, 0, (size_t) stride * slice * 3 / 2,
                       (uint64_t) f * frame_us + frame_us / 2, 0);
      }
    }
  }
  for (int i = 0; i < 300 && n_out < frames - missed; i++) usleep(10000);
  done = 1;
  pthread_join(th, NULL);

  int64_t lat[MAXF], first[MAXF]; int n = 0, nf = 0; long total = 0;
  long bufs = 0, slices = 0, partial = 0;
  for (int f = 10; f < frames; f++) if (t_out[f] && t_in[f]) {
    lat[n++] = t_out[f] - t_in[f]; total += out_bytes[f];
    first[nf++] = t_first[f] - t_in[f];
    bufs += n_bufs[f]; slices += n_slices[f]; partial += n_partial[f];
  }
  qsort(first, nf, sizeof(int64_t), cmp);
  if (n) printf("  per frame: %.2f output buffers (%.2f partial), %.2f slices; first output p50 %.1f ms\n",
                (double) bufs / n, (double) partial / n, (double) slices / n, first[nf / 2] / 1000.0);
  qsort(lat, n, sizeof(int64_t), cmp);
  printf("ndk%s: %dx%d@%d stride %d slice %d: %d of %d out, %lld not queued; latency ms: min %.1f p50 %.1f p90 %.1f p99 %.1f max %.1f; avg frame %ld bytes\n",
         label[0] ? label : " (defaults)", w, h, fps, stride, slice, n, frames - 10, (long long) missed,
         n ? lat[0] / 1000.0 : 0, n ? lat[n / 2] / 1000.0 : 0, n ? lat[n * 9 / 10] / 1000.0 : 0,
         n ? lat[n * 99 / 100] / 1000.0 : 0, n ? lat[n - 1] / 1000.0 : 0, n ? total / n : 0);
  fflush(stdout);
  _exit(0);
}
