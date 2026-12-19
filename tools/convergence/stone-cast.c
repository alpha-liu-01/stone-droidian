/* stone-cast: the nested GNOME Shell's frames, H.264-encoded by the phone's
 * hardware encoder, served over TCP (docs/desktop-convergence.md, route C).
 *
 *   stone-cast [-l ADDR] [-p PORT] [-w WIDTH -h HEIGHT] [-r FPS] [-b BITRATE]
 *              [-g SECONDS] [-n] [-k] [-m] [-H] [-F] [-o FILE]
 *              [-I SECONDS] [-x COMMAND]
 *
 * -F  presentation times in fixed 1/FPS steps instead of real time (see
 *     real_ts below); -o FILE  the stream as sent also written to FILE
 *
 * The receiver (the client):
 *   -I SECONDS  exit with status 75 after SECONDS without one (counted from
 *               the start, and from each time it leaves); the stone-desktop
 *               package then stops the external desktop
 *   -x COMMAND  run "COMMAND arrived" when one connects after none for a
 *               minute or more (a reconnect, such as after the stream
 *               restarts, doesn't count; $XDG_RUNTIME_DIR/stone-cast-receiver
 *               is touched each second while one is connected, so it holds
 *               across restarts), and "COMMAND left" when it goes
 *   The receiver's refresh rate (stone-input keeps what it reports in
 *   ${XDG_CACHE_HOME:-~/.cache}/stone/receiver, WIDTHxHEIGHT@RATE; read again
 *   when it changes): when it is lower than FPS, at most that many frames a
 *   second are encoded. A frame that comes too soon after the last waits
 *   for its turn, and then the newest picture is encoded, so the last
 *   change of a burst still goes out. A 60 Hz board showed only half of a
 *   120 Hz desktop's frames, but had to decode them all (each frame needs
 *   the one before); this halves its decoder's work and the encoder's.
 *   A receiver that vanishes without closing (its cable pulled, the
 *   computer asleep) is noticed by TCP keepalives within about 15 s. While
 *   there is none, frames aren't encoded; one that connects gets the last
 *   frame again.
 *
 * Capture, from FuriLabs' screencast (io.furios.Mutter.ScreenCast) on the
 * session bus:
 *   default  memfd backend: RequestFrame is polled at FPS; a new frame is
 *            one whose shared-header counter moved (BGRX, read back by mutter)
 *   -n       native-buffer backend: mutter blits each frame on the GPU into
 *            one of three gralloc buffers and pushes FrameReady; their
 *            dma-bufs are mapped here. Asks for cpu-read buffers (linear and
 *            cached; mutter's patch 0011), without fences. RequestFrame is
 *            still sent at FPS, to ask for the next capture.
 *
 * Encoding: the vendor's Codec2 H.264 encoder through Android's NDK
 * MediaCodec (libmediandk.so, loaded through libhybris; libdroidmedia's
 * droid_media_init() starts the binder thread pool). Each frame is converted
 * (libyuv) straight into the codec's input buffer. Format: NV12, CBR,
 * Baseline profile (CAVLC: about 6 ms faster per 1080p frame than High's
 * CABAC on this encoder, and no long tail), realtime priority, operating rate
 * 240, Qualcomm's low-latency mode, a header before each sync frame
 * (-H: High profile instead, for comparison). Default 40 Mbit/s (-b).
 *
 * Sync frames: one when a client connects (the encoder is asked for one,
 * and the last captured frame is encoded again, so a still screen shows at
 * once), and otherwise only every -g SECONDS (default 3600). A sync frame
 * at a fixed bitrate is squeezed hard, and the stream is TCP, so nothing is
 * lost that one would repair; they were every 2 s, which showed as a burst
 * of compression noise.
 *
 * Output: the access units (Annex B) to one TCP client at a time, with
 * TCP_NODELAY, each followed by an access unit delimiter (so a receiver
 * knows at once that the frame is complete). A new client gets the stream
 * from the next sync frame. -l: the address to listen on (default all;
 * anyone who can reach it sees the desktop, so the stone-desktop package
 * listens on the USB link's address).
 *
 * Size and rate: the encoder takes at most 489,600 macroblocks a second
 * (1080p60). For 120 fps that means 1360x768 at most: run the nested desktop
 * at NESTED_RES=1360x768@120 and stone-cast -n -w 1360 -h 768 -r 120
 * -b 16000000; at 1920x1080@120 or 1366x768@120 the encoder takes no frame.
 *
 * -k  keep encoding at FPS when nothing changed (repeats the last frame;
 *     memfd backend only)
 * -m  measure: read latency-clock.py's barcode from each captured frame;
 *     print, each second, drawn -> captured and drawn -> encoded, and send
 *     each frame's drawn and encoded times in an SEI ahead of it (stone-recv
 *     and pocketdesk-view -m read them)
 *
 * STONE_CAST_DUMP=FILE (with -n): write the 30th frame's buffer as raw
 * pixels, to check the buffer's layout.
 *
 * View on the computer: pocketdesk-view (PocketDesk, github.com/alpha-liu-01/pocketdesk).
 *
 * Build on the phone (gcc, libdroidmedia-dev, libyuv-dev, libglib2.0-dev):
 *   gcc -O2 -I/usr/include/droidmedia $(pkg-config --cflags gio-unix-2.0) \
 *       -o stone-cast stone-cast.c -ldroidmedia \
 *       /usr/lib/aarch64-linux-gnu/libhybris-common.so.1 -lyuv \
 *       $(pkg-config --libs gio-unix-2.0) -ldl -lpthread
 * Run as the session user with the session's environment (the hybris
 * preload, DBUS_SESSION_BUS_ADDRESS).
 */
