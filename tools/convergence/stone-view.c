/* stone-view: a low-latency viewer for stone-cast's H.264 stream
 * (docs/desktop-convergence.md, route C).
 *
 *   stone-view [-H HOST] [-f] [-T THREADS] [-m [-K]] [-n] [-c] [-A] [-a MS] [-M]
 *
 * - The stream is cut into frames at stone-cast's access unit delimiters and
 *   each frame is decoded (libavcodec, low delay) as soon as its last byte is
 *   here; a demuxer's parser would wait for the next frame's start.
 * - Each decoded picture becomes a GTK memory texture in its own YUV 4:2:0
 *   format (BT.709, narrow range), so GTK's renderer converts it on the GPU,
 *   and goes into a GtkPicture at once; GTK paints it at the next frame.
 * - Input: keyboard, pointer, buttons and scroll over the window go to
 *   stone-input on the phone (TCP 5602, stone-input.h), which injects them
 *   into the nested desktop. The pointer goes as a position in the video
 *   frame (the picture is letterboxed), keys as evdev codes (the nested
 *   desktop applies its own layout). GTK's key repeats are dropped (the
 *   nested desktop repeats by itself); everything held is released when the
 *   window loses focus. The first click asks the PC's desktop to pass its
 *   system shortcuts (Super, Alt+Tab...) to the window. Kept here:
 *   Ctrl+Alt+F toggles fullscreen, Ctrl+Alt+Q quits.
 *   The local pointer is hidden over the picture, which shows the nested
 *   desktop's own (-c keeps it). The size and rate of the screen the window
 *   is on go to stone-input too, so the phone can offer a mode that fits.
 * - Sound: stone-audio's stream (TCP 5604, stone-audio.h: 48 kHz 16-bit
 *   stereo PCM) is played through PulseAudio (or PipeWire's) from its own
 *   thread, with about MS ms in the output buffer (-a, default 30). The
 *   phone's and the PC's sample clocks drift apart; when the socket holds
 *   more than two chunks or the output buffer more than MS + 15 ms, chunks
 *   are dropped, so the sound stays as close as the picture. -A: no sound.
 * - The connections, the door, reconnecting, the protocol and the sound are
 *   stone-link.c's, shared with stone-dock (the single-board computer's
 *   receiver); this is the GTK front end: decoding, the window, input, the
 *   PC's clipboard and the measurements.
 * - Starting the desktop: before the stream, stone-view knocks on the
 *   phone's door (TCP 5601, stone-input.h), which starts the external
 *   desktop unless it runs (or autostart is off there), and then waits for
 *   the stream. It knocks again when the phone comes back after being
 *   unreachable (plugged in again), not when the desktop was stopped on the
 *   phone; then a click in the window starts it. A line over the picture
 *   says what it's waiting for.
 * - When the stream closes (the external desktop restarted, or the phone
 *   went away), the last picture stays and the stream is connected again
 *   every second; input and sound reconnect by themselves too, at once and
 *   then every quarter second for five seconds after the stream is back
 *   (the phone's services listen before the desktop is up), then every 2 s.
 * - Protocol version 1 (stone-input.h, stone-audio.h): a hello on the input
 *   and sound connections; with a phone that answers:
 *   - the clipboard both ways, text and images (PNG): what is copied on the
 *     PC goes to the phone when the window gets the focus (Wayland gives a
 *     window the clipboard only then), and what is copied on the external
 *     desktop comes here;
 *   - the microphone: recorded from the PC's default input only while an
 *     app on the external desktop records (the phone says when), 48 kHz
 *     mono, on the sound connection. -M: never.
 *   - the volume and media keys go as keys; the phone acts on them.
 * - -n  no input (view only)
 * - -f  fullscreen
 * - -m  measure: with stone-cast -m, udp-time-echo.py and latency-clock.py on
 *   the phone, read the barcode of each picture and take the presentation
 *   time the compositor reports for the frame that showed it. Prints, every
 *   5 s, drawn -> decoded and drawn -> presented (the monitor's own delay
 *   after that is not included). With input, also how long GTK held each
 *   input event before handing it over, and the input connection's round
 *   trip (pings every 250 ms).
 * - -K  with -m: input -> screen. Sends a right Shift press twice a second;
 *   latency-clock.py counts the presses it gets in its third barcode row.
 *   Times each press, on this PC's clock alone, until the first decoded
 *   picture and the first presented frame that show its count.
 *   With sound, -m also prints captured -> heard: each chunk's capture time
 *   on the phone to when it should leave the PC's speakers (now plus the
 *   output latency PulseAudio reports).
 *
 * Build: gcc -O2 -o stone-view stone-view.c stone-link.c stone-link-audio-pulse.c \
 *            $(pkg-config --cflags --libs gtk4 libavcodec libavutil libpulse-simple) -lpthread
 *        (or make -f Makefile.receiver stone-view)
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <glib-unix.h>
#include <gtk/gtk.h>
#include <libavcodec/avcodec.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "stone-link.h"

#define SQ 40
#define X0 60
#define Y0 120
#define BITS 24
#define MASK ((1 << BITS) - 1)
#define RING 128
#define MAXS 20000

static const char *host = "10.15.19.82";
static int measure;
static int64_t offset_ns;            /* phone - here, CLOCK_REALTIME */

