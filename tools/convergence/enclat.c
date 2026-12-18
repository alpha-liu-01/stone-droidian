/* Encoder latency on stone: raw NV12 frames into the vendor's hardware H.264
 * encoder (Codec2) through libdroidmedia (raw input, meta_data = 0), timed from
 * queue to the encoded frame's callback (docs/desktop-convergence.md).
 *
 *   enclat WIDTH HEIGHT FPS BITRATE FRAMES [motion [DECLARED_FPS [PROFILE]]]
 *
 * DECLARED_FPS: the frame rate told to the encoder, when it should differ
 * from the rate frames are fed at (FPS). The encoder sets its clock by it.
 * PROFILE: OMX AVC profile (1 Baseline, 2 Main, 8 High; 0 the default).
 *
 * Build on the phone (gcc, libdroidmedia-dev):
 *   gcc -O2 -I/usr/include/droidmedia -o enclat enclat.c -ldroidmedia \
 *       /usr/lib/aarch64-linux-gnu/libhybris-common.so.1 -ldl -lpthread
 * Run with the session's environment (the hybris preload), as the session user.
 * ENCLAT_DEBUG=1 prints the first output buffers. Output timestamps come back in
 * nanoseconds, input ones go in as microseconds.
 */
#include <droidmediacodec.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <pthread.h>
#include <unistd.h>

#define MAXF 4096
static int64_t t_in[MAXF], t_out[MAXF];
static long out_bytes[MAXF];
static int n_out, n_cfg;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int64_t frame_us;

