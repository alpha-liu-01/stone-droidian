/* stone-input: keyboard and mouse from pocketdesk-view (on the PC) into the nested
 * GNOME Shell on the phone (docs/desktop-convergence.md, route C).
 *
 *   stone-input [-l ADDR] [-p PORT] [-d WAYLAND_DISPLAY] [-v]
 *
 * - Listens on TCP (default 5602, TCP_NODELAY) for stone-input.h messages,
 *   one client at a time (a new one replaces the old).
 * - Injects each event at once through the nested desktop's virtual keyboard
 *   (zwp_virtual_keyboard_v1) and virtual pointer (zwlr_virtual_pointer_v1),
 *   FuriLabs' mutter patches 0006 and 0007. Keys go in as evdev codes; GNOME
 *   on the nested desktop applies its own keyboard layout (mutter ignores the
 *   virtual keyboard's keymap, which the protocol still requires).
 * - The pointer moves in absolute positions within the video frame, which
 *   mutter scales to its stage.
 * - Releases every key and button still held when the client goes away or
 *   asks for it (pocketdesk-view does when it loses focus), so none sticks.
 * - The receiver's screen size and rate (SI_SCREEN) go to
 *   ${XDG_CACHE_HOME:-~/.cache}/stone/receiver as WIDTHxHEIGHT@RATE, for the
 *   external desktop's settings window to offer a mode that fits it.
 * - Protocol version 1 (stone-input.h): answers the receiver's SI_HELLO, and
 *   carries the clipboard both ways (SI_CLIPBOARD) to and from the stone
 *   desktop extension on the nested shell (org.stone.Desktop on the session
 *   bus: the external desktop's own, which the stone-desktop helper gives it).
 * - It listens before the nested desktop is up and waits for its Wayland
 *   display (up to a minute): a receiver connecting early waits instead of
 *   being refused.
 * - -l  the address to listen on (default all). Whoever can reach it can
 *   type into the desktop: the stone-desktop package listens on the USB
 *   link's address.
 * - -d  the Wayland display (default wayland-1, the nested desktop)
 * - -v  print each event
 *
 * Run in the user session's environment (XDG_RUNTIME_DIR), as the session's
 * user: mutter accepts virtual input only from its own user or root.
 *
 * Build: wayland-scanner client-header protocols/virtual-keyboard-unstable-v1.xml vk.h
 *        wayland-scanner private-code protocols/virtual-keyboard-unstable-v1.xml vk.c
 *        wayland-scanner client-header protocols/wlr-virtual-pointer-unstable-v1.xml vp.h
 *        wayland-scanner private-code protocols/wlr-virtual-pointer-unstable-v1.xml vp.c
 *        gcc -O2 -o stone-input stone-input.c vk.c vp.c \
 *            $(pkg-config --cflags --libs wayland-client xkbcommon gio-unix-2.0)
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "stone-input.h"
#include "vk.h"
#include "vp.h"

#define MAX_KEYS 768
#define BTN_MIN 0x110
#define BTN_MAX 0x117

static int verbose;
static struct wl_display *display;
static struct wl_seat *seat;
static struct zwp_virtual_keyboard_manager_v1 *vk_manager;
static struct zwlr_virtual_pointer_manager_v1 *vp_manager;
static struct zwp_virtual_keyboard_v1 *keyboard;
static struct zwlr_virtual_pointer_v1 *pointer;
static unsigned char held_keys[MAX_KEYS], held_buttons[BTN_MAX - BTN_MIN + 1];

static uint32_t now_ms(void) {
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint32_t) (ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static uint64_t realtime_us(void) {
  struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
  return (uint64_t) ts.tv_sec * 1000000 + (uint64_t) ts.tv_nsec / 1000;
}

static void global(void *data, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
  (void) data;
  if (!strcmp(iface, wl_seat_interface.name) && !seat)
    seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
  else if (!strcmp(iface, zwp_virtual_keyboard_manager_v1_interface.name))
    vk_manager = wl_registry_bind(r, name, &zwp_virtual_keyboard_manager_v1_interface, 1);
  else if (!strcmp(iface, zwlr_virtual_pointer_manager_v1_interface.name))
    vp_manager = wl_registry_bind(r, name, &zwlr_virtual_pointer_manager_v1_interface, ver < 2 ? ver : 2);
}
static void global_remove(void *data, struct wl_registry *r, uint32_t name) { (void) data; (void) r; (void) name; }
static const struct wl_registry_listener registry_listener = { global, global_remove };

/* The protocol wants a keymap before any key; mutter doesn't use it. */
static int send_keymap(void) {
  struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  struct xkb_keymap *km = ctx ? xkb_keymap_new_from_names(ctx, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS) : NULL;
  char *s = km ? xkb_keymap_get_as_string(km, XKB_KEYMAP_FORMAT_TEXT_V1) : NULL;
  if (!s) { fprintf(stderr, "no xkb keymap\n"); return -1; }
  size_t size = strlen(s) + 1;
  int fd = memfd_create("stone-input-keymap", MFD_CLOEXEC);
  if (fd < 0 || write(fd, s, size) != (ssize_t) size) { perror("keymap memfd"); return -1; }
  zwp_virtual_keyboard_v1_keymap(keyboard, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, (uint32_t) size);
  close(fd);
  free(s);
  xkb_keymap_unref(km);
  xkb_context_unref(ctx);
  return 0;
}

