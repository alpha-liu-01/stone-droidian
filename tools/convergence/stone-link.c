/* stone-link: a receiver's link to the phone (stone-link.h) */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <glib-unix.h>
#include <glib.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "stone-audio.h"
#include "stone-link-audio.h"
#include "stone-link.h"

#define STREAM_PORT 5600
#define MAX_HEARD 20000

static const char *host;
static StoneLinkOptions opt;
static StoneLinkCallbacks cb;
static void *user;

/* the stream */
static int sock_fd = -1;
static uint8_t *buf;
static size_t cap = 1 << 22, len;
static int phone_away, phone_stopped;
static unsigned long st_wakeups, st_reads, st_bytes, st_frames;   /* stone_link_stream_stats */
static gint64 starting_until;

/* the control connection */
static int in_fd = -1;
static uint32_t in_seq, phone_version, phone_caps;
static uint64_t clip_sent, clip_got;

/* the sound */
static volatile int audio_on;
static int audio_fd = -1;
static volatile int mic_run;
static pthread_mutex_t audio_send_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t stats_lock = PTHREAD_MUTEX_INITIALIZER;
static int played, dropped, heard[MAX_HEARD], n_heard;

static void connect_input(int quiet);
static void connect_audio(int quiet);
static void links_now(void);

static int64_t realtime_us(void) {
  struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
  return (int64_t) ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static void status(const char *text) { if (cb.status) cb.status(text, user); }

static int send_all(int fd, const void *p, size_t n) {
  const char *c = p;
  while (n > 0) {
    ssize_t w = send(fd, c, n, MSG_NOSIGNAL);
    if (w < 0 && errno == EINTR) continue;
    if (w <= 0) return -1;
    c += w; n -= (size_t) w;
  }
  return 0;
}

static int recv_all(int fd, void *p, size_t n) {
  char *c = p;
  while (n > 0) {
    ssize_t r = recv(fd, c, n, 0);
    if (r < 0 && errno == EINTR) continue;
    if (r <= 0) return -1;
    c += r; n -= (size_t) r;
  }
  return 0;
}

/* A TCP connection to the phone, giving up after timeout_ms (a phone that
 * isn't there would otherwise hold the caller for a minute or two). The
 * socket is non-blocking; -1 with errno: ECONNREFUSED means the phone is
 * there but nothing listens. */
static int connect_tcp(int port, int timeout_ms) {
  int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0), e = 0;
  struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t) port) };
  inet_pton(AF_INET, host, &a.sin_addr);
  if (connect(fd, (struct sockaddr *) &a, sizeof(a)) == 0) return fd;
  if (errno != EINPROGRESS) { e = errno; close(fd); errno = e; return -1; }
  struct pollfd p = { .fd = fd, .events = POLLOUT };
  int r = poll(&p, 1, timeout_ms);
  socklen_t l = sizeof(e);
  if (r <= 0) e = r == 0 ? ETIMEDOUT : errno;
  else getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &l);
  if (e) { close(fd); errno = e; return -1; }
  return fd;
}

static int connect_blocking(int port) {
  int fd = connect_tcp(port, 1000);
  if (fd >= 0) fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) & ~O_NONBLOCK);
  return fd;
}

/* a phone that vanishes (its cable pulled) sends nothing more, and a still
 * desktop sends nothing either: keepalives after `idle` s of quiet, 3
 * unanswered a second apart */
static void keepalive(int fd, int idle) {
  int one = 1, intvl = 1, cnt = 3; unsigned utimeout = (unsigned) (idle + 3) * 1000;
  setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
  setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
  setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, sizeof(intvl));
  setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof(cnt));
  setsockopt(fd, IPPROTO_TCP, TCP_USER_TIMEOUT, &utimeout, sizeof(utimeout));
}

/* ---- the door ---- */

static const char *knock(void) {
  static char line[32];
  int fd = connect_tcp(STONE_DOOR_PORT, 700);
  if (fd < 0) return NULL;
  size_t n = 0;
  gint64 end = g_get_monotonic_time() + 3000000;
  struct pollfd p = { .fd = fd, .events = POLLIN };
  while (n < sizeof(line) - 1) {
    int left = (int) ((end - g_get_monotonic_time()) / 1000);
    if (left <= 0 || poll(&p, 1, left) <= 0) break;
    ssize_t r = recv(fd, line + n, sizeof(line) - 1 - n, 0);
    if (r <= 0) break;
    n += (size_t) r;
    if (memchr(line, '\n', n)) break;
  }
  close(fd);
  line[n] = 0;
  line[strcspn(line, "\r\n")] = 0;
  return n ? line : NULL;
}

