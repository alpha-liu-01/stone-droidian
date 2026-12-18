/* stone-recv: receive stone-cast's H.264 stream with libavcodec directly and
 * measure each frame's delay (docs/desktop-convergence.md, route C).
 *
 *   stone-recv [-H HOST] [-t SECONDS] [-d sw|cuda] [-T THREADS]
 *
 * Needs on the phone: stone-cast -m (TCP 5600: the stream, each frame
 * preceded by an SEI with its drawn and encoded times and followed by an
 * access unit delimiter), udp-time-echo.py (UDP 5601), and latency-clock.py's
 * fullscreen window on the nested desktop.
 *
 * - The clock offset: 200 UDP round trips, the shortest one's.
 * - The stream is cut into frames at stone-cast's access unit delimiters, so
 *   each frame goes to the decoder as soon as its last byte is here (a
 *   parser would wait for the next frame's start).
 * - Each frame: arrival (when its SEI came in), decoding (packet sent ->
 *   picture out), and the barcode read from the decoded luma plane.
 *
 * Prints drawn -> arrived, arrived -> decoded and drawn -> decoded. The
 * receiving display's own delay is not included.
 *
 * Build: gcc -O2 -o stone-recv stone-recv.c $(pkg-config --cflags --libs libavcodec libavutil)
 */
#include <arpa/inet.h>
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define SQ 40
#define X0 60
#define Y0 120
#define BITS 24
#define MASK ((1 << BITS) - 1)
#define MAXS 100000

static int64_t offset_ns;

static int64_t realtime_ns(void) {
  struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
  return (int64_t) ts.tv_sec * 1000000000LL + ts.tv_nsec;
}
static int64_t mono_us(void) {
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t) ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}
static int phone_ms_now(void) {
  return (int) (((realtime_ns() + offset_ns) / 1000000) & MASK);
}

static void clock_offset(const char *host) {
  int s = socket(AF_INET, SOCK_DGRAM, 0);
  struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(5601) };
  inet_pton(AF_INET, host, &a.sin_addr);
  struct timeval tv = { 0, 500000 };
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  int64_t best_rtt = -1;
  for (int64_t i = 0; i < 200; i++) {
    int64_t t1 = realtime_ns();
    sendto(s, &i, 8, 0, (struct sockaddr *) &a, sizeof(a));
    int64_t buf[2];
    if (recv(s, buf, sizeof(buf), 0) != 16) continue;
    int64_t t2 = realtime_ns(), rtt = t2 - t1;
    if (best_rtt < 0 || rtt < best_rtt) { best_rtt = rtt; offset_ns = buf[1] - (t1 + t2) / 2; }
    usleep(5000);
  }
  close(s);
  printf("clock offset phone - here: %.3f ms (best round trip %.3f ms)\n", offset_ns / 1e6, best_rtt / 1e6);
}

static int read_row(const AVFrame *f, int y) {
  int value = 0;
  for (int i = 0; i < BITS + 2; i++) {
    int x = X0 + i * SQ + SQ / 2, sum = 0;
    for (int dy = -2; dy <= 2; dy++)
      for (int dx = -2; dx <= 2; dx++)
        sum += f->data[0][(y + dy) * f->linesize[0] + x + dx];
    int bit = sum / 25 < 128;
    if (i == 0 && bit) return -1;
    if (i == BITS + 1 && !bit) return -1;
    if (i > 0 && i <= BITS) value = (value << 1) | bit;
  }
  return value;
}

static int cmp(const void *a, const void *b) { return *(const int *) a - *(const int *) b; }
static void stats(const char *name, int *v, int n) {
  if (!n) { printf("%-28s (none)\n", name); return; }
  qsort(v, n, sizeof(int), cmp);
  printf("%-28s min %3d p50 %3d p90 %3d p99 %3d max %3d (%d)\n", name, v[0], v[n / 2],
         v[n * 9 / 10], v[n * 99 / 100 < n ? n * 99 / 100 : n - 1], v[n - 1], n);
}
static void stats_us(const char *name, int *v, int n) {
  if (!n) return;
  qsort(v, n, sizeof(int), cmp);
  printf("%-28s min %.1f p50 %.1f p90 %.1f p99 %.1f max %.1f ms (%d)\n", name, v[0] / 1000.0,
         v[n / 2] / 1000.0, v[n * 9 / 10] / 1000.0,
         v[n * 99 / 100 < n ? n * 99 / 100 : n - 1] / 1000.0, v[n - 1] / 1000.0, n);
}

static int arrived[MAXS], decoded[MAXS], arr_dec[MAXS], dec_us[MAXS];
static int n_arr, n_dec, n_ad, n_du, unreadable, frames;

