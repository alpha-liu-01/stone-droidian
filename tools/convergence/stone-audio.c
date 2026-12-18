/* stone-audio: the external desktop's sound, to stone-view on the PC
 * (docs/desktop-convergence.md, route C).
 *
 *   stone-audio [-l ADDR] [-p PORT] [-d SOURCE] [-f MS]
 *
 * - Records SOURCE (default stone-desktop.monitor: the null sink that apps
 *   on the external desktop play to, through PULSE_SINK set by
 *   nested-run.sh) at 48 kHz, 16-bit stereo, in chunks of MS milliseconds
 *   (default 5), through PulseAudio's simple API.
 * - Serves them over TCP (default port 5604, TCP_NODELAY) to one client at a
 *   time, uncompressed: 1.5 Mbit/s, small beside the video, and no codec
 *   delay. Each chunk: a 16-byte header (stone_audio_chunk below) and the
 *   samples. The capture time is CLOCK_REALTIME minus PulseAudio's recording
 *   latency, for measuring.
 * - A slow client is dropped rather than waited for.
 * - -l  the address to listen on (default all; the stone-desktop package
 *   uses the USB link's address).
 *
 * Build: gcc -O2 -o stone-audio stone-audio.c $(pkg-config --cflags --libs libpulse-simple) -lpthread
 */
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <pulse/error.h>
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

static pthread_mutex_t client_lock = PTHREAD_MUTEX_INITIALIZER;
static int client_fd = -1;

static uint64_t realtime_us(void) {
  struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
  return (uint64_t) ts.tv_sec * 1000000 + (uint64_t) ts.tv_nsec / 1000;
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
    pthread_mutex_lock(&client_lock);
    if (client_fd >= 0) close(client_fd);
    client_fd = fd;
    pthread_mutex_unlock(&client_lock);
    fprintf(stderr, "client connected\n");
  }
  return NULL;
}

static int send_all(int fd, const void *p, size_t n) {
  const char *c = p;
  while (n > 0) {
    ssize_t w = send(fd, c, n, MSG_NOSIGNAL);
    if (w <= 0) return -1;
    c += w; n -= (size_t) w;
  }
  return 0;
}

int main(int argc, char **argv) {
  const char *listen_addr = NULL, *source = "stone-desktop.monitor";
  int port = STONE_AUDIO_PORT, frag_ms = 5;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-l") && i + 1 < argc) listen_addr = argv[++i];
    else if (!strcmp(argv[i], "-p") && i + 1 < argc) port = atoi(argv[++i]);
    else if (!strcmp(argv[i], "-d") && i + 1 < argc) source = argv[++i];
    else if (!strcmp(argv[i], "-f") && i + 1 < argc) frag_ms = atoi(argv[++i]);
    else { fprintf(stderr, "usage: %s [-l ADDR] [-p PORT] [-d SOURCE] [-f MS]\n", argv[0]); return 2; }
  }
  if (frag_ms < 1 || frag_ms > 100) frag_ms = 5;
  signal(SIGPIPE, SIG_IGN);

  pa_sample_spec ss = { .format = PA_SAMPLE_S16LE, .rate = STONE_AUDIO_RATE, .channels = STONE_AUDIO_CHANNELS };
  size_t chunk = (size_t) STONE_AUDIO_RATE * frag_ms / 1000 * STONE_AUDIO_CHANNELS * 2;
  pa_buffer_attr ba = { .maxlength = (uint32_t) -1, .fragsize = (uint32_t) chunk,
                        .tlength = (uint32_t) -1, .prebuf = (uint32_t) -1, .minreq = (uint32_t) -1 };
  int err;
  pa_simple *pa = pa_simple_new(NULL, "stone-audio", PA_STREAM_RECORD, source,
                                "external desktop to the PC", &ss, NULL, &ba, &err);
  if (!pa) { fprintf(stderr, "recording %s: %s\n", source, pa_strerror(err)); return 1; }

  int srv = socket(AF_INET, SOCK_STREAM, 0), one = 1;
  setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  struct sockaddr_in sa = { .sin_family = AF_INET, .sin_port = htons((uint16_t) port), .sin_addr.s_addr = INADDR_ANY };
  if (listen_addr && inet_pton(AF_INET, listen_addr, &sa.sin_addr) != 1) { fprintf(stderr, "bad address %s\n", listen_addr); return 2; }
  if (bind(srv, (struct sockaddr *) &sa, sizeof(sa)) || listen(srv, 1)) { perror("listen"); return 1; }
  pthread_t th; pthread_create(&th, NULL, accept_thread, &srv);
  fprintf(stderr, "recording %s, %d ms chunks; listening on %s port %d\n", source, frag_ms,
          listen_addr ? listen_addr : "all addresses", port);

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
    if (client_fd >= 0 && send_all(client_fd, buf, sizeof(*hdr) + chunk)) {
      fprintf(stderr, "client gone\n");
      close(client_fd);
      client_fd = -1;
    }
    pthread_mutex_unlock(&client_lock);
  }
}