void stone_link_knock(void) {
  const char *r = knock();
  if (!r) { printf("door: no answer\n"); fflush(stdout); return; }
  printf("phone: the external desktop is %s\n", r);
  fflush(stdout);
  if (!strcmp(r, "starting") || !strcmp(r, "running")) {
    starting_until = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;
    phone_stopped = 0;
    status(strcmp(r, "running") ? "Starting the external desktop…" : "Connecting…");
  } else if (!strcmp(r, "off")) {
    status("The external desktop is off: start it on the phone (autostart is off there)");
  } else {
    status("The phone couldn't start the external desktop");
  }
}

/* ---- the stream ---- */

static gboolean on_stream(gint fd, GIOCondition cond, gpointer data);

static int connect_stream(void) {
  int fd = connect_tcp(STREAM_PORT, 700);
  if (fd >= 0) keepalive(fd, 3);
  return fd;
}

/* No stream: why, from how the connection failed */
static void stream_refused(int e) {
  if (e == ECONNREFUSED) {
    /* back after being unreachable (plugged in again): ask for the desktop */
    if (phone_away) { phone_away = 0; stone_link_knock(); }
    if (g_get_monotonic_time() < starting_until) return;
    phone_stopped = 1;
    status("The external desktop isn't running. Click to start it.");
  } else {
    phone_away = 1; phone_stopped = 0;
    status("Waiting for the phone…");
  }
}

static void stream_connected(int fd) {
  sock_fd = fd; len = 0;
  phone_away = phone_stopped = 0; starting_until = 0;
  if (cb.stream_started) cb.stream_started(user);
  g_unix_fd_add(sock_fd, G_IO_IN | G_IO_HUP | G_IO_ERR, on_stream, NULL);
  status(NULL);
  printf("stream: connected\n");
  fflush(stdout);
  links_now();
}

static gboolean try_stream(gpointer data) {
  (void) data;
  int fd = connect_stream();
  if (fd < 0) { stream_refused(errno); return G_SOURCE_CONTINUE; }
  stream_connected(fd);
  return G_SOURCE_REMOVE;
}

static gboolean stream_lost(void) {
  fprintf(stderr, "stream closed; connecting again every second\n");
  close(sock_fd); sock_fd = -1; len = 0;
  status("Connecting…");
  g_timeout_add_seconds(1, try_stream, NULL);
  return G_SOURCE_REMOVE;
}

/* Each frame ends with stone-cast's access unit delimiter: hand it over as
 * soon as its last byte is here */
static gboolean on_stream(gint fd, GIOCondition cond, gpointer data) {
  static const uint8_t aud[] = { 0, 0, 0, 1, 0x09, 0xf0 };
  (void) data;
  if (cond & (G_IO_HUP | G_IO_ERR)) return stream_lost();
  st_wakeups++;
  /* what was looked through already: a frame's end isn't searched twice */
  size_t scanned = len > sizeof(aud) ? len - sizeof(aud) + 1 : 0;
  for (;;) {
    if (cap - len < 65536) { cap *= 2; buf = g_realloc(buf, cap); }
    ssize_t r = recv(fd, buf + len, cap - len, 0);
    if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
    if (r < 0 && errno == EINTR) continue;
    if (r <= 0) return stream_lost();
    len += (size_t) r;
    st_reads++; st_bytes += (unsigned long) r;
  }
  size_t off = 0, from = scanned;
  uint8_t *au;
  while ((au = memmem(buf + from, len - from, aud, sizeof(aud)))) {
    size_t n = (size_t) (au - (buf + off));
    if (n && cb.access_unit) cb.access_unit(buf + off, n, user);
    st_frames++;
    off += n + sizeof(aud);
    from = off;
  }
  if (off) { memmove(buf, buf + off, len - off); len -= off; }
  return G_SOURCE_CONTINUE;
}

int stone_link_streaming(void) { return sock_fd >= 0; }

void stone_link_stream_stats(unsigned long *wakeups, unsigned long *reads, unsigned long *bytes,
                             unsigned long *frames) {
  *wakeups = st_wakeups; *reads = st_reads; *bytes = st_bytes; *frames = st_frames;
  st_wakeups = st_reads = st_bytes = st_frames = 0;
}
int stone_link_stopped(void) { return sock_fd < 0 && phone_stopped; }

/* ---- input and sound connections ---- */

