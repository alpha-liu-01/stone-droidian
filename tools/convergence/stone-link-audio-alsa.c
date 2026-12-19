/* stone-link's sound through ALSA directly (stone-link-audio.h), for a
 * single-board computer without a sound server. STONE_ALSA_OUT and
 * STONE_ALSA_IN name the devices (default "default", e.g. "hw:0,0" or
 * "plughw:CARD=Device"). Under-runs and over-runs are recovered from. */
#include <alsa/asoundlib.h>
#include <stdio.h>
#include <stdlib.h>

#include "stone-link-audio.h"

struct StoneAudioOut { snd_pcm_t *pcm; int frame_bytes, rate; };
struct StoneAudioIn { snd_pcm_t *pcm; int frame_bytes; };

static snd_pcm_t *open_pcm(const char *env, snd_pcm_stream_t dir, int rate, int channels,
                           unsigned latency_us, char *err, size_t errlen) {
  const char *dev = getenv(env);
  if (!dev || !*dev) dev = "default";
  snd_pcm_t *pcm;
  int e = snd_pcm_open(&pcm, dev, dir, 0);
  if (e < 0) { snprintf(err, errlen, "%s: %s", dev, snd_strerror(e)); return NULL; }
  e = snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
                         (unsigned) channels, (unsigned) rate, 1, latency_us);
  if (e < 0) { snprintf(err, errlen, "%s: %s", dev, snd_strerror(e)); snd_pcm_close(pcm); return NULL; }
  return pcm;
}

StoneAudioOut *stone_audio_out_open(int rate, int channels, int target_ms, char *err, size_t errlen) {
  snd_pcm_t *pcm = open_pcm("STONE_ALSA_OUT", SND_PCM_STREAM_PLAYBACK, rate, channels,
                            (unsigned) target_ms * 1000, err, errlen);
  if (!pcm) return NULL;
  StoneAudioOut *o = calloc(1, sizeof(*o));
  o->pcm = pcm; o->frame_bytes = channels * 2; o->rate = rate;
  return o;
}

int stone_audio_out_write(StoneAudioOut *o, const void *p, size_t n) {
  snd_pcm_uframes_t frames = n / (size_t) o->frame_bytes;
  const char *c = p;
  while (frames > 0) {
    snd_pcm_sframes_t w = snd_pcm_writei(o->pcm, c, frames);
    if (w < 0) {
      if (snd_pcm_recover(o->pcm, (int) w, 1) < 0) { fprintf(stderr, "sound: %s\n", snd_strerror((int) w)); return -1; }
      continue;
    }
    frames -= (snd_pcm_uframes_t) w;
    c += w * o->frame_bytes;
  }
  return 0;
}

int64_t stone_audio_out_latency_us(StoneAudioOut *o) {
  snd_pcm_sframes_t d;
  if (snd_pcm_delay(o->pcm, &d) < 0 || d < 0) return -1;
  return (int64_t) d * 1000000 / o->rate;
}

void stone_audio_out_close(StoneAudioOut *o) {
  if (!o) return;
  snd_pcm_close(o->pcm);
  free(o);
}

StoneAudioIn *stone_audio_in_open(int rate, int channels, size_t chunk_bytes, char *err, size_t errlen) {
  unsigned latency = (unsigned) (chunk_bytes / (size_t) (channels * 2) * 1000000 / (size_t) rate) * 4;
  snd_pcm_t *pcm = open_pcm("STONE_ALSA_IN", SND_PCM_STREAM_CAPTURE, rate, channels, latency, err, errlen);
  if (!pcm) return NULL;
  StoneAudioIn *i = calloc(1, sizeof(*i));
  i->pcm = pcm; i->frame_bytes = channels * 2;
  return i;
}

int stone_audio_in_read(StoneAudioIn *i, void *p, size_t n) {
  snd_pcm_uframes_t frames = n / (size_t) i->frame_bytes;
  char *c = p;
  while (frames > 0) {
    snd_pcm_sframes_t r = snd_pcm_readi(i->pcm, c, frames);
    if (r < 0) {
      if (snd_pcm_recover(i->pcm, (int) r, 1) < 0) { fprintf(stderr, "microphone: %s\n", snd_strerror((int) r)); return -1; }
      continue;
    }
    frames -= (snd_pcm_uframes_t) r;
    c += r * i->frame_bytes;
  }
  return 0;
}

void stone_audio_in_close(StoneAudioIn *i) {
  if (!i) return;
  snd_pcm_close(i->pcm);
  free(i);
}