static AVCodecContext *ctx;
static AVFrame *frame;
static GtkWidget *picture;
static GdkColorState *bt709;
static GtkWidget *main_win;
static GtkWidget *status_label;
static void report_current_screen(void);

static int cur_drawn = -1;           /* the picture set last */
static struct { gint64 counter; int drawn; int keys; int done; } shown[RING];
static int last_presented_drawn = -1;
static int dec_ms[MAXS], pres_ms[MAXS], n_dec, n_pres, frames;

static unsigned char keys_down[768];
static int buttons_down, shortcuts_inhibited, show_cursor;
static int evdelay_us[MAXS], rtt_us[MAXS], n_evdelay, n_rtt;

#define PROBES 256
static int key_probe, probes_sent, probe_base = -1, cur_keys = -1, last_dec_keys = -1, last_pres_keys = -1;
static gint64 probe_sent_us[PROBES];

static int audio = 1, audio_target_ms = 30, no_mic;
static int heard_ms[MAXS];
static int in_dec_ms[MAXS], in_pres_ms[MAXS], n_in_dec, n_in_pres;

static int64_t realtime_ns(void) {
  struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
  return (int64_t) ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static void clock_offset(void) {
  int s = socket(AF_INET, SOCK_DGRAM, 0);
  struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(5601) };
  inet_pton(AF_INET, host, &a.sin_addr);
  struct timeval tv = { 0, 500000 };
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  int64_t best = -1;
  for (int64_t i = 0; i < 200; i++) {
    int64_t t1 = realtime_ns();
    sendto(s, &i, 8, 0, (struct sockaddr *) &a, sizeof(a));
    int64_t b[2];
    if (recv(s, b, sizeof(b), 0) != 16) continue;
    int64_t t2 = realtime_ns(), rtt = t2 - t1;
    if (best < 0 || rtt < best) { best = rtt; offset_ns = b[1] - (t1 + t2) / 2; }
    usleep(5000);
  }
  close(s);
  printf("clock offset phone - here: %.3f ms (best round trip %.3f ms)\n", offset_ns / 1e6, best / 1e6);
}

/* phone ms (mod 2^24) for a local CLOCK_REALTIME in ns */
static int phone_ms(int64_t rt_ns) { return (int) (((rt_ns + offset_ns) / 1000000) & MASK); }

static int read_row(const AVFrame *f, int y) {
  int value = 0;
  for (int i = 0; i < BITS + 2; i++) {
    int x = X0 + i * SQ + SQ / 2, sum = 0;
    for (int dy = -2; dy <= 2; dy++)
      for (int dx = -2; dx <= 2; dx++)
        sum += f->data[0][(y + dy) * f->linesize[0] + x + dx];
    int bit = sum / 25 < 128;
    if (i == 0 && bit) return -1;
    if (i == BITS + 1 && !bit) return -1;
    if (i > 0 && i <= BITS) value = (value << 1) | bit;
  }
  return value;
}

static int cmp(const void *a, const void *b) { return *(const int *) a - *(const int *) b; }
static void stats(const char *name, int *v, int n) {
  if (!n) { printf("%-24s (none)\n", name); return; }
  int *c = g_memdup2(v, (gsize) n * sizeof(int));
  qsort(c, n, sizeof(int), cmp);
  printf("%-24s min %3d p50 %3d p90 %3d p99 %3d max %3d (%d)\n", name, c[0], c[n / 2],
         c[n * 9 / 10], c[n * 99 / 100 < n ? n * 99 / 100 : n - 1], c[n - 1], n);
  g_free(c);
}