#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <droidmedia.h>
#include <gio/gio.h>
#include <gio/gunixfdlist.h>
#include <libyuv.h>
#include <linux/dma-buf.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define BUS "io.furios.Mutter.ScreenCast"
#define PATH "/io/furios/Mutter/ScreenCast"
#define IFACE "io.furios.Mutter.ScreenCast"

static int64_t now_us(void) {
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t) ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}
static int64_t realtime_ms24(void) {
  struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
  return ((int64_t) ts.tv_sec * 1000 + ts.tv_nsec / 1000000) & 0xffffff;
}

/* ---- the NDK encoder ---- */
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
static AMediaCodec *(*codec_create_enc)(const char *);
static int (*codec_configure)(AMediaCodec *, const AMediaFormat *, void *, void *, uint32_t);
static int (*codec_start)(AMediaCodec *);
static ssize_t (*codec_deq_in)(AMediaCodec *, int64_t);
static uint8_t *(*codec_get_in)(AMediaCodec *, size_t, size_t *);
static int (*codec_queue_in)(AMediaCodec *, size_t, int64_t, size_t, uint64_t, uint32_t);
static ssize_t (*codec_deq_out)(AMediaCodec *, AMediaCodecBufferInfo *, int64_t);
static uint8_t *(*codec_get_out)(AMediaCodec *, size_t, size_t *);
static int (*codec_release_out)(AMediaCodec *, size_t, int);
static AMediaFormat *(*codec_get_in_fmt)(AMediaCodec *);
static int (*codec_set_params)(AMediaCodec *, const AMediaFormat *);

static AMediaCodec *codec;
static int enc_w, enc_h, enc_stride, enc_slice;
static int64_t frame_us, frame_no;
/* Presentation times: the real time of each frame (microseconds since the
 * first), not frame number x 1/FPS. Frames come only when the desktop
 * changes, often 60-80 a second at 120 Hz; stamped 1/120 s apart, the
 * encoder's rate control swung between QP 1 and QP 51 (the coarsest) for
 * seconds at a time while a video played: big blocks of colour that cleared
 * up a few seconds later. With real times its worst frame was QP 20 on the
 * same video (measured with -o and a decode of the QP). -F: the old fixed
 * steps, for comparison. */
static int real_ts = 1;
static int64_t ts_start, ts_last, out_no;

/* ---- the client socket, written from the output thread ---- */
static pthread_mutex_t client_lock = PTHREAD_MUTEX_INITIALIZER;
static int client_fd = -1;
static int client_synced;
static volatile int want_resend;   /* a client connected: a sync frame, now */

/* ---- the receiver's comings and goings (-I, -x) ---- */
#define EXIT_IDLE 75
#define ABSENT_S 60
static int idle_exit_s;
static const char *hook;
static char presence[512];
static int64_t gone_since;         /* main thread: no client since (0: one now) */

static void run_hook(const char *what) {
  if (!hook) return;
  char cmd[1024];
  snprintf(cmd, sizeof(cmd), "%s %s", hook, what);
  pid_t p = fork();
  if (p == 0) {
    execl("/bin/sh", "sh", "-c", cmd, (char *) NULL);
    _exit(127);
  }
}

/* ---- the receiver's refresh rate: at most that many frames a second ---- */
static int stream_fps;
static int cap_hz;
static int64_t min_interval_us, last_encode_us;
static char receiver_file[512];
static time_t receiver_mtime;

static void check_receiver_rate(void) {
  struct stat st;
  if (!receiver_file[0] || stat(receiver_file, &st) || st.st_mtime == receiver_mtime) return;
  receiver_mtime = st.st_mtime;
  FILE *f = fopen(receiver_file, "r");
  int w = 0, h = 0, hz = 0;
  if (f) { if (fscanf(f, "%dx%d@%d", &w, &h, &hz) != 3) hz = 0; fclose(f); }
  int cap = (hz > 0 && hz < stream_fps) ? hz : 0;
  if (cap == cap_hz) return;
  cap_hz = cap;
  min_interval_us = cap ? 1000000 / cap : 0;
  if (cap) fprintf(stderr, "receiver at %d Hz: at most %d frames a second\n", hz, cap);
  else fprintf(stderr, "receiver at %d Hz: frames at the desktop's rate (%d)\n", hz, stream_fps);
}

