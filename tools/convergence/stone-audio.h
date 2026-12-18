/* stone-audio's wire format (docs/desktop-convergence.md, route C):
 * chunks of 16-bit little-endian stereo PCM at 48 kHz, each after this
 * header, from stone-audio on the phone to stone-view on the PC.
 */
#ifndef STONE_AUDIO_H
#define STONE_AUDIO_H

#include <stdint.h>

#define STONE_AUDIO_PORT 5604
#define STONE_AUDIO_RATE 48000
#define STONE_AUDIO_CHANNELS 2
#define STONE_AUDIO_MAGIC 0x44554153u   /* "SAUD" */

struct stone_audio_chunk {
  uint32_t magic;
  uint32_t bytes;          /* the samples that follow */
  uint64_t captured_us;    /* the phone's CLOCK_REALTIME at capture */
} __attribute__((packed));

_Static_assert(sizeof(struct stone_audio_chunk) == 16, "16-byte header");

#endif
