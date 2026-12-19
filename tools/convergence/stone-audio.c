/* stone-audio: the external desktop's sound, to pocketdesk-view on the PC, and the
 * PC's microphone back (docs/desktop-convergence.md, route C).
 *
 *   stone-audio [-l ADDR] [-p PORT] [-d SOURCE] [-f MS] [-m SINK] [-M SOURCE]
 *
 * - Records SOURCE (default stone-desktop.monitor: the null sink that apps
 *   on the external desktop play to, through PULSE_SINK set by
 *   nested-run.sh) at 48 kHz, 16-bit stereo, in chunks of MS milliseconds
 *   (default 5), through PulseAudio's simple API.
 * - Serves them over TCP (default port 5604, TCP_NODELAY) to one client at a
 *   time, uncompressed: 1.5 Mbit/s, small beside the video, and no codec
 *   delay. Each chunk: a 16-byte header (stone-audio.h) and the samples. The
 *   capture time is CLOCK_REALTIME minus PulseAudio's recording latency, for
 *   measuring.
 * - A slow client is dropped rather than waited for.
 * - Protocol version 1 (stone-audio.h): the receiver's hello is answered,
 *   and the receiver's microphone comes back on the same connection. It
 *   plays into SINK (-m, default stone-desktop-mic-sink, a null sink), whose
 *   monitor is remapped as the desktop's microphone (-M, default
 *   stone-desktop-mic; the desktop's apps get it through PULSE_SOURCE). The
 *   receiver records only while an app here records from that source:
 *   stone-audio watches its recording streams and tells the receiver (SMON).
 * - It listens before the desktop's sink is there, and waits for it (up to
 *   30 s): a receiver connecting early waits instead of being refused.
 * - -l  the address to listen on (default all; the stone-desktop package
 *   uses the USB link's address).
 *
 * Build: gcc -O2 -o stone-audio stone-audio.c \
 *            $(pkg-config --cflags --libs libpulse-simple libpulse) -lpthread
 */
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <pulse/error.h>
#include <pulse/pulseaudio.h>
#include <pulse/simple.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "stone-audio.h"
#include "stone-input.h"

/* The client socket. Only its reader thread closes it; the others shut it
 * down (which ends the reader's recv) and forget it. */
static pthread_mutex_t client_lock = PTHREAD_MUTEX_INITIALIZER;
static int client_fd = -1;
static int client_v1;          /* it said hello */
static int mic_on;             /* an app records from the desktop's microphone */
static const char *mic_sink = "stone-desktop-mic-sink", *mic_source = "stone-desktop-mic";

static uint64_t realtime_us(void) {
  struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
  return (uint64_t) ts.tv_sec * 1000000 + (uint64_t) ts.tv_nsec / 1000;
}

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

/* with client_lock held */
static void forget_client(const char *why) {
  if (client_fd < 0) return;
  shutdown(client_fd, SHUT_RDWR);
  client_fd = -1;
  client_v1 = 0;
  fprintf(stderr, "client gone (%s)\n", why);
}

/* with client_lock held */
static void send_control(uint32_t magic, uint64_t value) {
  if (client_fd < 0 || !client_v1) return;
  struct stone_audio_chunk h = { .magic = magic, .bytes = 0, .captured_us = value };
  if (send_all(client_fd, &h, sizeof(h))) forget_client("send failed");
}