/* Right after the stream is back: every quarter second for five seconds (the
 * phone's services listen early, so this rarely takes more than one try) */
static int quick_tries;
static gboolean quick_links(gpointer data) {
  (void) data;
  if (sock_fd < 0) return G_SOURCE_REMOVE;
  int want_input = opt.flags & STONE_LINK_INPUT, want_audio = opt.flags & STONE_LINK_AUDIO;
  if (want_input && in_fd < 0) connect_input(1);
  if (want_audio && !audio_on) connect_audio(1);
  if (((want_input && in_fd < 0) || (want_audio && !audio_on)) && ++quick_tries < 20)
    return G_SOURCE_CONTINUE;
  if (want_input && in_fd < 0)
    fprintf(stderr, "stone-input on %s:%d: not there yet; view only for now, trying every 2 s\n", host, STONE_INPUT_PORT);
  return G_SOURCE_REMOVE;
}

static void links_now(void) {
  quick_tries = 0;
  if (quick_links(NULL) == G_SOURCE_CONTINUE) g_timeout_add(250, quick_links, NULL);
}

/* if they dropped later: every 2 s */
static gboolean keep_links(gpointer data) {
  (void) data;
  if (sock_fd < 0) return G_SOURCE_CONTINUE;
  if ((opt.flags & STONE_LINK_INPUT) && in_fd < 0) connect_input(1);
  if ((opt.flags & STONE_LINK_AUDIO) && !audio_on) connect_audio(1);
  return G_SOURCE_CONTINUE;
}

/* ---- the control connection ---- */

static void control_down(const char *why) {
  if (in_fd < 0) return;
  fprintf(stderr, "stone-input: %s\n", why);
  close(in_fd); in_fd = -1;
  phone_version = phone_caps = 0;
}

void stone_link_input(int type, int state, int32_t a, int32_t b) {
  if (in_fd < 0) return;
  struct stone_input_msg m = { .type = (uint8_t) type, .state = (uint8_t) state, .a = a, .b = b,
                               .seq = ++in_seq, .sent_us = (uint64_t) realtime_us() };
  if (send_all(in_fd, &m, sizeof(m))) control_down("send failed");
}

void stone_link_screen(int w, int h, int hz) {
  if (hz > 255) hz = 255;
  stone_link_input(SI_SCREEN, hz, w, h);
  printf("screen: %dx%d@%d\n", w, h, hz);
}

static uint64_t clip_hash(int kind, const void *p, size_t n) {
  uint64_t h = 1469598103934665603ULL ^ (uint64_t) kind;
  for (size_t i = 0; i < n; i++) { h ^= ((const uint8_t *) p)[i]; h *= 1099511628211ULL; }
  return h;
}

void stone_link_clipboard(int kind, const void *p, size_t n) {
  if (in_fd < 0 || !(phone_caps & STONE_CAP_CLIPBOARD) || n == 0 || n > STONE_CLIP_MAX) return;
  uint64_t h = clip_hash(kind, p, n);
  if (h == clip_sent || h == clip_got) return;     /* sent already, or it came from there */
  struct stone_input_msg m = { .type = SI_CLIPBOARD, .state = (uint8_t) kind, .a = (int32_t) n,
                               .seq = ++in_seq, .sent_us = (uint64_t) realtime_us() };
  if (send_all(in_fd, &m, sizeof(m)) || send_all(in_fd, p, n)) { control_down("send failed"); return; }
  clip_sent = h;
  printf("clipboard to the phone: %s, %zu bytes\n", kind == SI_CLIP_PNG ? "image" : "text", n);
}

static gboolean on_control(gint fd, GIOCondition cond, gpointer data) {
  (void) data;
  struct stone_input_msg m;
  if (fd != in_fd) return G_SOURCE_REMOVE;
  if (cond & (G_IO_HUP | G_IO_ERR) || recv_all(fd, &m, sizeof(m))) {
    control_down("connection closed");
    return G_SOURCE_REMOVE;
  }
  switch (m.type) {
  case SI_PING:
    if (cb.ping_reply) cb.ping_reply((int) (realtime_us() - (int64_t) m.sent_us), user);
    break;
  case SI_HELLO:
    phone_version = (uint32_t) m.a;
    phone_caps = (uint32_t) m.b;
    printf("phone: protocol %u, capabilities %#x\n", phone_version, phone_caps);
    fflush(stdout);
    if (cb.phone_hello) cb.phone_hello(phone_version, phone_caps, user);
    break;
  case SI_CLIPBOARD: {
    if (m.a < 0 || m.a > STONE_CLIP_MAX) { control_down("bad clipboard size"); return G_SOURCE_REMOVE; }
    uint8_t *p = g_malloc((size_t) m.a + 1);
    if (recv_all(fd, p, (size_t) m.a)) { g_free(p); control_down("connection closed"); return G_SOURCE_REMOVE; }
    clip_got = clip_hash(m.state, p, (size_t) m.a);
    printf("clipboard from the phone: %s, %d bytes\n", m.state == SI_CLIP_PNG ? "image" : "text", m.a);
    if (cb.clipboard) cb.clipboard(m.state, p, (size_t) m.a, user);
    g_free(p);
    break;
  }
  default:
    break;
  }
  return G_SOURCE_CONTINUE;
}