static void touch_presence(void) {
  if (!presence[0]) return;
  int fd = open(presence, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
  if (fd >= 0) { futimens(fd, NULL); close(fd); }
}

/* a receiver connected: "arrived" unless one was here within the minute */
static void receiver_connected(void) {
  struct stat st;
  struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
  int absent = !presence[0] || stat(presence, &st) || ts.tv_sec - st.st_mtime >= ABSENT_S;
  touch_presence();
  if (absent) run_hook("arrived");
}

/* ---- stats, per second ---- */
#define MAXQ 1024
static pthread_mutex_t stat_lock = PTHREAD_MUTEX_INITIALIZER;
static int64_t queued_at[MAXQ];
static int64_t drawn_ms[MAXQ];
static int64_t enc_sum, enc_max; static int enc_n; static long bytes_out;
static int sync_frames, new_frames, dropped;
static int64_t conv_sum; static int conv_n;
/* -o FILE: the stream as sent, also written to FILE (for measuring) */
static FILE *stream_dump;
static int measure;
static int64_t cap_sum, cap_max, encd_sum, encd_max; static int cap_n, encd_n;

/* latency-clock.py's barcode: 26 squares of 40 px from (60, 120), white
 * start, 24 bits of CLOCK_REALTIME ms, black stop. The green byte is at
 * offset 1 in both BGRX and RGBX. */
static int64_t read_barcode(const uint8_t *src, int stride) {
  int y = 120 + 20, value = 0;
  for (int i = 0; i < 26; i++) {
    const uint8_t *p = src + (size_t) y * stride + (size_t) (60 + i * 40 + 20) * 4;
    int bit = p[1] < 128;
    if (i == 0 && bit) return -1;
    if (i == 25 && !bit) return -1;
    if (i > 0 && i < 25) value = (value << 1) | bit;
  }
  return value;
}

static void send_all(int fd, const void *p, size_t n) {
  const char *c = p;
  while (n > 0) {
    ssize_t w = send(fd, c, n, MSG_NOSIGNAL);
    if (w <= 0) { close(fd); client_fd = -1; return; }
    c += w; n -= (size_t) w;
  }
}


static void deliver(const uint8_t *data, size_t size, int64_t ts_us, int key, int config) {
  int64_t t = now_us();
  /* the stats slot of this frame: frames come out in order (no B-frames) */
  int idx = real_ts ? (int) ((config ? out_no : out_no++) % MAXQ)
                    : (int) ((ts_us / frame_us) % MAXQ);
  int sync = key || config;
  pthread_mutex_lock(&stat_lock);
  if (!config && queued_at[idx]) {
    int64_t dt = t - queued_at[idx];
    enc_sum += dt; enc_n++; if (dt > enc_max) enc_max = dt;
    queued_at[idx] = 0;
    if (measure && drawn_ms[idx] >= 0) {
      int64_t d = (realtime_ms24() - drawn_ms[idx]) & 0xffffff;
      if (d < 5000) { encd_sum += d; encd_n++; if (d > encd_max) encd_max = d; }
    }
  }
  bytes_out += (long) size;
  if (key) sync_frames++;

  int64_t drawn = drawn_ms[idx];
  pthread_mutex_unlock(&stat_lock);

  if (stream_dump) {
    static const uint8_t aud_dump[] = { 0, 0, 0, 1, 0x09, 0xf0 };
    fwrite(data, 1, size, stream_dump);
    if (!config) fwrite(aud_dump, 1, sizeof(aud_dump), stream_dump);
    fflush(stream_dump);
  }
  pthread_mutex_lock(&client_lock);
  if (client_fd >= 0) {
    if (!client_synced && sync) client_synced = 1;
    if (client_synced) {
      static const uint8_t aud[] = { 0, 0, 0, 1, 0x09, 0xf0 };
      if (measure && !config) {
        /* SEI user data unregistered: "STONECAST-LATNCY" (16 bytes, no zero
         * byte), then the drawn and encoded times (CLOCK_REALTIME ms mod
         * 2^24) as 6 hex digits each, so no emulation prevention is needed */
        uint8_t sei[64]; int n = 0;
        sei[n++] = 0; sei[n++] = 0; sei[n++] = 0; sei[n++] = 1;
        sei[n++] = 0x06; sei[n++] = 0x05; sei[n++] = 16 + 12;
        memcpy(sei + n, "STONECAST-LATNCY", 16); n += 16;
        snprintf((char *) sei + n, 13, "%06x%06x",
                 (unsigned) (drawn >= 0 ? drawn & 0xffffff : 0xffffff),
                 (unsigned) (realtime_ms24() & 0xffffff));
        n += 12;
        sei[n++] = 0x80;
        send_all(client_fd, sei, (size_t) n);
      }
      if (client_fd >= 0) send_all(client_fd, data, size);
      /* a raw H.264 parser only knows a frame has ended when the next one
       * starts; the delimiter tells it at once */
      if (client_fd >= 0 && !config) send_all(client_fd, aud, sizeof(aud));
    }
  }
  pthread_mutex_unlock(&client_lock);
}

static void *output_thread(void *arg) {
  (void) arg;
  for (;;) {
    AMediaCodecBufferInfo info;
    ssize_t idx = codec_deq_out(codec, &info, 20000);
    if (idx < 0) continue;
    size_t cap;
    uint8_t *out = codec_get_out(codec, (size_t) idx, &cap);
    if (out && info.size > 0)
      deliver(out + info.offset, (size_t) info.size, info.presentationTimeUs,
              info.flags & 1 /* key frame */, info.flags & 2 /* codec config */);
    codec_release_out(codec, (size_t) idx, 0);
  }
  return NULL;
}

#define LOAD(var, name) do { var = android_dlsym(ndk, name); if (!var) { fprintf(stderr, "no %s\n", name); exit(1); } } while (0)

static int gop_seconds = 3600;

/* Ask the encoder to make the next frame a sync frame */
static void request_sync(void) {
  if (!codec || !codec_set_params) return;
  AMediaFormat *p = fmt_new();
  fmt_set_i32(p, "request-sync", 0);
  if (codec_set_params(codec, p)) fprintf(stderr, "request-sync failed\n");
}

static void setup_encoder(int w, int h, int fps, int bitrate, int high) {
  if (!droid_media_init()) { fprintf(stderr, "droid_media_init failed\n"); exit(1); }
  void *ndk = android_dlopen("libmediandk.so", RTLD_NOW);
  if (!ndk) { fprintf(stderr, "libmediandk.so not loaded\n"); exit(1); }
  LOAD(fmt_new, "AMediaFormat_new");
  LOAD(fmt_set_str, "AMediaFormat_setString");
  LOAD(fmt_set_i32, "AMediaFormat_setInt32");
  LOAD(fmt_set_f, "AMediaFormat_setFloat");
  LOAD(fmt_get_i32, "AMediaFormat_getInt32");
  LOAD(codec_create_enc, "AMediaCodec_createEncoderByType");
  LOAD(codec_configure, "AMediaCodec_configure");
  LOAD(codec_start, "AMediaCodec_start");
  LOAD(codec_deq_in, "AMediaCodec_dequeueInputBuffer");
  LOAD(codec_get_in, "AMediaCodec_getInputBuffer");
  LOAD(codec_queue_in, "AMediaCodec_queueInputBuffer");
  LOAD(codec_deq_out, "AMediaCodec_dequeueOutputBuffer");
  LOAD(codec_get_out, "AMediaCodec_getOutputBuffer");
  LOAD(codec_release_out, "AMediaCodec_releaseOutputBuffer");
  LOAD(codec_get_in_fmt, "AMediaCodec_getInputFormat");
  codec_set_params = android_dlsym(ndk, "AMediaCodec_setParameters");

  AMediaFormat *fmt = fmt_new();
  fmt_set_str(fmt, "mime", "video/avc");
  fmt_set_i32(fmt, "width", w);
  fmt_set_i32(fmt, "height", h);
  fmt_set_i32(fmt, "color-format", 21);              /* NV12 */
  fmt_set_i32(fmt, "bitrate", bitrate);
  fmt_set_i32(fmt, "bitrate-mode", 2);               /* CBR */
  fmt_set_i32(fmt, "frame-rate", fps);
  fmt_set_i32(fmt, "i-frame-interval", gop_seconds);
  fmt_set_i32(fmt, "prepend-sps-pps-to-idr-frames", 1);
  if (!high) fmt_set_i32(fmt, "profile", 1);         /* Baseline */
  fmt_set_i32(fmt, "priority", 0);                   /* realtime */
  fmt_set_f(fmt, "operating-rate", 240.0f);
  fmt_set_i32(fmt, "vendor.qti-ext-enc-low-latency.enable", 1);

  codec = codec_create_enc("video/avc");
  if (!codec) { fprintf(stderr, "createEncoderByType failed\n"); exit(1); }
  if (codec_configure(codec, fmt, NULL, NULL, 1)) { fprintf(stderr, "configure failed\n"); exit(1); }
  if (codec_start(codec)) { fprintf(stderr, "start failed\n"); exit(1); }
  AMediaFormat *in_fmt = codec_get_in_fmt(codec);
  enc_w = w; enc_h = h; enc_stride = w; enc_slice = h;
  if (in_fmt) { fmt_get_i32(in_fmt, "stride", &enc_stride); fmt_get_i32(in_fmt, "slice-height", &enc_slice); }
  if (enc_stride < w) enc_stride = w;
  if (enc_slice < h) enc_slice = h;
  frame_us = 1000000 / fps;
  pthread_t th; pthread_create(&th, NULL, output_thread, NULL);
  fprintf(stderr, "encoder: %dx%d@%d, %d bit/s, %s profile, input stride %d slice %d\n",
          w, h, fps, bitrate, high ? "High" : "Baseline", enc_stride, enc_slice);
}

/* Convert one frame straight into the codec's input buffer and queue it.
 * abgr: RGBX in memory (native buffers); else BGRX (memfd). */
static void encode_frame(const uint8_t *src, int src_stride, int abgr, int64_t drawn) {
  ssize_t idx = codec_deq_in(codec, 10000);
  if (idx < 0) { dropped++; return; }
  size_t cap;
  uint8_t *in = codec_get_in(codec, (size_t) idx, &cap);
  int64_t c0 = now_us();
  uint8_t *uv = in + (size_t) enc_stride * enc_slice;
  if (abgr) ABGRToNV12(src, src_stride, in, enc_stride, uv, enc_stride, enc_w, enc_h);
  else ARGBToNV12(src, src_stride, in, enc_stride, uv, enc_stride, enc_w, enc_h);
  conv_sum += now_us() - c0; conv_n++;
  pthread_mutex_lock(&stat_lock);
  queued_at[frame_no % MAXQ] = now_us();
  drawn_ms[frame_no % MAXQ] = drawn;
  pthread_mutex_unlock(&stat_lock);
  int64_t pts = frame_no * frame_us;
  if (real_ts) {
    if (!ts_start) ts_start = now_us();
    pts = now_us() - ts_start;
    if (pts <= ts_last) pts = ts_last + 1;
    ts_last = pts;
  }
  codec_queue_in(codec, (size_t) idx, 0, (size_t) enc_stride * enc_slice * 3 / 2,
                 (uint64_t) pts, 0);
  frame_no++;
}

static void note_capture(int64_t drawn) {
  if (drawn < 0) return;
  int64_t d = (realtime_ms24() - drawn) & 0xffffff;
  if (d < 5000) { cap_sum += d; cap_n++; if (d > cap_max) cap_max = d; }
}

/* Each second: has the receiver gone? It never sends on this connection, so
 * anything to read is its end (or keepalives giving up); then -x and -I. */
static void check_receiver(void) {
  pthread_mutex_lock(&client_lock);
  if (client_fd >= 0) {
    char buf[256];
    ssize_t n = recv(client_fd, buf, sizeof(buf), MSG_DONTWAIT);
    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
      fprintf(stderr, "client gone (%s)\n", n == 0 ? "closed" : strerror(errno));
      close(client_fd); client_fd = -1;
    }
  }
  int have = client_fd >= 0;
  pthread_mutex_unlock(&client_lock);
  int64_t t = now_us();
  if (have) {
    touch_presence();
    gone_since = 0;
    return;
  }
  if (!gone_since) { gone_since = t; run_hook("left"); }
  if (idle_exit_s > 0 && t - gone_since >= (int64_t) idle_exit_s * 1000000) {
    fprintf(stderr, "no receiver for %d s: exiting\n", idle_exit_s);
    fflush(stderr);
    _exit(EXIT_IDLE);
  }
}

