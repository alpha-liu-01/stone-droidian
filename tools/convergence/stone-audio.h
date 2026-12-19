/* stone-audio's wire format (docs/desktop-convergence.md, route C):
 * chunks of 16-bit little-endian stereo PCM at 48 kHz, each after this
 * header, from stone-audio on the phone to pocketdesk-view on the PC.
 *
 * Protocol version 1 (stone-input.h): the connection carries the receiver's
 * microphone too. Each chunk starts with the same header; its magic says
 * what it is:
 *   SAUD  phone -> receiver: the desktop's sound (as before)
 *   SAHI  both ways, bytes 0, captured_us the sender's protocol version: the
 *         receiver's first chunk, and the phone's answer (an older phone
 *         doesn't answer; the receiver then sends nothing more)
 *   SMON  phone -> receiver, bytes 0, captured_us 1 or 0: an app on the
 *         external desktop records from its microphone, or none does any
 *         more. Sent after the hello and on each change. The receiver
 *         records only between 1 and 0.
 *   SMIC  receiver -> phone: the microphone, 16-bit little-endian mono PCM
 *         at 48 kHz, captured_us the receiver's CLOCK_REALTIME at capture
 */
#ifndef STONE_AUDIO_H
#define STONE_AUDIO_H

#include <stdint.h>

#define STONE_AUDIO_PORT 5604
#define STONE_AUDIO_RATE 48000
#define STONE_AUDIO_CHANNELS 2
#define STONE_AUDIO_MAGIC 0x44554153u   /* "SAUD" */
#define STONE_AUDIO_HELLO 0x49484153u   /* "SAHI" */
#define STONE_AUDIO_MIC_STATE 0x4e4f4d53u   /* "SMON" */
#define STONE_AUDIO_MIC 0x43494d53u     /* "SMIC" */
#define STONE_MIC_CHANNELS 1

struct stone_audio_chunk {
  uint32_t magic;
  uint32_t bytes;          /* the samples that follow */
  uint64_t captured_us;    /* the phone's CLOCK_REALTIME at capture */
} __attribute__((packed));

_Static_assert(sizeof(struct stone_audio_chunk) == 16, "16-byte header");

#endif