static void connect_input(int quiet) {
  int fd = connect_blocking(STONE_INPUT_PORT);
  if (fd < 0) {
    if (!quiet)
      fprintf(stderr, "stone-input on %s:%d: %s; view only for now\n", host, STONE_INPUT_PORT, strerror(errno));
    return;
  }
  keepalive(fd, 5);
  in_fd = fd;
  phone_version = phone_caps = 0;
  g_unix_fd_add(in_fd, G_IO_IN | G_IO_HUP | G_IO_ERR, on_control, NULL);
  printf("input: stone-input on %s:%d\n", host, STONE_INPUT_PORT);
  fflush(stdout);
  /* version 1: say hello; an older phone doesn't answer */
  stone_link_input(SI_HELLO, 0, STONE_PROTOCOL_VERSION,
                   (int32_t) (STONE_CAP_CLIPBOARD | STONE_CAP_MEDIA_KEYS |
                              ((opt.flags & STONE_LINK_MIC) ? STONE_CAP_MIC : 0)));
  if (cb.control_up) cb.control_up(user);
}

int stone_link_control_up(void) { return in_fd >= 0; }
uint32_t stone_link_phone_caps(void) { return phone_caps; }

/* ---- sound ---- */

/* The microphone, while the phone says an app records (SMON) */
static void *mic_thread(void *arg) {
  int fd = (int) (intptr_t) arg;
  size_t chunk = STONE_AUDIO_RATE / 100 * STONE_MIC_CHANNELS * 2;   /* 10 ms */
  char err[256];
  StoneAudioIn *in = stone_audio_in_open(STONE_AUDIO_RATE, STONE_MIC_CHANNELS, chunk, err, sizeof(err));
  if (!in) { fprintf(stderr, "microphone: %s\n", err); mic_run = 0; return NULL; }
  printf("microphone: recording for the phone\n");
  fflush(stdout);
  uint8_t *b = g_malloc(sizeof(struct stone_audio_chunk) + chunk);
  struct stone_audio_chunk *h = (struct stone_audio_chunk *) b;
  while (mic_run && audio_fd == fd) {
    if (stone_audio_in_read(in, b + sizeof(*h), chunk)) break;
    h->magic = STONE_AUDIO_MIC;
    h->bytes = (uint32_t) chunk;
    h->captured_us = (uint64_t) realtime_us();
    pthread_mutex_lock(&audio_send_lock);
    int bad = audio_fd != fd || send_all(fd, b, sizeof(*h) + chunk);
    pthread_mutex_unlock(&audio_send_lock);
    if (bad) break;
  }
  printf("microphone: stopped\n");
  fflush(stdout);
  g_free(b);
  stone_audio_in_close(in);
  mic_run = 0;
  return NULL;
}

static void set_mic(int fd, int on) {
  if (on && !mic_run && (opt.flags & STONE_LINK_MIC)) {
    mic_run = 1;
    pthread_t th;
    pthread_create(&th, NULL, mic_thread, (void *) (intptr_t) fd);
    pthread_detach(th);
  } else if (!on) {
    mic_run = 0;
  }
}