static void key(uint32_t code, int pressed) {
  if (code >= MAX_KEYS || held_keys[code] == pressed) return;
  held_keys[code] = (unsigned char) pressed;
  zwp_virtual_keyboard_v1_key(keyboard, now_ms(), code, pressed ? WL_KEYBOARD_KEY_STATE_PRESSED
                                                                 : WL_KEYBOARD_KEY_STATE_RELEASED);
}

static void button(uint32_t code, int pressed) {
  if (code < BTN_MIN || code > BTN_MAX || held_buttons[code - BTN_MIN] == pressed) return;
  held_buttons[code - BTN_MIN] = (unsigned char) pressed;
  zwlr_virtual_pointer_v1_button(pointer, now_ms(), code, pressed ? WL_POINTER_BUTTON_STATE_PRESSED
                                                                  : WL_POINTER_BUTTON_STATE_RELEASED);
  zwlr_virtual_pointer_v1_frame(pointer);
}

static void release_all(void) {
  int n = 0;
  for (uint32_t c = 0; c < MAX_KEYS; c++) if (held_keys[c]) { key(c, 0); n++; }
  for (uint32_t c = BTN_MIN; c <= BTN_MAX; c++) if (held_buttons[c - BTN_MIN]) { button(c, 0); n++; }
  if (verbose && n) printf("released %d held keys and buttons\n", n);
}

/* The receiver's screen, for stonedesktop.py (the settings window) */
static void save_screen(int32_t w, int32_t h, int hz) {
  if (w < 320 || h < 240 || w > 16384 || h > 16384) return;
  const char *cache = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
  char dir[4096], path[4200], tmp[4210];
  if (cache && *cache) snprintf(dir, sizeof(dir), "%s/stone", cache);
  else if (home) snprintf(dir, sizeof(dir), "%s/.cache/stone", home);
  else return;
  char parent[4096];
  snprintf(parent, sizeof(parent), "%s", dir);
  char *slash = strrchr(parent, '/');
  if (slash) { *slash = 0; mkdir(parent, 0700); }
  mkdir(dir, 0700);
  snprintf(path, sizeof(path), "%s/receiver", dir);
  snprintf(tmp, sizeof(tmp), "%s.new", path);
  FILE *f = fopen(tmp, "w");
  if (!f) { perror(tmp); return; }
  fprintf(f, "%dx%d@%d\n", w, h, hz);
  if (fclose(f) == 0 && rename(tmp, path) == 0)
    printf("receiver's screen: %dx%d@%d\n", w, h, hz);
  fflush(stdout);
}

