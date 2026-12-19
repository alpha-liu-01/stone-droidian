/* stone-link's sound through PulseAudio (or PipeWire's): stone-link-audio.h */
#include <pulse/error.h>
#include <pulse/simple.h>
#include <stdio.h>
#include <stdlib.h>

#include "stone-link-audio.h"

struct StoneAudioOut { pa_simple *pa; };
struct StoneAudioIn { pa_simple *pa; };

StoneAudioOut *stone_audio_out_open(int rate, int channels, int target_ms, char *err, size_t errlen) {
  pa_sample_spec ss = { .format = PA_SAMPLE_S16LE, .rate = (uint32_t) rate, .channels = (uint8_t) channels };
  uint32_t bps = (uint32_t) (rate * channels * 2), target = bps / 1000 * (uint32_t) target_ms;
  pa_buffer_attr ba = { .maxlength = (uint32_t) -1, .tlength = target, .prebuf = target / 2,
                        .minreq = bps / 200, .fragsize = (uint32_t) -1 };
  int e;
  pa_simple *pa = pa_simple_new(NULL, "stone-view", PA_STREAM_PLAYBACK, NULL, "external desktop",
                                &ss, NULL, &ba, &e);
  if (!pa) { snprintf(err, errlen, "%s", pa_strerror(e)); return NULL; }
  StoneAudioOut *o = calloc(1, sizeof(*o));
  o->pa = pa;
  return o;
}

int stone_audio_out_write(StoneAudioOut *o, const void *p, size_t n) {
  int e;
  if (pa_simple_write(o->pa, p, n, &e) < 0) { fprintf(stderr, "sound: %s\n", pa_strerror(e)); return -1; }
  return 0;
}

int64_t stone_audio_out_latency_us(StoneAudioOut *o) {
  int e;
  pa_usec_t l = pa_simple_get_latency(o->pa, &e);
  return l == (pa_usec_t) -1 ? -1 : (int64_t) l;
}

void stone_audio_out_close(StoneAudioOut *o) {
  if (!o) return;
  pa_simple_free(o->pa);
  free(o);
}

StoneAudioIn *stone_audio_in_open(int rate, int channels, size_t chunk_bytes, char *err, size_t errlen) {
  pa_sample_spec ss = { .format = PA_SAMPLE_S16LE, .rate = (uint32_t) rate, .channels = (uint8_t) channels };
  pa_buffer_attr ba = { .maxlength = (uint32_t) -1, .fragsize = (uint32_t) chunk_bytes,
                        .tlength = (uint32_t) -1, .prebuf = (uint32_t) -1, .minreq = (uint32_t) -1 };
  int e;
  pa_simple *pa = pa_simple_new(NULL, "stone-view", PA_STREAM_RECORD, NULL,
                                "microphone for the external desktop", &ss, NULL, &ba, &e);
  if (!pa) { snprintf(err, errlen, "%s", pa_strerror(e)); return NULL; }
  StoneAudioIn *i = calloc(1, sizeof(*i));
  i->pa = pa;
  return i;
}

int stone_audio_in_read(StoneAudioIn *i, void *p, size_t n) {
  int e;
  if (pa_simple_read(i->pa, p, n, &e) < 0) { fprintf(stderr, "microphone: %s\n", pa_strerror(e)); return -1; }
  return 0;
}

void stone_audio_in_close(StoneAudioIn *i) {
  if (!i) return;
  pa_simple_free(i->pa);
  free(i);
}