static void *audio_thread(void *arg) {
  int fd = (int) (intptr_t) arg;
  char err[256];
  StoneAudioOut *out = stone_audio_out_open(STONE_AUDIO_RATE, STONE_AUDIO_CHANNELS, opt.audio_target_ms,
                                            err, sizeof(err));
  if (!out) fprintf(stderr, "sound: %s (the microphone still works)\n", err);
  uint8_t *b = NULL; size_t bcap = 0;
  for (;;) {
    struct stone_audio_chunk h;
    if (recv_all(fd, &h, sizeof(h))) break;
    if (h.magic == STONE_AUDIO_HELLO) {
      printf("sound: phone protocol %llu\n", (unsigned long long) h.captured_us);
      fflush(stdout);
      continue;
    }
    if (h.magic == STONE_AUDIO_MIC_STATE) { set_mic(fd, h.captured_us != 0); continue; }
    if (h.magic != STONE_AUDIO_MAGIC || h.bytes > (1 << 20)) break;
    if (h.bytes > bcap) { bcap = h.bytes; b = g_realloc(b, bcap); }
    if (recv_all(fd, b, h.bytes)) break;
    if (!out) continue;
    int64_t lat = stone_audio_out_latency_us(out);
    int queued = 0;
    ioctl(fd, FIONREAD, &queued);
    /* behind (the two clocks drift apart): more than two chunks waiting, or
     * too much in the output; drop this one */
    if ((size_t) queued > 2 * (sizeof(h) + h.bytes) ||
        (lat >= 0 && lat > (int64_t) (opt.audio_target_ms + 15) * 1000)) {
      pthread_mutex_lock(&stats_lock); dropped++; pthread_mutex_unlock(&stats_lock);
      continue;
    }
    if (stone_audio_out_write(out, b, h.bytes)) break;
    pthread_mutex_lock(&stats_lock);
    played++;
    if (opt.clock_offset_ns && lat >= 0 && n_heard < MAX_HEARD) {
      /* the phone's capture time on this clock, against now + latency */
      int64_t captured_here = (int64_t) h.captured_us - opt.clock_offset_ns / 1000;
      int d = (int) ((realtime_us() + lat - captured_here) / 1000);
      if (d >= 0 && d < 5000) heard[n_heard++] = d;
    }
    pthread_mutex_unlock(&stats_lock);
  }
  fprintf(stderr, "sound: stream closed\n");
  stone_audio_out_close(out);
  g_free(b);
  pthread_mutex_lock(&audio_send_lock);
  if (audio_fd == fd) audio_fd = -1;
  pthread_mutex_unlock(&audio_send_lock);
  mic_run = 0;
  close(fd);
  audio_on = 0;
  return NULL;
}

static void connect_audio(int quiet) {
  int fd = connect_blocking(STONE_AUDIO_PORT);
  if (fd < 0) {
    if (!quiet)
      fprintf(stderr, "stone-audio on %s:%d: %s; no sound for now\n", host, STONE_AUDIO_PORT, strerror(errno));
    return;
  }
  keepalive(fd, 5);
  /* version 1: say hello; an older phone doesn't answer */
  struct stone_audio_chunk hello = { .magic = STONE_AUDIO_HELLO, .captured_us = STONE_PROTOCOL_VERSION };
  pthread_mutex_lock(&audio_send_lock);
  audio_fd = fd;
  send_all(fd, &hello, sizeof(hello));
  pthread_mutex_unlock(&audio_send_lock);
  audio_on = 1;
  pthread_t th;
  pthread_create(&th, NULL, audio_thread, (void *) (intptr_t) fd);
  pthread_detach(th);
  printf("sound: stone-audio on %s:%d, %d ms output buffer\n", host, STONE_AUDIO_PORT, opt.audio_target_ms);
  fflush(stdout);
}

void stone_link_sound_stats(int *p, int *d, int *heard_ms, int max, int *n) {
  pthread_mutex_lock(&stats_lock);
  *p = played; *d = dropped;
  int k = n_heard < max ? n_heard : max;
  if (heard_ms && k) memcpy(heard_ms, heard, (size_t) k * sizeof(int));
  if (n) *n = k;
  played = dropped = n_heard = 0;
  pthread_mutex_unlock(&stats_lock);
}

/* ---- start ---- */

void stone_link_start(const char *h, const StoneLinkOptions *o, const StoneLinkCallbacks *c, void *u) {
  host = h;
  opt = *o;
  if (opt.audio_target_ms <= 0) opt.audio_target_ms = 30;
  if (c) cb = *c;
  user = u;
  buf = g_malloc(cap);
  signal(SIGPIPE, SIG_IGN);
  /* ask the phone for the desktop, then connect (or wait for it) */
  stone_link_knock();
  int fd = connect_stream();
  if (fd >= 0) {
    stream_connected(fd);
  } else {
    fprintf(stderr, "stone-cast on %s:%d: %s; waiting\n", host, STREAM_PORT, strerror(errno));
    stream_refused(errno);
    g_timeout_add_seconds(1, try_stream, NULL);
  }
  if (opt.flags & (STONE_LINK_INPUT | STONE_LINK_AUDIO)) g_timeout_add_seconds(2, keep_links, NULL);
}