/* Reads what the client sends: its hello, and its microphone */
static void *reader_thread(void *arg) {
  int fd = (int) (intptr_t) arg;
  pa_simple *play = NULL;
  uint8_t *buf = NULL; size_t cap = 0;
  for (;;) {
    struct stone_audio_chunk h;
    if (recv_all(fd, &h, sizeof(h))) break;
    if (h.magic == STONE_AUDIO_HELLO) {
      pthread_mutex_lock(&client_lock);
      if (client_fd == fd) {
        struct stone_audio_chunk r = { .magic = STONE_AUDIO_HELLO, .captured_us = STONE_PROTOCOL_VERSION };
        if (send_all(fd, &r, sizeof(r))) forget_client("send failed");
        else {
          client_v1 = 1;
          send_control(STONE_AUDIO_MIC_STATE, (uint64_t) mic_on);
        }
      }
      pthread_mutex_unlock(&client_lock);
      fprintf(stderr, "receiver: protocol %llu; microphone %s\n",
              (unsigned long long) h.captured_us, mic_on ? "in use" : "not in use");
      continue;
    }
    if (h.magic != STONE_AUDIO_MIC || h.bytes > 1 << 20) {
      fprintf(stderr, "client sent something else (magic %#x)\n", h.magic);
      break;
    }
    if (h.bytes > cap) { cap = h.bytes; buf = realloc(buf, cap); }
    if (recv_all(fd, buf, h.bytes)) break;
    if (!play) {
      pa_sample_spec ss = { .format = PA_SAMPLE_S16LE, .rate = STONE_AUDIO_RATE, .channels = STONE_MIC_CHANNELS };
      uint32_t ms20 = STONE_AUDIO_RATE / 50 * STONE_MIC_CHANNELS * 2;
      pa_buffer_attr ba = { .maxlength = (uint32_t) -1, .tlength = ms20 * 2, .prebuf = ms20,
                            .minreq = (uint32_t) -1, .fragsize = (uint32_t) -1 };
      int err;
      play = pa_simple_new(NULL, "stone-audio", PA_STREAM_PLAYBACK, mic_sink,
                           "the PC's microphone", &ss, NULL, &ba, &err);
      if (!play) { fprintf(stderr, "playing to %s: %s\n", mic_sink, pa_strerror(err)); break; }
      fprintf(stderr, "microphone: playing the receiver's into %s\n", mic_sink);
    }
    int err;
    if (pa_simple_write(play, buf, h.bytes, &err) < 0) {
      fprintf(stderr, "microphone: %s\n", pa_strerror(err));
      pa_simple_free(play); play = NULL;
    }
  }
  if (play) pa_simple_free(play);
  free(buf);
  pthread_mutex_lock(&client_lock);
  if (client_fd == fd) forget_client("closed");
  pthread_mutex_unlock(&client_lock);
  close(fd);
  return NULL;
}

static void *accept_thread(void *arg) {
  int srv = *(int *) arg;
  for (;;) {
    int fd = accept(srv, NULL, NULL);
    if (fd < 0) continue;
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    /* a client that stops reading is dropped after 200 ms */
    struct timeval tv = { 0, 200000 };
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    int idle = 5, intvl = 2, cnt = 3;
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, sizeof(intvl));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof(cnt));
    pthread_mutex_lock(&client_lock);
    forget_client("replaced");
    client_fd = fd;
    client_v1 = 0;
    pthread_mutex_unlock(&client_lock);
    pthread_t th;
    pthread_create(&th, NULL, reader_thread, (void *) (intptr_t) fd);
    pthread_detach(th);
    fprintf(stderr, "client connected\n");
  }
  return NULL;
}

/* ---- is the desktop's microphone in use? ---- */
static pa_threaded_mainloop *ml;
static pa_context *pctx;
static uint32_t mic_index = PA_INVALID_INDEX;
static int recorders;

static void count_cb(pa_context *c, const pa_source_output_info *i, int eol, void *data) {
  (void) c; (void) data;
  if (eol) {
    int on = recorders > 0;
    pthread_mutex_lock(&client_lock);
    if (on != mic_on) {
      mic_on = on;
      fprintf(stderr, "microphone: %s\n", on ? "an app records" : "no app records");
      send_control(STONE_AUDIO_MIC_STATE, (uint64_t) on);
    }
    pthread_mutex_unlock(&client_lock);
    return;
  }
  if (i->source == mic_index && mic_index != PA_INVALID_INDEX) recorders++;
}

static void source_cb(pa_context *c, const pa_source_info *i, int eol, void *data) {
  (void) c; (void) data;
  if (!eol && i) mic_index = i->index;
}

static void recount(void) {
  recorders = 0;
  pa_operation *o = pa_context_get_source_info_by_name(pctx, mic_source, source_cb, NULL);
  if (o) pa_operation_unref(o);
  o = pa_context_get_source_output_info_list(pctx, count_cb, NULL);
  if (o) pa_operation_unref(o);
}

static void event_cb(pa_context *c, pa_subscription_event_type_t t, uint32_t idx, void *data) {
  (void) c; (void) t; (void) idx; (void) data;
  recount();
}

static void state_cb(pa_context *c, void *data) {
  (void) data;
  if (pa_context_get_state(c) == PA_CONTEXT_READY) {
    pa_context_set_subscribe_callback(c, event_cb, NULL);
    pa_operation *o = pa_context_subscribe(c, PA_SUBSCRIPTION_MASK_SOURCE_OUTPUT | PA_SUBSCRIPTION_MASK_SOURCE,
                                           NULL, NULL);
    if (o) pa_operation_unref(o);
    recount();
  }
}

