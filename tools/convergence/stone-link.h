/* stone-link: a receiver's link to the phone (docs/desktop-convergence.md,
 * route C), shared by the receivers' front ends:
 *   stone-view.c  GTK 4 on a PC (libavcodec, a window)
 *   stone-dock.c  a single-board computer: GStreamer's hardware decoders to
 *                 the screen through KMS, input through libinput, no desktop
 *
 * It does everything that isn't decoding, showing or reading input:
 * - the door (stone-input.h): knocks when it starts and when the phone comes
 *   back after being unreachable, and on stone_link_knock();
 * - the stream (TCP 5600): connects, notices a phone that went away (TCP
 *   keepalives), connects again every second, and hands each frame over,
 *   cut at stone-cast's access unit delimiters;
 * - the control connection (stone-input, TCP 5602): the hello, input events,
 *   pings, the receiver's screen, the clipboard both ways;
 * - the sound connection (stone-audio, TCP 5604): plays the desktop's sound
 *   and, while the phone asks for it, records the microphone (through
 *   stone-link-audio.h, PulseAudio or ALSA), in threads of its own;
 * - what it is waiting for, as a line of text for the front end to show.
 * Input and sound connect right after the stream, every quarter second for
 * five seconds, then every 2 s.
 *
 * One link per process. Everything but the sound runs on the GLib main loop
 * (the default main context), and so do the callbacks.
 */
#ifndef STONE_LINK_H
#define STONE_LINK_H

#include <stddef.h>
#include <stdint.h>

#include "stone-input.h"

enum {
  STONE_LINK_INPUT = 1 << 0,   /* the control connection (input, clipboard) */
  STONE_LINK_AUDIO = 1 << 1,   /* the desktop's sound */
  STONE_LINK_MIC = 1 << 2,     /* the microphone (with STONE_LINK_AUDIO) */
};

typedef struct {
  /* what it waits for ("Waiting for the phone…"); NULL while streaming */
  void (*status)(const char *text, void *user);
  /* a new stream: the decoder starts over (it begins with a sync frame) */
  void (*stream_started)(void *user);
  /* one frame, Annex B, without the delimiter; valid during the call */
  void (*access_unit)(const uint8_t *au, size_t n, void *user);
  /* the control connection is up: report the screen (stone_link_screen) */
  void (*control_up)(void *user);
  /* the phone's hello: its protocol version and capabilities */
  void (*phone_hello)(uint32_t version, uint32_t caps, void *user);
  /* the desktop's clipboard (SI_CLIP_TEXT or SI_CLIP_PNG) */
  void (*clipboard)(int kind, const uint8_t *p, size_t n, void *user);
  /* a ping's answer, for measuring */
  void (*ping_reply)(int rtt_us, void *user);
} StoneLinkCallbacks;

typedef struct {
  int flags;              /* STONE_LINK_* */
  int audio_target_ms;    /* sound in the output buffer (default 30) */
  int64_t clock_offset_ns;/* phone - here, for measuring the sound (0: none) */
} StoneLinkOptions;

void stone_link_start(const char *host, const StoneLinkOptions *opt,
                      const StoneLinkCallbacks *cb, void *user);

int stone_link_streaming(void);
int stone_link_stopped(void);           /* reached, but no desktop runs: knock to start it */
void stone_link_knock(void);
int stone_link_control_up(void);
uint32_t stone_link_phone_caps(void);   /* after the hello; 0 before or with an older phone */

/* The control connection (dropped quietly when it's down) */
void stone_link_input(int type, int state, int32_t a, int32_t b);
void stone_link_screen(int w, int h, int hz);
/* The receiver's clipboard to the desktop; skipped if it's what was sent
 * last, or what came from the desktop */
void stone_link_clipboard(int kind, const void *p, size_t n);

/* The stream since the last call: wake-ups (main loop), reads, bytes, frames */
void stone_link_stream_stats(unsigned long *wakeups, unsigned long *reads, unsigned long *bytes,
                             unsigned long *frames);

/* Sound counters since the last call, and with a clock offset the capture
 * -> heard times in ms (up to max) */
void stone_link_sound_stats(int *played, int *dropped, int *heard_ms, int max, int *n_heard);

#endif