static void show_picture(const AVFrame *f) {
  int w = f->width, h = f->height;
  if (f->format != AV_PIX_FMT_YUV420P && f->format != AV_PIX_FMT_YUVJ420P) return;
  size_t ysz = (size_t) w * h, csz = (size_t) (w / 2) * (h / 2);
  uint8_t *p = g_malloc(ysz + 2 * csz);
  for (int y = 0; y < h; y++) memcpy(p + (size_t) y * w, f->data[0] + y * f->linesize[0], w);
  for (int y = 0; y < h / 2; y++) {
    memcpy(p + ysz + (size_t) y * (w / 2), f->data[1] + y * f->linesize[1], w / 2);
    memcpy(p + ysz + csz + (size_t) y * (w / 2), f->data[2] + y * f->linesize[2], w / 2);
  }
  GBytes *bytes = g_bytes_new_take(p, ysz + 2 * csz);
  GdkMemoryTextureBuilder *b = gdk_memory_texture_builder_new();
  gdk_memory_texture_builder_set_bytes(b, bytes);
  gdk_memory_texture_builder_set_width(b, w);
  gdk_memory_texture_builder_set_height(b, h);
  gdk_memory_texture_builder_set_format(b, GDK_MEMORY_G8_B8_R8_420);
  gdk_memory_texture_builder_set_stride_for_plane(b, 0, (gsize) w);
  gdk_memory_texture_builder_set_stride_for_plane(b, 1, (gsize) w / 2);
  gdk_memory_texture_builder_set_stride_for_plane(b, 2, (gsize) w / 2);
  gdk_memory_texture_builder_set_offset(b, 1, ysz);
  gdk_memory_texture_builder_set_offset(b, 2, ysz + csz);
  if (bt709) gdk_memory_texture_builder_set_color_state(b, bt709);
  GdkTexture *t = gdk_memory_texture_builder_build(b);
  gtk_picture_set_paintable(GTK_PICTURE(picture), GDK_PAINTABLE(t));
  g_object_unref(t);
  g_object_unref(b);
  g_bytes_unref(bytes);
}

/* What stone-view waits for, over the picture and in the title; NULL: nothing */
static void set_status(const char *text) {
  if (!main_win) return;
  gtk_window_set_title(GTK_WINDOW(main_win), text ? text : "stone-view");
  gtk_label_set_text(GTK_LABEL(status_label), text ? text : "");
  gtk_widget_set_visible(status_label, text != NULL);
}

/* One frame from the phone (stone-link): decode it and show it */
static void on_access_unit(const uint8_t *au, size_t n, void *data) {
  (void) data;
  AVPacket *pkt = av_packet_alloc();
  pkt->data = (uint8_t *) au; pkt->size = (int) n;
  if (avcodec_send_packet(ctx, pkt) == 0) {
    while (avcodec_receive_frame(ctx, frame) == 0) {
      frames++;
      if (measure) {
        int v1 = read_row(frame, Y0 + SQ / 2), v2 = read_row(frame, Y0 + 2 * SQ + SQ / 2);
        cur_drawn = (v1 >= 0 && v1 == v2) ? v1 : -1;
        if (cur_drawn >= 0 && n_dec < MAXS) {
          int d = (phone_ms(realtime_ns()) - cur_drawn) & MASK;
          if (d < 5000) dec_ms[n_dec++] = d;
        }
        if (key_probe) {
          int k = read_row(frame, Y0 + 4 * SQ + SQ / 2);
          cur_keys = k;
          if (k >= 0 && probe_base < 0 && probes_sent == 0) probe_base = k;
          if (k >= 0 && probe_base >= 0 && k != last_dec_keys) {
            int kn = (k - probe_base) & MASK;
            last_dec_keys = k;
            if (kn >= 1 && kn <= probes_sent && probes_sent - kn < PROBES && n_in_dec < MAXS)
              in_dec_ms[n_in_dec++] = (int) ((g_get_monotonic_time() - probe_sent_us[kn % PROBES]) / 1000);
          }
        }
      }
      show_picture(frame);
    }
  }
  av_packet_free(&pkt);
}

/* A new stream: it starts with a sync frame */
static void on_stream_started(void *data) {
  (void) data;
  avcodec_flush_buffers(ctx);
}

static void on_status(const char *text, void *data) {
  (void) data;
  set_status(text);
}