static int64_t now_ns(void) {
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static void on_data(void *d, DroidMediaCodecData *enc) {
  (void)d;
  int64_t t = now_ns();
  if (enc->codec_config) { n_cfg++; return; }
  static int dbg;
  if (getenv("ENCLAT_DEBUG") && dbg++ < 8) fprintf(stderr, "out ts=%lld size=%ld sync=%d at %.1f ms\n", (long long)enc->ts, (long)enc->data.size, enc->sync, t / 1e6);
  int idx = (int)(enc->ts / (frame_us * 1000));
  pthread_mutex_lock(&lock);
  if (idx >= 0 && idx < MAXF && !t_out[idx]) { t_out[idx] = t; out_bytes[idx] = enc->data.size; n_out++; }
  pthread_mutex_unlock(&lock);
}
static void on_eos(void *d) { (void)d; }
static void on_err(void *d, int err) { (void)d; fprintf(stderr, "codec error %d\n", err); }
static int on_size(void *d, int32_t w, int32_t h) { (void)d; (void)w; (void)h; return 0; }
static void noop(void *d) { (void)d; }

static int cmp(const void *a, const void *b) {
  int64_t x = *(const int64_t *)a, y = *(const int64_t *)b; return x < y ? -1 : x > y;
}

int main(int argc, char **argv) {
  if (argc < 6) { fprintf(stderr, "usage: %s W H FPS BITRATE FRAMES [motion]\n", argv[0]); return 2; }
  int w = atoi(argv[1]), h = atoi(argv[2]), fps = atoi(argv[3]), br = atoi(argv[4]), frames = atoi(argv[5]);
  int motion = argc > 6 ? atoi(argv[6]) : 1;
  int declared = argc > 7 ? atoi(argv[7]) : fps;
  int profile = argc > 8 ? atoi(argv[8]) : 0;
  if (frames > MAXF) frames = MAXF;
  frame_us = 1000000 / fps;

  if (!droid_media_init()) { fprintf(stderr, "droid_media_init failed\n"); return 1; }

  DroidMediaCodecEncoderMetaData md;
  memset(&md, 0, sizeof(md));
  md.parent.type = "video/avc";
  md.parent.width = w; md.parent.height = h; md.parent.fps = declared;
  md.parent.flags = DROID_MEDIA_CODEC_HW_ONLY;
  md.color_format = 21; /* OMX_COLOR_FormatYUV420SemiPlanar, NV12 */
  md.bitrate = br;
  md.meta_data = 0;
  md.stride = w; md.slice_height = h;
  md.max_input_size = w * h * 3 / 2;
  md.bitrate_mode = DROID_MEDIA_CODEC_BITRATE_CONTROL_CBR;
  md.codec_specific.h264.prepend_header_to_sync_frames = 1;
  md.codec_specific.h264.profile = profile;

  uint32_t fmts[32];
  unsigned nf = droid_media_codec_get_supported_color_formats(&md.parent, 1, fmts, 32);
  printf("supported input color formats:");
  for (unsigned i = 0; i < nf; i++) printf(" 0x%x", fmts[i]);
  printf("\n");

  DroidMediaCodec *c = droid_media_codec_create_encoder(&md);
  if (!c) { fprintf(stderr, "create_encoder failed\n"); return 1; }
  DroidMediaCodecCallbacks cb = { on_eos, on_err, on_size };
  DroidMediaCodecDataCallbacks dcb = { on_data };
  droid_media_codec_set_callbacks(c, &cb, NULL);
  droid_media_codec_set_data_callbacks(c, &dcb, NULL);
  if (!droid_media_codec_start(c)) { fprintf(stderr, "start failed\n"); return 1; }

  size_t fsz = (size_t)w * h * 3 / 2;
  uint8_t *buf[4];
  for (int i = 0; i < 4; i++) buf[i] = malloc(fsz);
  srand(1);
  /* Busy desktop-like content: noise texture, plus a moving block each frame */
  for (int i = 0; i < 4; i++) for (size_t p = 0; p < fsz; p++) buf[i][p] = (uint8_t)(rand() & 0xff) >> 2 | 0x40;

  int64_t start = now_ns();
  for (int f = 0; f < frames; f++) {
    int64_t due = start + (int64_t)f * frame_us * 1000;
    int64_t t;
    while ((t = now_ns()) < due) { struct timespec s = {0, (due - t) > 200000 ? 200000 : (due - t)}; nanosleep(&s, NULL); }
    uint8_t *b = buf[f & 3];
    if (motion) { /* a 200x200 block moving across the luma plane */
      int x0 = (f * 16) % (w - 200), y0 = (f * 8) % (h - 200);
      for (int y = 0; y < 200; y++) memset(b + (size_t)(y0 + y) * w + x0, (f * 7) & 0xff, 200);
    }
    DroidMediaCodecData in;
    memset(&in, 0, sizeof(in));
    in.data.data = b; in.data.size = fsz;
    in.ts = (int64_t)f * frame_us;
    in.sync = 0;
    DroidMediaBufferCallbacks bcb = { noop, noop, NULL };
    t_in[f] = now_ns();
    droid_media_codec_queue(c, &in, &bcb);
  }
  /* wait for the tail */
  for (int i = 0; i < 200 && n_out < frames; i++) usleep(10000);
  droid_media_codec_drain(c);
  usleep(200000);

  int64_t lat[MAXF]; int n = 0; long total = 0;
  for (int f = 10; f < frames; f++) if (t_out[f]) { lat[n++] = t_out[f] - t_in[f]; total += out_bytes[f]; }
  qsort(lat, n, sizeof(int64_t), cmp);
  if (n) printf("declared %d fps, profile %d: ", declared, profile);
  if (n) printf("%dx%d@%d %d bit/s: %d of %d frames out (codec config %d); latency ms: min %.1f p50 %.1f p90 %.1f p99 %.1f max %.1f; avg frame %ld bytes\n",
                w, h, fps, br, n, frames - 10, n_cfg, lat[0] / 1e6, lat[n / 2] / 1e6, lat[n * 9 / 10] / 1e6,
                lat[n * 99 / 100] / 1e6, lat[n - 1] / 1e6, total / n);
  else printf("no frames out (%d)\n", n_out);
  droid_media_codec_stop(c);
  droid_media_codec_destroy(c);
  return 0;
}