/* ---- the client, and the clipboard ---- */
static int cfd = -1;
static GByteArray *rbuf;
static guint client_watch;
static uint32_t client_version, client_caps;
static GDBusConnection *bus;

#define PHONE_CAPS (STONE_CAP_CLIPBOARD | STONE_CAP_MIC | STONE_CAP_MEDIA_KEYS)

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

static void drop_client(const char *why) {
  if (cfd < 0) return;
  release_all();
  if (client_watch) g_source_remove(client_watch);
  client_watch = 0;
  close(cfd); cfd = -1;
  g_byte_array_set_size(rbuf, 0);
  client_version = client_caps = 0;
  printf("client gone (%s)\n", why);
}

/* The desktop's clipboard changed (the extension's signal): to the receiver */
static void on_clipboard_changed(GDBusConnection *c, const char *sender, const char *path,
                                 const char *iface, const char *signal, GVariant *params, gpointer data) {
  (void) c; (void) sender; (void) path; (void) iface; (void) signal; (void) data;
  if (cfd < 0 || !(client_caps & STONE_CAP_CLIPBOARD)) return;
  const char *mime; GVariant *v;
  g_variant_get(params, "(&s@ay)", &mime, &v);
  gsize n; const void *p = g_variant_get_fixed_array(v, &n, 1);
  if (n > 0 && n <= STONE_CLIP_MAX) {
    struct stone_input_msg m = { .type = SI_CLIPBOARD,
                                 .state = strcmp(mime, "image/png") ? SI_CLIP_TEXT : SI_CLIP_PNG,
                                 .a = (int32_t) n, .sent_us = realtime_us() };
    if (send_all(cfd, &m, sizeof(m)) || send_all(cfd, p, n)) drop_client("send failed");
    else printf("clipboard to the receiver: %s, %zu bytes\n", mime, (size_t) n);
  }
  g_variant_unref(v);
}

/* The receiver's clipboard: into the desktop's */
static void set_clipboard(int kind, const void *p, size_t n) {
  if (!bus) return;
  const char *mime = kind == SI_CLIP_PNG ? "image/png" : "text/plain;charset=utf-8";
  GVariant *data = g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, p, n, 1);
  g_dbus_connection_call(bus, "org.stone.Desktop", "/org/stone/Desktop", "org.stone.Desktop",
                         "SetClipboard", g_variant_new("(s@ay)", mime, data), NULL,
                         G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL, NULL);
  printf("clipboard from the receiver: %s, %zu bytes\n", mime, n);
}