static void on_ping_reply(int rtt, void *data) {
  (void) data;
  if (n_rtt < MAXS) rtt_us[n_rtt++] = rtt;
}

/* After each paint: note which picture this frame showed; for frames whose
 * timings are complete, take the compositor's presentation time. */
static void on_after_paint(GdkFrameClock *clock, gpointer data) {
  (void) data;
  gint64 counter = gdk_frame_clock_get_frame_counter(clock);
  int slot = (int) (counter % RING);
  shown[slot].counter = counter; shown[slot].drawn = cur_drawn; shown[slot].keys = cur_keys; shown[slot].done = 0;
  /* monotonic -> realtime, for the presentation times (both in us) */
  int64_t rt_minus_mono_us = g_get_real_time() - g_get_monotonic_time();
  for (gint64 c = counter - RING + 1; c < counter; c++) {
    if (c < 0) continue;
    int s = (int) (c % RING);
    if (shown[s].counter != c || shown[s].done) continue;
    GdkFrameTimings *t = gdk_frame_clock_get_timings(clock, c);
    if (!t || !gdk_frame_timings_get_complete(t)) continue;
    shown[s].done = 1;
    gint64 pres = gdk_frame_timings_get_presentation_time(t);
    int drawn = shown[s].drawn, k = shown[s].keys;
    if (key_probe && pres && k >= 0 && probe_base >= 0 && k != last_pres_keys) {
      int n = (k - probe_base) & MASK;
      last_pres_keys = k;
      if (n >= 1 && n <= probes_sent && probes_sent - n < PROBES && n_in_pres < MAXS)
        in_pres_ms[n_in_pres++] = (int) ((pres - probe_sent_us[n % PROBES]) / 1000);
    }
    if (!pres || drawn < 0 || drawn == last_presented_drawn) continue;
    last_presented_drawn = drawn;     /* the first frame that showed it */
    int d = (phone_ms((pres + rt_minus_mono_us) * 1000) - drawn) & MASK;
    if (d < 5000 && n_pres < MAXS) pres_ms[n_pres++] = d;
  }
}

static gboolean print_stats(gpointer data) {
  (void) data;
  printf("pictures %d; ms:\n", frames);
  stats("drawn -> decoded", dec_ms, n_dec);
  stats("drawn -> presented", pres_ms, n_pres);
  if (stone_link_control_up()) {
    stats("input held by GTK (us)", evdelay_us, n_evdelay);
    stats("input round trip (us)", rtt_us, n_rtt);
  }
  int played, dropped, n_heard;
  stone_link_sound_stats(&played, &dropped, heard_ms, MAXS, &n_heard);
  if (played || dropped) {
    if (measure) stats("sound captured -> heard", heard_ms, n_heard);
    printf("sound: %d chunks played, %d dropped\n", played, dropped);
  }
  if (key_probe) {
    stats("key sent -> decoded", in_dec_ms, n_in_dec);
    stats("key sent -> presented", in_pres_ms, n_in_pres);
  }
  fflush(stdout);
  n_dec = n_pres = n_evdelay = n_rtt = n_in_dec = n_in_pres = 0;
  return G_SOURCE_CONTINUE;
}

/* ---- input ---- */

static int64_t monotonic_us(void) {
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t) ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static void send_input(int type, int state, int32_t a, int32_t b) { stone_link_input(type, state, a, b); }

static void got_text(GObject *src, GAsyncResult *res, gpointer data) {
  (void) data;
  char *t = gdk_clipboard_read_text_finish(GDK_CLIPBOARD(src), res, NULL);
  if (t) stone_link_clipboard(SI_CLIP_TEXT, t, strlen(t));
  g_free(t);
}

static void got_texture(GObject *src, GAsyncResult *res, gpointer data) {
  (void) data;
  GdkTexture *t = gdk_clipboard_read_texture_finish(GDK_CLIPBOARD(src), res, NULL);
  if (!t) return;
  GBytes *png = gdk_texture_save_to_png_bytes(t);
  gsize n; const void *p = g_bytes_get_data(png, &n);
  stone_link_clipboard(SI_CLIP_PNG, p, n);
  g_bytes_unref(png);
  g_object_unref(t);
}

/* The PC's clipboard (Wayland gives it to the window when it has the
 * focus): to the phone, unless it's what came from there */