static gboolean print_stats(gpointer data) {
  (void) data;
  check_receiver();
  check_receiver_rate();
  pthread_mutex_lock(&stat_lock);
  fprintf(stderr, "new frames %d, encoded %d, dropped %d: encode avg %.1f max %.1f ms; convert avg %.1f ms; %.1f Mbit/s; sync frames %d; client %s\n",
          new_frames, enc_n, dropped, enc_n ? enc_sum / 1000.0 / enc_n : 0, enc_max / 1000.0,
          conv_n ? conv_sum / 1000.0 / conv_n : 0, bytes_out * 8 / 1e6, sync_frames,
          client_fd >= 0 ? (client_synced ? "streaming" : "waiting for sync") : "none");
  if (measure)
    fprintf(stderr, "  measured: drawn -> captured avg %.1f max %lld ms (%d); drawn -> encoded avg %.1f max %lld ms (%d)\n",
            cap_n ? (double) cap_sum / cap_n : 0, (long long) cap_max, cap_n,
            encd_n ? (double) encd_sum / encd_n : 0, (long long) encd_max, encd_n);
  cap_sum = cap_max = encd_sum = encd_max = 0; cap_n = encd_n = 0;
  enc_sum = enc_max = 0; enc_n = 0; bytes_out = 0; sync_frames = 0;
  pthread_mutex_unlock(&stat_lock);
  new_frames = dropped = 0; conv_sum = 0; conv_n = 0;
  return G_SOURCE_CONTINUE;
}