static void handle(int fd, const struct stone_input_msg *m, const uint8_t *payload) {
  uint32_t t = now_ms();
  switch (m->type) {
  case SI_KEY:
    key((uint32_t) m->a, m->state != 0);
    break;
  case SI_BUTTON:
    button((uint32_t) m->a, m->state != 0);
    break;
  case SI_MOTION:
    zwlr_virtual_pointer_v1_motion_absolute(pointer, t, (uint32_t) m->a, (uint32_t) m->b, 65535, 65535);
    zwlr_virtual_pointer_v1_frame(pointer);
    break;
  case SI_SCROLL:
    zwlr_virtual_pointer_v1_axis_source(pointer, m->state);
    if (m->b) zwlr_virtual_pointer_v1_axis(pointer, t, WL_POINTER_AXIS_VERTICAL_SCROLL, wl_fixed_from_double(m->b / 1000.0));
    if (m->a) zwlr_virtual_pointer_v1_axis(pointer, t, WL_POINTER_AXIS_HORIZONTAL_SCROLL, wl_fixed_from_double(m->a / 1000.0));
    zwlr_virtual_pointer_v1_frame(pointer);
    break;
  case SI_RELEASE_ALL:
    release_all();
    break;
  case SI_PING: {
    struct stone_input_msg r = *m;
    uint64_t us = realtime_us();
    r.a = (int32_t) (uint32_t) us; r.b = (int32_t) (uint32_t) (us >> 32);
    if (send(fd, &r, sizeof(r), MSG_NOSIGNAL) != (ssize_t) sizeof(r)) perror("ping reply");
    break;
  }
  case SI_SCREEN:
    save_screen(m->a, m->b, m->state);
    break;
  case SI_HELLO: {
    client_version = (uint32_t) m->a;
    client_caps = (uint32_t) m->b & PHONE_CAPS;
    struct stone_input_msg r = { .type = SI_HELLO, .a = STONE_PROTOCOL_VERSION,
                                 .b = PHONE_CAPS, .sent_us = realtime_us() };
    if (send_all(fd, &r, sizeof(r))) perror("hello");
    printf("receiver: protocol %u, capabilities %#x (both: %#x)\n", client_version,
           (unsigned) m->b, client_caps);
    return;
  }
  case SI_CLIPBOARD:
    if (client_caps & STONE_CAP_CLIPBOARD) set_clipboard(m->state, payload, (size_t) m->a);
    return;
  default:
    return;
  }
  if (verbose && m->type != SI_PING)
    printf("type %u state %u a %d b %d seq %u\n", m->type, m->state, m->a, m->b, m->seq);
}

static gboolean on_client(gint fd, GIOCondition cond, gpointer data) {
  (void) data;
  uint8_t tmp[65536];
  ssize_t r = recv(fd, tmp, sizeof(tmp), 0);
  if (r <= 0) {
    if (r < 0 && (errno == EAGAIN || errno == EINTR)) return G_SOURCE_CONTINUE;
    client_watch = 0;
    drop_client(r == 0 ? "closed" : strerror(errno));
    return G_SOURCE_REMOVE;
  }
  (void) cond;
  g_byte_array_append(rbuf, tmp, (guint) r);
  size_t off = 0;
  while (rbuf->len - off >= sizeof(struct stone_input_msg)) {
    struct stone_input_msg m;
    memcpy(&m, rbuf->data + off, sizeof(m));
    size_t extra = 0;
    if (m.type == SI_CLIPBOARD) {
      if (m.a < 0 || m.a > STONE_CLIP_MAX) { client_watch = 0; drop_client("bad clipboard size"); return G_SOURCE_REMOVE; }
      extra = (size_t) m.a;
      if (rbuf->len - off - sizeof(m) < extra) break;   /* the rest is still coming */
    }
    handle(fd, &m, rbuf->data + off + sizeof(m));
    off += sizeof(m) + extra;
  }
  g_byte_array_remove_range(rbuf, 0, (guint) off);
  if (wl_display_flush(display) < 0 && errno != EAGAIN) { fprintf(stderr, "Wayland display gone\n"); exit(1); }
  return G_SOURCE_CONTINUE;
}