static void on_clipboard_changed(GdkClipboard *cb, gpointer data) {
  (void) data;
  if (!(stone_link_phone_caps() & STONE_CAP_CLIPBOARD) || gdk_clipboard_is_local(cb)) return;
  GdkContentFormats *f = gdk_clipboard_get_formats(cb);
  if (gdk_content_formats_contain_gtype(f, G_TYPE_STRING) ||
      gdk_content_formats_contain_mime_type(f, "text/plain;charset=utf-8") ||
      gdk_content_formats_contain_mime_type(f, "text/plain"))
    gdk_clipboard_read_text_async(cb, NULL, got_text, NULL);
  else if (gdk_content_formats_contain_gtype(f, GDK_TYPE_TEXTURE) ||
           gdk_content_formats_contain_mime_type(f, "image/png"))
    gdk_clipboard_read_texture_async(cb, NULL, got_texture, NULL);
}

/* The external desktop's clipboard: into the PC's */
static void clipboard_from_phone(int kind, const uint8_t *p, size_t n, void *data) {
  (void) data;
  GdkClipboard *cb = gdk_display_get_clipboard(gdk_display_get_default());
  if (kind == SI_CLIP_PNG) {
    GBytes *b = g_bytes_new(p, n);
    GdkTexture *t = gdk_texture_new_from_bytes(b, NULL);
    if (t) { gdk_clipboard_set_texture(cb, t); g_object_unref(t); }
    g_bytes_unref(b);
  } else {
    char *t = g_strndup((const char *) p, n);
    gdk_clipboard_set_text(cb, t);
    g_free(t);
  }
}

/* The phone's hello: what was copied on the PC before the connection */
static void on_phone_hello(uint32_t version, uint32_t caps, void *data) {
  (void) version; (void) caps; (void) data;
  on_clipboard_changed(gdk_display_get_clipboard(gdk_display_get_default()), NULL);
}

static void release_all(void) {
  memset(keys_down, 0, sizeof(keys_down));
  buttons_down = 0;
  send_input(SI_RELEASE_ALL, 0, 0, 0);
}

/* A point in the window's surface -> 0..65535 in the video frame; FALSE
 * outside the picture's letterboxed content. */
static gboolean frame_position(double sx, double sy, int32_t *fx, int32_t *fy) {
  GdkPaintable *p = gtk_picture_get_paintable(GTK_PICTURE(picture));
  GtkNative *native = gtk_widget_get_native(picture);
  if (!p || !native) return FALSE;
  double nx, ny;
  gtk_native_get_surface_transform(native, &nx, &ny);
  graphene_point_t in = GRAPHENE_POINT_INIT((float) (sx - nx), (float) (sy - ny)), out;
  if (!gtk_widget_compute_point(GTK_WIDGET(native), picture, &in, &out)) return FALSE;
  double pw = gdk_paintable_get_intrinsic_width(p), ph = gdk_paintable_get_intrinsic_height(p);
  double ww = gtk_widget_get_width(picture), wh = gtk_widget_get_height(picture);
  if (pw <= 0 || ph <= 0 || ww <= 0 || wh <= 0) return FALSE;
  double scale = MIN(ww / pw, wh / ph), cw = pw * scale, ch = ph * scale;
  double u = (out.x - (ww - cw) / 2) / cw, v = (out.y - (wh - ch) / 2) / ch;
  gboolean inside = u >= 0 && u <= 1 && v >= 0 && v <= 1;
  *fx = (int32_t) (CLAMP(u, 0, 1) * 65535 + 0.5);
  *fy = (int32_t) (CLAMP(v, 0, 1) * 65535 + 0.5);
  return inside;
}

static int evdev_button(guint b) {
  switch (b) {
  case 1: return 0x110;  /* BTN_LEFT */
  case 2: return 0x112;  /* BTN_MIDDLE */
  case 3: return 0x111;  /* BTN_RIGHT */
  case 8: return 0x113;  /* BTN_SIDE */
  case 9: return 0x114;  /* BTN_EXTRA */
  default: return 0;
  }
}

static void note_delay(GdkEvent *ev) {
  if (!measure || n_evdelay >= MAXS) return;
  int64_t d = monotonic_us() - (int64_t) gdk_event_get_time(ev) * 1000;
  if (d >= 0 && d < 1000000) evdelay_us[n_evdelay++] = (int) d;
}

