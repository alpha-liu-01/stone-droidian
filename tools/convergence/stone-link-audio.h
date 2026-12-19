/* stone-link's sound back-end (stone-link.c): playing the external desktop's
 * sound and recording the receiver's microphone. Two implementations, one
 * linked in:
 *   stone-link-audio-pulse.c  PulseAudio (or PipeWire's), for a PC
 *   stone-link-audio-alsa.c   ALSA directly, for a single-board computer
 *                             without a sound server (STONE_ALSA_OUT,
 *                             STONE_ALSA_IN: the devices, default "default")
 * 16-bit little-endian PCM throughout.
 */
#ifndef STONE_LINK_AUDIO_H
#define STONE_LINK_AUDIO_H

#include <stddef.h>
#include <stdint.h>

typedef struct StoneAudioOut StoneAudioOut;
typedef struct StoneAudioIn StoneAudioIn;

/* Playback with about target_ms in the output buffer; NULL on failure (with
 * a message in err) */
StoneAudioOut *stone_audio_out_open(int rate, int channels, int target_ms, char *err, size_t errlen);
int stone_audio_out_write(StoneAudioOut *o, const void *p, size_t n);   /* 0, or -1 */
int64_t stone_audio_out_latency_us(StoneAudioOut *o);                   /* -1: unknown */
void stone_audio_out_close(StoneAudioOut *o);

/* Recording in chunks of chunk_bytes */
StoneAudioIn *stone_audio_in_open(int rate, int channels, size_t chunk_bytes, char *err, size_t errlen);
int stone_audio_in_read(StoneAudioIn *i, void *p, size_t n);            /* 0, or -1 */
void stone_audio_in_close(StoneAudioIn *i);

#endif