static gboolean on_listen(gint ls, GIOCondition cond, gpointer data) {
  (void) cond; (void) data;
  int n = accept4(ls, NULL, NULL, SOCK_CLOEXEC);
  if (n < 0) return G_SOURCE_CONTINUE;
  if (cfd >= 0) drop_client("replaced");
  int one = 1;
  setsockopt(n, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  /* a receiver that vanishes (its cable pulled) is noticed */
  int idle = 5, intvl = 2, cnt = 3; unsigned utimeout = 10000;
  setsockopt(n, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
  setsockopt(n, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
  setsockopt(n, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, sizeof(intvl));
  setsockopt(n, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof(cnt));
  setsockopt(n, IPPROTO_TCP, TCP_USER_TIMEOUT, &utimeout, sizeof(utimeout));
  cfd = n;
  client_watch = g_unix_fd_add(cfd, G_IO_IN | G_IO_HUP | G_IO_ERR, on_client, NULL);
  printf("client connected\n");
  return G_SOURCE_CONTINUE;
}

static gboolean on_wayland(gint fd, GIOCondition cond, gpointer data) {
  (void) fd; (void) data;
  if (cond & (G_IO_ERR | G_IO_HUP) || wl_display_dispatch(display) < 0) {
    fprintf(stderr, "Wayland display gone\n");
    exit(1);
  }
  wl_display_flush(display);
  return G_SOURCE_CONTINUE;
}

/* The nested desktop's display, its seat and the virtual input managers;
 * NULL until they're all there */
static int connect_wayland(const char *wl) {
  display = wl_display_connect(wl);
  if (!display) return -1;
  struct wl_registry *reg = wl_display_get_registry(display);
  wl_registry_add_listener(reg, &registry_listener, NULL);
  wl_display_roundtrip(display);
  if (!seat || !vk_manager || !vp_manager) {
    fprintf(stderr, "%s lacks %s%s%s\n", wl, seat ? "" : "wl_seat ",
            vk_manager ? "" : "zwp_virtual_keyboard_manager_v1 ",
            vp_manager ? "" : "zwlr_virtual_pointer_manager_v1");
    exit(1);
  }
  keyboard = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(vk_manager, seat);
  pointer = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(vp_manager, seat);
  if (send_keymap()) exit(1);
  if (wl_display_roundtrip(display) < 0) { fprintf(stderr, "%s refused the virtual devices\n", wl); exit(1); }
  return 0;
}

int main(int argc, char **argv) {
  int port = STONE_INPUT_PORT;
  const char *wl = "wayland-1", *listen_addr = NULL;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-p") && i + 1 < argc) port = atoi(argv[++i]);
    else if (!strcmp(argv[i], "-l") && i + 1 < argc) listen_addr = argv[++i];
    else if (!strcmp(argv[i], "-d") && i + 1 < argc) wl = argv[++i];
    else if (!strcmp(argv[i], "-v")) verbose = 1;
    else { fprintf(stderr, "usage: %s [-l ADDR] [-p PORT] [-d WAYLAND_DISPLAY] [-v]\n", argv[0]); return 2; }
  }
  setvbuf(stdout, NULL, _IOLBF, 0);

  /* listening first: a receiver that connects while the desktop starts
   * waits in the backlog instead of being refused */
  int ls = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0), one = 1;
  setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t) port), .sin_addr.s_addr = htonl(INADDR_ANY) };
  if (listen_addr && inet_pton(AF_INET, listen_addr, &a.sin_addr) != 1) { fprintf(stderr, "bad address %s\n", listen_addr); return 2; }
  if (bind(ls, (struct sockaddr *) &a, sizeof(a)) || listen(ls, 2)) { perror("listen"); return 1; }
  printf("stone-input: listening on %s port %d\n", listen_addr ? listen_addr : "all addresses", port);

  int tries = 0;
  while (connect_wayland(wl)) {
    if (++tries > 240) { fprintf(stderr, "can't connect to Wayland display %s\n", wl); return 1; }
    usleep(250000);
  }
  printf("stone-input: %s ready\n", wl);

  GError *err = NULL;
  bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
  if (bus)
    g_dbus_connection_signal_subscribe(bus, NULL, "org.stone.Desktop", "ClipboardChanged",
                                       "/org/stone/Desktop", NULL, G_DBUS_SIGNAL_FLAGS_NONE,
                                       on_clipboard_changed, NULL, NULL);
  else
    fprintf(stderr, "no session bus (%s): no clipboard\n", err->message);

  rbuf = g_byte_array_new();
  g_unix_fd_add(wl_display_get_fd(display), G_IO_IN | G_IO_HUP | G_IO_ERR, on_wayland, NULL);
  g_unix_fd_add(ls, G_IO_IN, on_listen, NULL);
  wl_display_flush(display);
  g_main_loop_run(g_main_loop_new(NULL, FALSE));
  return 0;
}