static gboolean on_input_event(GtkEventControllerLegacy *c, GdkEvent *ev, gpointer data) {
  GtkWindow *win = data;
  (void) c;
  GdkEventType type = gdk_event_get_event_type(ev);
  /* stopped on the phone: a click starts it */
  if (stone_link_stopped() && type == GDK_BUTTON_PRESS) {
    stone_link_knock();
    return TRUE;
  }
  if (!stone_link_control_up()) return FALSE;
  double x, y;
  int32_t fx, fy;
  switch (type) {
  case GDK_MOTION_NOTIFY:
    if (gdk_event_get_position(ev, &x, &y) && (frame_position(x, y, &fx, &fy) || buttons_down)) {
      note_delay(ev);
      send_input(SI_MOTION, 0, fx, fy);
    }
    return FALSE;
  case GDK_BUTTON_PRESS:
  case GDK_BUTTON_RELEASE: {
    int b = evdev_button(gdk_button_event_get_button(ev)), down = type == GDK_BUTTON_PRESS;
    if (!b || !gdk_event_get_position(ev, &x, &y)) return FALSE;
    gboolean inside = frame_position(x, y, &fx, &fy);
    if (down && !inside) return FALSE;
    if (down && !shortcuts_inhibited) {
      GdkSurface *s = gtk_native_get_surface(gtk_widget_get_native(picture));
      if (GDK_IS_TOPLEVEL(s)) gdk_toplevel_inhibit_system_shortcuts(GDK_TOPLEVEL(s), ev);
      shortcuts_inhibited = 1;
    }
    send_input(SI_MOTION, 0, fx, fy);
    send_input(SI_BUTTON, down, b, 0);
    if (down) buttons_down |= 1 << (b - 0x110); else buttons_down &= ~(1 << (b - 0x110));
    return TRUE;
  }
  case GDK_SCROLL: {
    double dx = 0, dy = 0;
    int src = SI_SCROLL_WHEEL;
    GdkDevice *dev = gdk_event_get_device(ev);
    if (dev && gdk_device_get_source(dev) == GDK_SOURCE_TOUCHPAD) src = SI_SCROLL_FINGER;
    switch (gdk_scroll_event_get_direction(ev)) {
    case GDK_SCROLL_UP: dy = -1; break;
    case GDK_SCROLL_DOWN: dy = 1; break;
    case GDK_SCROLL_LEFT: dx = -1; break;
    case GDK_SCROLL_RIGHT: dx = 1; break;
    case GDK_SCROLL_SMOOTH:
      gdk_scroll_event_get_deltas(ev, &dx, &dy);
      if (gdk_scroll_event_get_unit(ev) == GDK_SCROLL_UNIT_SURFACE) { dx /= 10; dy /= 10; }
      break;
    }
    if (dx == 0 && dy == 0) return TRUE;
    send_input(SI_SCROLL, src, (int32_t) (dx * 1000), (int32_t) (dy * 1000));
    return TRUE;
  }
  case GDK_KEY_PRESS:
  case GDK_KEY_RELEASE: {
    guint kc = gdk_key_event_get_keycode(ev), down = type == GDK_KEY_PRESS;
    if (kc < 8 || kc - 8 >= sizeof(keys_down)) return TRUE;
    guint code = kc - 8;
    GdkModifierType mods = gdk_event_get_modifier_state(ev);
    if (down && (mods & GDK_CONTROL_MASK) && (mods & GDK_ALT_MASK)) {
      guint kv = gdk_key_event_get_keyval(ev);
      if (kv == GDK_KEY_f || kv == GDK_KEY_F || kv == GDK_KEY_q || kv == GDK_KEY_Q) {
        release_all();
        if (kv == GDK_KEY_q || kv == GDK_KEY_Q) gtk_window_destroy(win);
        else if (gtk_window_is_fullscreen(win)) gtk_window_unfullscreen(win);
        else gtk_window_fullscreen(win);
        return TRUE;
      }
    }
    if (keys_down[code] == down) return TRUE;   /* GTK's key repeat */
    keys_down[code] = (unsigned char) down;
    note_delay(ev);
    send_input(SI_KEY, (int) down, (int32_t) code, 0);
    return TRUE;
  }
  default:
    return FALSE;
  }
}

static void on_active(GObject *win, GParamSpec *pspec, gpointer data) {
  (void) pspec; (void) data;
  if (!gtk_window_is_active(GTK_WINDOW(win))) release_all();
}

static gboolean send_ping(gpointer data) {
  (void) data;
  send_input(SI_PING, 0, 0, 0);
  return G_SOURCE_CONTINUE;
}

