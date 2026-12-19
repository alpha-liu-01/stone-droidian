/* stone-input's wire format: what stone-view sends to stone-input over TCP
 * (docs/desktop-convergence.md, route C). Fixed 24-byte messages, little
 * endian, one per event; stone-input replies only to pings.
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
};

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
