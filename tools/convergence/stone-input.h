/* stone-input's wire format: the control connection between pocketdesk-view (the
 * receiver) and stone-input on the phone, over TCP (docs/desktop-convergence.md,
 * route C). 24-byte messages, little endian.
 *
 * Protocol version 1 (STONE_PROTOCOL_VERSION) adds, on this connection:
 * - SI_HELLO: the receiver's first message; the phone answers with its own.
 *   Each side uses only what both support (the capability bits). A phone
 *   without version 1 doesn't answer: the receiver then sends only version 0
 *   messages (input, pings, SI_SCREEN).
 * - SI_CLIPBOARD, both ways: the message is followed by `a` bytes, the
 *   clipboard's contents. Only after both hellos named STONE_CAP_CLIPBOARD.
 * and on the audio connection (stone-audio.h): the receiver's microphone.
 * The stream (TCP 5600) and the door (5601) are unchanged.
 */
#ifndef STONE_INPUT_H
#define STONE_INPUT_H

#include <stdint.h>

#define STONE_INPUT_PORT 5602

/* The door: a receiver connects here before the stream, and the phone
 * answers one line, "running", "starting" (it starts the external desktop),
 * "off" (it starts only from the phone; autostart=no) or "failed", then
 * closes. Knocking again while it runs changes nothing. */
#define STONE_DOOR_PORT 5601

enum {
  SI_KEY = 1,          /* a: evdev key code; state: 1 pressed, 0 released */
  SI_BUTTON = 2,       /* a: evdev button code (BTN_LEFT...); state as keys */
  SI_MOTION = 3,       /* a, b: position in the video frame, 0..65535 */
  SI_SCROLL = 4,       /* a, b: dx, dy in 1/1000 scroll steps; state: source */
  SI_RELEASE_ALL = 5,  /* release every key and button still held */
  SI_PING = 6,         /* echoed back; the reply's a, b are the phone's
                          CLOCK_REALTIME in us (low, high 32 bits) */
  SI_SCREEN = 7,       /* the receiver's screen: a, b its size in pixels,
                          state its refresh rate in Hz (0: unknown); sent on
                          connecting and when the window changes screens */
  SI_HELLO = 8,        /* version 1: a the sender's protocol version, b its
                          STONE_CAP_* bits; the receiver's first message, and
                          the phone's answer */
  SI_CLIPBOARD = 9,    /* version 1, both ways: state the kind
                          (SI_CLIP_TEXT, SI_CLIP_PNG), a the length of the
                          contents that follow (at most STONE_CLIP_MAX) */
};

#define STONE_PROTOCOL_VERSION 1

enum {
  STONE_CAP_CLIPBOARD = 1 << 0,   /* SI_CLIPBOARD */
  STONE_CAP_MIC = 1 << 1,         /* the microphone (on the audio connection) */
  STONE_CAP_MEDIA_KEYS = 1 << 2,  /* the phone acts on volume and media keys
                                     (sent as SI_KEY like any other key) */
};

enum {
  SI_CLIP_TEXT = 1,    /* UTF-8 text */
  SI_CLIP_PNG = 2,     /* an image, as PNG */
};

#define STONE_CLIP_MAX (16 * 1024 * 1024)

enum {
  SI_SCROLL_WHEEL = 0,       /* the values of wl_pointer.axis_source */
  SI_SCROLL_FINGER = 1,
  SI_SCROLL_CONTINUOUS = 2,
};

struct stone_input_msg {
  uint8_t type;
  uint8_t state;
  uint16_t reserved;
  int32_t a;
  int32_t b;
  uint32_t seq;
  uint64_t sent_us;    /* the sender's CLOCK_REALTIME */
} __attribute__((packed));

_Static_assert(sizeof(struct stone_input_msg) == 24, "24-byte messages");

#endif