static gboolean send_probe(gpointer data) {
  (void) data;
  if (probe_base < 0) return G_SOURCE_CONTINUE;   /* not read the count yet */
  probes_sent++;
  probe_sent_us[probes_sent % PROBES] = g_get_monotonic_time();
  send_input(SI_KEY, 1, 54, 0);                   /* KEY_RIGHTSHIFT */
  send_input(SI_KEY, 0, 54, 0);
  return G_SOURCE_CONTINUE;
}

/* The screen the window is on: its size in pixels and its rate. The scale is
 * the one the compositor gives the window (fractional-scale), not the
 * monitor's: GTK 4.22 works a monitor's scale out from its mode and logical
 * widths, without the rotation, so a 4K monitor in portrait at scale 2 came
 * out at 3.56 (3840 / 1080) and 3840x6827. Sent again only when it changes. */
static GdkMonitor *screen_mon;
static int screen_sent[3];
static void report_screen(GdkSurface *surface, GdkMonitor *mon, int force) {
  if (mon) screen_mon = mon;
  mon = screen_mon;
  if (!surface || !mon || !stone_link_control_up()) return;
  GdkRectangle g;
  gdk_monitor_get_geometry(mon, &g);
  double scale = gdk_surface_get_scale(surface);
  int w = (int) (g.width * scale + 0.5), h = (int) (g.height * scale + 0.5);
  int hz = (gdk_monitor_get_refresh_rate(mon) + 500) / 1000;
  if (!force && w == screen_sent[0] && h == screen_sent[1] && hz == screen_sent[2]) return;
  screen_sent[0] = w; screen_sent[1] = h; screen_sent[2] = hz;
  stone_link_screen(w, h, hz);
}

/* After (re)connecting the input link: always sent. The monitor the window
 * last entered; GTK's monitor at the surface is only a guess on Wayland
 * (no window positions), and it named another screen. */
static void report_current_screen(void) {
  GdkSurface *surface = main_win ? gtk_native_get_surface(GTK_NATIVE(main_win)) : NULL;
  if (!surface) return;
  report_screen(surface, screen_mon ? NULL :
                gdk_display_get_monitor_at_surface(gdk_surface_get_display(surface), surface), 1);
}

static void on_control_up(void *data) {
  (void) data;
  report_current_screen();
}

static void on_enter_monitor(GdkSurface *surface, GdkMonitor *mon, gpointer data) {
  (void) data;
  report_screen(surface, mon, 0);
}

/* The compositor's scale for the window can come after enter-monitor */
static void on_surface_scale(GObject *surface, GParamSpec *pspec, gpointer data) {
  (void) pspec; (void) data;
  report_screen(GDK_SURFACE(surface), NULL, 0);
}

static void on_realize(GtkWidget *w, gpointer data) {
  (void) data;
  GdkFrameClock *clock = gtk_widget_get_frame_clock(w);
  if (measure && clock)
    g_signal_connect(clock, "after-paint", G_CALLBACK(on_after_paint), NULL);
  GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(w));
  if (surface) {
    g_signal_connect(surface, "enter-monitor", G_CALLBACK(on_enter_monitor), NULL);
    g_signal_connect(surface, "notify::scale", G_CALLBACK(on_surface_scale), NULL);
  }
}