int main(int argc, char **argv) {
  const char *host = "10.15.19.82", *dec = "sw";
  double seconds = 20; int threads = 1;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-H") && i + 1 < argc) host = argv[++i];
    else if (!strcmp(argv[i], "-t") && i + 1 < argc) seconds = atof(argv[++i]);
    else if (!strcmp(argv[i], "-d") && i + 1 < argc) dec = argv[++i];
    else if (!strcmp(argv[i], "-T") && i + 1 < argc) threads = atoi(argv[++i]);
    else { fprintf(stderr, "usage: %s [-H HOST] [-t SECONDS] [-d sw|cuda] [-T THREADS]\n", argv[0]); return 2; }
  }
  clock_offset(host);

  const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_H264);
  AVCodecContext *ctx = avcodec_alloc_context3(codec);
  ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;   /* no reorder wait; no frame threads */
  ctx->thread_count = threads;
  ctx->thread_type = FF_THREAD_SLICE;
  int hw = !strcmp(dec, "cuda");
  if (hw && av_hwdevice_ctx_create(&ctx->hw_device_ctx, AV_HWDEVICE_TYPE_CUDA, NULL, NULL, 0) < 0) {
    fprintf(stderr, "no CUDA device\n"); return 1;
  }
  if (avcodec_open2(ctx, codec, NULL) < 0) { fprintf(stderr, "avcodec_open2 failed\n"); return 1; }
  AVPacket *pkt = av_packet_alloc();
  AVFrame *frame = av_frame_alloc(), *sw = av_frame_alloc();

  int s = socket(AF_INET, SOCK_STREAM, 0), one = 1;
  struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(5600) };
  inet_pton(AF_INET, host, &a.sin_addr);
  if (connect(s, (struct sockaddr *) &a, sizeof(a))) { perror("connect"); return 1; }
  setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

  static const uint8_t aud[] = { 0, 0, 0, 1, 0x09, 0xf0 };
  static const char uuid[] = "STONECAST-LATNCY";
  size_t cap = 1 << 22, len = 0, scanned = 0;
  uint8_t *buf = malloc(cap);
  int64_t end = mono_us() + (int64_t) (seconds * 1e6);
  int pending_drawn = -1;      /* the current frame's drawn time, from its SEI */
  int pending_arr = 0;         /* and when that SEI arrived (phone ms) */

  while (mono_us() < end) {
    if (cap - len < 65536) { cap *= 2; buf = realloc(buf, cap); }
    ssize_t r = recv(s, buf + len, cap - len, 0);
    if (r <= 0) break;
    int now = phone_ms_now();
    len += (size_t) r;
    for (;;) {
      /* the SEI: note its arrival once */
      uint8_t *sei = memmem(buf + scanned, len - scanned, uuid, 16);
      uint8_t *au = memmem(buf + scanned, len - scanned, aud, sizeof(aud));
      if (sei && (!au || sei < au) && (size_t) (sei - buf) + 28 <= len) {
        char hex[7] = {0}; memcpy(hex, sei + 16, 6);
        int drawn = (int) strtol(hex, NULL, 16);
        if (drawn != 0xffffff) {
          pending_drawn = drawn;
          pending_arr = now;
          int d = (now - drawn) & MASK;
          if (d < 5000 && n_arr < MAXS) arrived[n_arr++] = d;
        }
        scanned = (size_t) (sei - buf) + 28;
        continue;
      }
      if (!au) { scanned = len > 32 ? len - 32 : 0; break; }
      /* one access unit: everything up to the delimiter */
      size_t au_len = (size_t) (au - buf);
      int64_t t0 = mono_us();
      pkt->data = buf; pkt->size = (int) au_len;
      if (avcodec_send_packet(ctx, pkt) == 0) {
        while (avcodec_receive_frame(ctx, frame) == 0) {
          int64_t t1 = mono_us();
          int at = phone_ms_now();
          AVFrame *f = frame;
          if (hw) {
            av_hwframe_transfer_data(sw, frame, 0);   /* only the barcode needs it */
            f = sw;
          }
          frames++;
          int v1 = read_row(f, Y0 + SQ / 2), v2 = read_row(f, Y0 + 2 * SQ + SQ / 2);
          if (v1 < 0 || v1 != v2) unreadable++;
          else {
            int d = (at - v1) & MASK;
            if (d < 5000 && n_dec < MAXS) decoded[n_dec++] = d;
            if (pending_drawn == v1 && n_ad < MAXS)
              arr_dec[n_ad++] = (at - pending_arr) & MASK;
          }
          if (n_du < MAXS) dec_us[n_du++] = (int) (t1 - t0);
          av_frame_unref(sw);
        }
      }
      memmove(buf, au + sizeof(aud), len - au_len - sizeof(aud));
      len -= au_len + sizeof(aud);
      scanned = 0;
    }
  }
  printf("decoder %s, %d thread(s): frames %d, unreadable %d\n", dec, threads, frames, unreadable);
  printf("ms:\n");
  stats("drawn -> arrived here", arrived, n_arr);
  stats("arrived -> decoded", arr_dec, n_ad);
  stats("drawn -> decoded here", decoded, n_dec);
  stats_us("decode call (send -> out)", dec_us, n_du);
  return 0;
}