static void watch_mic(void) {
  ml = pa_threaded_mainloop_new();
  pctx = pa_context_new(pa_threaded_mainloop_get_api(ml), "stone-audio microphone watch");
  pa_context_set_state_callback(pctx, state_cb, NULL);
  if (pa_context_connect(pctx, NULL, PA_CONTEXT_NOFLAGS, NULL) < 0 || pa_threaded_mainloop_start(ml) < 0)
    fprintf(stderr, "microphone: can't watch PulseAudio\n");
}

int main(int argc, char **argv) {
  const char *listen_addr = NULL, *source = "stone-desktop.monitor";
  int port = STONE_AUDIO_PORT, frag_ms = 5;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-l") && i + 1 < argc) listen_addr = argv[++i];
    else if (!strcmp(argv[i], "-p") && i + 1 < argc) port = atoi(argv[++i]);
    else if (!strcmp(argv[i], "-d") && i + 1 < argc) source = argv[++i];
    else if (!strcmp(argv[i], "-f") && i + 1 < argc) frag_ms = atoi(argv[++i]);
    else if (!strcmp(argv[i], "-m") && i + 1 < argc) mic_sink = argv[++i];
    else if (!strcmp(argv[i], "-M") && i + 1 < argc) mic_source = argv[++i];
    else { fprintf(stderr, "usage: %s [-l ADDR] [-p PORT] [-d SOURCE] [-f MS] [-m SINK] [-M SOURCE]\n", argv[0]); return 2; }
  }
  if (frag_ms < 1 || frag_ms > 100) frag_ms = 5;
  signal(SIGPIPE, SIG_IGN);

  /* listening first (see above) */
  int srv = socket(AF_INET, SOCK_STREAM, 0), one = 1;
  setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  struct sockaddr_in sa = { .sin_family = AF_INET, .sin_port = htons((uint16_t) port), .sin_addr.s_addr = INADDR_ANY };
  if (listen_addr && inet_pton(AF_INET, listen_addr, &sa.sin_addr) != 1) { fprintf(stderr, "bad address %s\n", listen_addr); return 2; }
  if (bind(srv, (struct sockaddr *) &sa, sizeof(sa)) || listen(srv, 1)) { perror("listen"); return 1; }

  pa_sample_spec ss = { .format = PA_SAMPLE_S16LE, .rate = STONE_AUDIO_RATE, .channels = STONE_AUDIO_CHANNELS };
  size_t chunk = (size_t) STONE_AUDIO_RATE * frag_ms / 1000 * STONE_AUDIO_CHANNELS * 2;
  pa_buffer_attr ba = { .maxlength = (uint32_t) -1, .fragsize = (uint32_t) chunk,
                        .tlength = (uint32_t) -1, .prebuf = (uint32_t) -1, .minreq = (uint32_t) -1 };
  int err = 0;
  pa_simple *pa = NULL;
  for (int tries = 0; !pa && tries < 60; tries++) {
    pa = pa_simple_new(NULL, "stone-audio", PA_STREAM_RECORD, source,
                       "external desktop to the PC", &ss, NULL, &ba, &err);
    if (!pa) usleep(500000);
  }
  if (!pa) { fprintf(stderr, "recording %s: %s\n", source, pa_strerror(err)); return 1; }

  watch_mic();
  pthread_t th; pthread_create(&th, NULL, accept_thread, &srv);
  fprintf(stderr, "recording %s, %d ms chunks; microphone %s into %s; listening on %s port %d\n",
          source, frag_ms, mic_source, mic_sink, listen_addr ? listen_addr : "all addresses", port);

  uint8_t *buf = malloc(sizeof(struct stone_audio_chunk) + chunk);
  struct stone_audio_chunk *hdr = (struct stone_audio_chunk *) buf;
  for (;;) {
    if (pa_simple_read(pa, buf + sizeof(*hdr), chunk, &err) < 0) {
      fprintf(stderr, "read: %s\n", pa_strerror(err));
      return 1;
    }
    pa_usec_t lat = pa_simple_get_latency(pa, &err);
    hdr->magic = STONE_AUDIO_MAGIC;
    hdr->bytes = (uint32_t) chunk;
    hdr->captured_us = realtime_us() - (lat == (pa_usec_t) -1 ? 0 : lat);
    pthread_mutex_lock(&client_lock);
    if (client_fd >= 0 && send_all(client_fd, buf, sizeof(*hdr) + chunk)) forget_client("send failed");
    pthread_mutex_unlock(&client_lock);
  }
}