/* ---- the server ---- */
static void *accept_thread(void *arg) {
  int srv = *(int *) arg;
  for (;;) {
    int fd = accept(srv, NULL, NULL);
    if (fd < 0) continue;
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    /* a receiver that vanishes without closing: keepalives after 5 s of
     * quiet, 3 unanswered 2 s apart; unacknowledged data for 10 s */
    int idle = 5, intvl = 2, cnt = 3; unsigned utimeout = 10000;
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, sizeof(intvl));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof(cnt));
    setsockopt(fd, IPPROTO_TCP, TCP_USER_TIMEOUT, &utimeout, sizeof(utimeout));
    pthread_mutex_lock(&client_lock);
    if (client_fd >= 0) close(client_fd);
    client_fd = fd; client_synced = 0;
    want_resend = 1;
    pthread_mutex_unlock(&client_lock);
    fprintf(stderr, "client connected\n");
    receiver_connected();
  }
  return NULL;
}

static int srv_fd;
static void setup_server(const char *addr, int port) {
  srv_fd = socket(AF_INET, SOCK_STREAM, 0);
  int one = 1;
  setsockopt(srv_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  struct sockaddr_in sa = { .sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = INADDR_ANY };
  if (addr && inet_pton(AF_INET, addr, &sa.sin_addr) != 1) { fprintf(stderr, "bad address %s\n", addr); exit(2); }
  if (bind(srv_fd, (struct sockaddr *) &sa, sizeof(sa)) || listen(srv_fd, 1)) { perror("listen"); exit(1); }
  pthread_t th; pthread_create(&th, NULL, accept_thread, &srv_fd);
  fprintf(stderr, "listening on %s port %d\n", addr ? addr : "all addresses", port);
}

/* ---- the screencast ---- */
static GVariant *call(GDBusConnection *bus, const char *path, const char *iface,
                      const char *method, GVariant *args, const char *out, GUnixFDList **out_fds) {
  GError *err = NULL;
  GVariant *r = g_dbus_connection_call_with_unix_fd_list_sync(
      bus, BUS, path, iface, method, args, out ? G_VARIANT_TYPE(out) : NULL,
      G_DBUS_CALL_FLAGS_NONE, 5000, NULL, out_fds, NULL, &err);
  if (!r) { fprintf(stderr, "%s: %s\n", method, err->message); exit(1); }
  return r;
}

typedef struct { GDBusConnection *bus; char *stream; } Ctx;

static gboolean request_tick(gpointer data) {
  Ctx *c = data;
  g_dbus_connection_call(c->bus, BUS, c->stream, IFACE ".Stream", "RequestFrame", NULL, NULL,
                         G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL, NULL);
  return G_SOURCE_CONTINUE;
}

/* native buffers */
#define NSLOTS 8
static int nslots, slot_stride;
static uint8_t *slot_map[NSLOTS];
static int slot_fd[NSLOTS];
static int last_slot = -1;

/* Encode a native buffer slot (the dma-buf synced around the read) */
static void encode_slot(int slot, int fresh) {
  struct dma_buf_sync sync = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
  ioctl(slot_fd[slot], DMA_BUF_IOCTL_SYNC, &sync);
  const uint8_t *src = slot_map[slot];
  static int dumped;
  const char *dump = getenv("STONE_CAST_DUMP");
  if (fresh && dump && !dumped && frame_no == 30) {
    FILE *f = fopen(dump, "wb");
    if (f) { fwrite(src, 1, (size_t) slot_stride * enc_h, f); fclose(f); }
    dumped = 1;
  }
  int64_t drawn = (measure && fresh) ? read_barcode(src, slot_stride) : -1;
  if (fresh) { note_capture(drawn); new_frames++; }
  encode_frame(src, slot_stride, 1, drawn);
  sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
  ioctl(slot_fd[slot], DMA_BUF_IOCTL_SYNC, &sync);
}

static void setup_native(GDBusConnection *bus, const char *stream, int *w, int *h) {
  GUnixFDList *fds = NULL;
  GVariant *r = call(bus, stream, IFACE ".Stream", "GetNativeBufferHandle", NULL, "(a{sv})", &fds);
  GVariant *info = g_variant_get_child_value(r, 0);
  guint32 width = 0, height = 0, stride_px = 0, usage = 0; gint32 fmt = 0;
  g_variant_lookup(info, "width", "u", &width);
  g_variant_lookup(info, "height", "u", &height);
  g_variant_lookup(info, "stride_pixels", "u", &stride_px);
  g_variant_lookup(info, "hal_format", "i", &fmt);
  g_variant_lookup(info, "usage", "u", &usage);
  fprintf(stderr, "native buffers: %ux%u stride %u px, HAL format %d, usage %#x\n", width, height, stride_px, fmt, usage);
  *w = (int) width; *h = (int) height;
  slot_stride = (int) stride_px * 4;
  GVariant *bufs = g_variant_lookup_value(info, "buffers", G_VARIANT_TYPE("aa{sv}"));
  nslots = (int) g_variant_n_children(bufs);
  for (int i = 0; i < nslots && i < NSLOTS; i++) {
    GVariant *one = g_variant_get_child_value(bufs, (gsize) i);
    guint32 slot = 0; g_variant_lookup(one, "slot", "u", &slot);
    GVariant *fdv = g_variant_lookup_value(one, "fds", G_VARIANT_TYPE("ah"));
    /* the native handle carries several fds; the buffer is the one big
     * enough for the frame (the other: gralloc metadata) */
    size_t need = (size_t) slot_stride * height, best = 0; int best_fd = -1;
    for (gsize k = 0; k < g_variant_n_children(fdv); k++) {
      gint32 fi; g_variant_get_child(fdv, k, "h", &fi);
      int fd = g_unix_fd_list_get(fds, fi, NULL);
      off_t sz = lseek(fd, 0, SEEK_END);
      if (sz > 0 && (size_t) sz >= need && (size_t) sz > best) { best = (size_t) sz; best_fd = fd; }
    }
    if (best_fd < 0 || slot >= NSLOTS) { fprintf(stderr, "slot %u: no buffer\n", slot); exit(1); }
    if (best != need)
      fprintf(stderr, "slot %u: buffer is %zu bytes, %zu expected: not linear? (mutter without cpu-read?)\n", slot, best, need);
    slot_map[slot] = mmap(NULL, best, PROT_READ, MAP_SHARED, best_fd, 0);
    if (slot_map[slot] == MAP_FAILED) { perror("mmap"); exit(1); }
    slot_fd[slot] = best_fd;
  }
}

/* The newest frame, its turn come */
static guint pending_timer;
static gboolean encode_pending(gpointer data) {
  (void) data;
  pending_timer = 0;
  if (client_fd >= 0 && last_slot >= 0) {
    last_encode_us = now_us();
    encode_slot(last_slot, 1);
  }
  return G_SOURCE_REMOVE;
}

static void on_frame_ready(GDBusConnection *c, const char *sender, const char *path, const char *iface,
                           const char *name, GVariant *params, gpointer data) {
  (void) c; (void) sender; (void) path; (void) iface; (void) data;
  if (strcmp(name, "FrameReady") && strcmp(name, "FrameReadyWithDamage")) return;
  guint32 seq, slot;
  g_variant_get_child(params, 0, "u", &seq);
  g_variant_get_child(params, 1, "u", &slot);
  if (slot >= NSLOTS || !slot_map[slot]) return;
  if (want_resend) { want_resend = 0; request_sync(); }
  last_slot = (int) slot;
  /* no receiver: nothing to encode for (one that connects gets this frame) */
  if (client_fd < 0) { new_frames++; return; }
  /* faster than the receiver shows: wait for this frame's turn */
  int64_t t = now_us();
  if (min_interval_us && t - last_encode_us < min_interval_us) {
    if (!pending_timer) {
      guint ms = (guint) ((min_interval_us - (t - last_encode_us) + 999) / 1000);
      pending_timer = g_timeout_add(ms ? ms : 1, encode_pending, NULL);
    }
    new_frames++;
    return;
  }
  last_encode_us = t;
  encode_slot((int) slot, 1);
}

/* native buffers: ask for the next capture; when a client has just
 * connected, encode the last frame again as a sync frame, so it gets a
 * picture even if the screen stays still */
static gboolean native_tick(gpointer data) {
  request_tick(data);
  if (want_resend && last_slot >= 0) {
    want_resend = 0;
    request_sync();
    encode_slot(last_slot, 0);
  }
  return G_SOURCE_CONTINUE;
}

/* memfd: meta-furios-screen-cast-memfd-protocol.h */
typedef struct __attribute__((packed)) {
  uint32_t magic, version, width, height, stride, format;
  uint32_t n_slots, slot_bytes, header_bytes, reserved0;
  uint32_t last_slot, seq;
  uint64_t pts_ns, reserved1;
} MemfdHeader;
static volatile MemfdHeader *hdr;
static uint8_t *memfd_map;
static uint32_t last_seq;
static int keep;

static gboolean memfd_tick(gpointer data) {
  request_tick(data);
  uint32_t seq = hdr->seq;
  int fresh = seq != last_seq;
  int resend = want_resend && last_seq;
  if (resend || (want_resend && fresh)) { want_resend = 0; request_sync(); }
  if (!fresh && !resend && !(keep && last_seq)) return G_SOURCE_CONTINUE;
  last_seq = seq;
  const uint8_t *src = memfd_map + hdr->header_bytes + (size_t) hdr->last_slot * hdr->slot_bytes;
  int64_t drawn = (measure && fresh) ? read_barcode(src, (int) hdr->stride) : -1;
  if (fresh) { note_capture(drawn); new_frames++; }
  if (client_fd < 0) return G_SOURCE_CONTINUE;
  if (min_interval_us && !resend && now_us() - last_encode_us < min_interval_us) {
    last_seq = seq - 1;   /* still new at the next tick */
    return G_SOURCE_CONTINUE;
  }
  last_encode_us = now_us();
  encode_frame(src, (int) hdr->stride, 0, drawn);
  return G_SOURCE_CONTINUE;
}

int main(int argc, char **argv) {
  int port = 5600, width = 1920, height = 1080, fps = 60, bitrate = 40000000, native = 0, high = 0;
  const char *listen_addr = NULL;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-p") && i + 1 < argc) port = atoi(argv[++i]);
    else if (!strcmp(argv[i], "-l") && i + 1 < argc) listen_addr = argv[++i];
    else if (!strcmp(argv[i], "-g") && i + 1 < argc) gop_seconds = atoi(argv[++i]);
    else if (!strcmp(argv[i], "-F")) real_ts = 0;
    else if (!strcmp(argv[i], "-o") && i + 1 < argc) stream_dump = fopen(argv[++i], "wb");
    else if (!strcmp(argv[i], "-w") && i + 1 < argc) width = atoi(argv[++i]);
    else if (!strcmp(argv[i], "-h") && i + 1 < argc) height = atoi(argv[++i]);
    else if (!strcmp(argv[i], "-r") && i + 1 < argc) fps = atoi(argv[++i]);
    else if (!strcmp(argv[i], "-b") && i + 1 < argc) bitrate = atoi(argv[++i]);
    else if (!strcmp(argv[i], "-k")) keep = 1;
    else if (!strcmp(argv[i], "-m")) measure = 1;
    else if (!strcmp(argv[i], "-n")) native = 1;
    else if (!strcmp(argv[i], "-H")) high = 1;
    else if (!strcmp(argv[i], "-I") && i + 1 < argc) idle_exit_s = atoi(argv[++i]);
    else if (!strcmp(argv[i], "-x") && i + 1 < argc) hook = argv[++i];
    else { fprintf(stderr, "usage: %s [-l ADDR] [-p PORT] [-w W -h H] [-r FPS] [-b BITRATE] [-g SECONDS] [-n] [-k] [-m] [-H] [-F] [-o FILE] [-I SECONDS] [-x COMMAND]\n", argv[0]); return 2; }
  }
  signal(SIGPIPE, SIG_IGN);
  signal(SIGCHLD, SIG_IGN);   /* -x's commands: not waited for */
  const char *rt = getenv("XDG_RUNTIME_DIR");
  if (rt) snprintf(presence, sizeof(presence), "%s/stone-cast-receiver", rt);
  const char *cache = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
  if (cache && *cache) snprintf(receiver_file, sizeof(receiver_file), "%s/stone/receiver", cache);
  else if (home) snprintf(receiver_file, sizeof(receiver_file), "%s/.cache/stone/receiver", home);
  gone_since = now_us();

  GError *err = NULL;
  GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
  if (!bus) { fprintf(stderr, "session bus: %s\n", err->message); return 1; }
  GVariantBuilder b;
  g_variant_builder_init(&b, G_VARIANT_TYPE("a{sv}"));
  GVariant *r = call(bus, PATH, IFACE, "CreateSession", g_variant_new("(a{sv})", &b), "(o)", NULL);
  char *session; g_variant_get(r, "(o)", &session); g_variant_unref(r);
  g_variant_builder_init(&b, G_VARIANT_TYPE("a{sv}"));
  g_variant_builder_add(&b, "{sv}", "backend", g_variant_new_string(native ? "native-buffer" : "memfd"));
  g_variant_builder_add(&b, "{sv}", "width", g_variant_new_uint32(width));
  g_variant_builder_add(&b, "{sv}", "height", g_variant_new_uint32(height));
  if (native) {
    g_variant_builder_add(&b, "{sv}", "use-fences", g_variant_new_boolean(FALSE));
    g_variant_builder_add(&b, "{sv}", "cpu-read", g_variant_new_boolean(TRUE));
  }
  r = call(bus, session, IFACE ".Session", "CreateStream", g_variant_new("(a{sv})", &b), "(o)", NULL);
  static Ctx ctx;
  ctx.bus = bus;
  g_variant_get(r, "(o)", &ctx.stream); g_variant_unref(r);
  g_variant_unref(call(bus, session, IFACE ".Session", "Start", NULL, NULL, NULL));

  if (native) {
    setup_native(bus, ctx.stream, &width, &height);
  } else {
    GUnixFDList *fds = NULL;
    r = call(bus, ctx.stream, IFACE ".Stream", "GetMemfd", NULL, "(h)", &fds);
    gint32 h; g_variant_get(r, "(h)", &h); g_variant_unref(r);
    int memfd = g_unix_fd_list_get(fds, h, &err);
    struct stat st; fstat(memfd, &st);
    memfd_map = mmap(NULL, st.st_size, PROT_READ, MAP_SHARED, memfd, 0);
    if (memfd_map == MAP_FAILED) { perror("mmap"); return 1; }
    hdr = (volatile MemfdHeader *) memfd_map;
    width = (int) hdr->width; height = (int) hdr->height;
    fprintf(stderr, "memfd stream: %dx%d stride %u format %u\n", width, height, hdr->stride, hdr->format);
  }

  stream_fps = fps;
  check_receiver_rate();
  setup_encoder(width, height, fps, bitrate, high);
  setup_server(listen_addr, port);

  if (native) {
    g_dbus_connection_signal_subscribe(bus, BUS, IFACE ".Stream", NULL, ctx.stream, NULL,
                                       G_DBUS_SIGNAL_FLAGS_NONE, on_frame_ready, NULL, NULL);
    g_timeout_add(1000 / fps, native_tick, &ctx);
  } else {
    g_timeout_add(1000 / fps, memfd_tick, &ctx);
  }
  g_timeout_add(1000, print_stats, NULL);
  g_main_loop_run(g_main_loop_new(NULL, FALSE));
  return 0;
}