int main(int argc, char **argv) {
  int fullscreen = 0, threads = 1, input = 1;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-H") && i + 1 < argc) host = argv[++i];
    else if (!strcmp(argv[i], "-f")) fullscreen = 1;
    else if (!strcmp(argv[i], "-T") && i + 1 < argc) threads = atoi(argv[++i]);
    else if (!strcmp(argv[i], "-m")) measure = 1;
    else if (!strcmp(argv[i], "-n")) input = 0;
    else if (!strcmp(argv[i], "-c")) show_cursor = 1;
    else if (!strcmp(argv[i], "-K")) key_probe = 1;
    else if (!strcmp(argv[i], "-A")) audio = 0;
    else if (!strcmp(argv[i], "-a") && i + 1 < argc) audio_target_ms = atoi(argv[++i]);
    else if (!strcmp(argv[i], "-M")) no_mic = 1;
    else { fprintf(stderr, "usage: %s [-H HOST] [-f] [-T THREADS] [-m [-K]] [-n] [-c] [-A] [-a MS] [-M]\n", argv[0]); return 2; }
  }
  if (key_probe && !measure) { fprintf(stderr, "-K needs -m\n"); return 2; }
  if (measure) clock_offset();

  const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_H264);
  ctx = avcodec_alloc_context3(codec);
  ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;
  ctx->thread_count = threads;
  ctx->thread_type = FF_THREAD_SLICE;
  if (avcodec_open2(ctx, codec, NULL) < 0) { fprintf(stderr, "avcodec_open2 failed\n"); return 1; }
  frame = av_frame_alloc();

  gtk_init();
  GdkCicpParams *cicp = gdk_cicp_params_new();
  gdk_cicp_params_set_color_primaries(cicp, 1);       /* BT.709 */
  gdk_cicp_params_set_transfer_function(cicp, 1);
  gdk_cicp_params_set_matrix_coefficients(cicp, 1);
  gdk_cicp_params_set_range(cicp, GDK_CICP_RANGE_NARROW);
  GError *err = NULL;
  bt709 = gdk_cicp_params_build_color_state(cicp, &err);
  if (!bt709) fprintf(stderr, "BT.709 colour state: %s\n", err->message);

  GtkWidget *win = main_win = gtk_window_new();
  gtk_window_set_title(GTK_WINDOW(win), "stone-view");
  gtk_window_set_default_size(GTK_WINDOW(win), 1280, 720);
  picture = gtk_picture_new();
  gtk_picture_set_content_fit(GTK_PICTURE(picture), GTK_CONTENT_FIT_CONTAIN);
  GtkWidget *overlay = gtk_overlay_new();
  gtk_overlay_set_child(GTK_OVERLAY(overlay), picture);
  status_label = gtk_label_new("");
  gtk_widget_add_css_class(status_label, "osd");
  gtk_widget_set_halign(status_label, GTK_ALIGN_CENTER);
  gtk_widget_set_valign(status_label, GTK_ALIGN_END);
  gtk_widget_set_margin_bottom(status_label, 32);
  gtk_label_set_wrap(GTK_LABEL(status_label), TRUE);
  gtk_widget_set_can_target(status_label, FALSE);
  gtk_widget_set_visible(status_label, FALSE);
  {
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, "label.osd { padding: 10px 18px; border-radius: 12px; "
                                      "background: rgba(0,0,0,0.7); color: white; font-size: 120%; }");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  }
  gtk_overlay_add_overlay(GTK_OVERLAY(overlay), status_label);
  gtk_window_set_child(GTK_WINDOW(win), overlay);
  g_signal_connect(win, "realize", G_CALLBACK(on_realize), NULL);
  StoneLinkCallbacks cbs = {
    .status = on_status, .stream_started = on_stream_started, .access_unit = on_access_unit,
    .control_up = on_control_up, .phone_hello = on_phone_hello, .clipboard = clipboard_from_phone,
    .ping_reply = on_ping_reply,
  };
  StoneLinkOptions lo = {
    .flags = (input ? STONE_LINK_INPUT : 0) | (audio ? STONE_LINK_AUDIO : 0) | (audio && !no_mic ? STONE_LINK_MIC : 0),
    .audio_target_ms = audio_target_ms,
    .clock_offset_ns = measure ? offset_ns : 0,
  };
  stone_link_start(host, &lo, &cbs, NULL);
  if (input) {
    GtkEventController *legacy = gtk_event_controller_legacy_new();
    gtk_event_controller_set_propagation_phase(legacy, GTK_PHASE_CAPTURE);
    g_signal_connect(legacy, "event", G_CALLBACK(on_input_event), win);
    gtk_widget_add_controller(win, legacy);
    g_signal_connect(win, "notify::is-active", G_CALLBACK(on_active), NULL);
    if (!show_cursor) gtk_widget_set_cursor_from_name(picture, "none");
    if (measure) g_timeout_add(250, send_ping, NULL);
    if (key_probe) g_timeout_add(500, send_probe, NULL);
  }
  g_signal_connect(gdk_display_get_clipboard(gdk_display_get_default()), "changed",
                   G_CALLBACK(on_clipboard_changed), NULL);
  if (fullscreen) gtk_window_fullscreen(GTK_WINDOW(win));
  gtk_window_present(GTK_WINDOW(win));

  if (measure) g_timeout_add_seconds(5, print_stats, NULL);

  while (g_list_model_get_n_items(gtk_window_get_toplevels()) > 0)
    g_main_context_iteration(NULL, TRUE);
  return 0;
}
