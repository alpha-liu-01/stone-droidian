/* stone-dock: the external desktop on a single-board computer's screen
 * (docs/desktop-convergence.md, route C, "The receiver for a single-board
 * computer"). Made for weak boards (RK3566, RK3528 class: little CPU, a
 * hardware H.264 decoder): nothing goes through the CPU but the network and
 * the input.
 *
 *   stone-dock [-H HOST] [-A] [-M] [-n] [-a MS] [-m]
 *
 * - The link to the phone (the door, reconnecting, the protocol, the sound
 *   and the microphone) is stone-link.c's, shared with stone-view.
 * - Video: each frame goes into a GStreamer pipeline, appsrc ! DECODER !
 *   SINK (h264parse in between for decoders that don't parse it themselves). DECODER is the first one there is of v4l2slh264dec
 *   (V4L2 stateless: Rockchip and Allwinner on mainline kernels),
 *   v4l2h264dec (V4L2 stateful: Raspberry Pi, Amlogic), mppvideodec
 *   (Rockchip's vendor kernels), vah264dec (a PC), avdec_h264 (software, the
 *   last resort); STONE_DOCK_DECODER names another. SINK is kmssink: the
 *   decoded buffers go on a display plane as they are (dma-buf, no copy,
 *   scaled by the display controller, no desktop needed);
 *   STONE_DOCK_SINK names another (waylandsink or glimagesink to try it in a
 *   window). Shown at once (sync=false). Between decoder and sink, a queue
 *   of one picture that drops the older one: kmssink shows a picture per
 *   display refresh (the desktop at 120 frames a second on a 60 Hz screen,
 *   or a 30 Hz panel), and without it the frames waited in front of the
 *   decoder and the delay grew by seconds (an RK3399 tablet: 7 to 9 s). Every
 *   frame is still decoded (each depends on the one before); only the
 *   newest picture is shown.
 * - The phone's encoder says (in its SPS) that a decoder needs a picture
 *   buffer of one frame. GStreamer's H.264 decoders (VA, V4L2 stateless...)
 *   then output a picture only when the next one needs its place: each
 *   frame came a frame late, and on a still desktop the last change never
 *   showed. Each SPS gets max_dec_frame_buffering 2 (a valid upper bound),
 *   so their low-latency rules apply and each picture comes out as soon as
 *   it's decoded (sps_room_for_two below).
 * - While there is no stream, the screen says what it waits for (a second
 *   pipeline: videotestsrc ! textoverlay ! SINK).
 * - The screen's size goes to the phone, which offers a mode that fits it.
 * - Input: keyboards, mice, touchpads, touchscreens (libinput, all of
 *   seat0). Keys go as they come (evdev codes, which the phone uses); the
 *   pointer moves an absolute position over the desktop, one desktop pixel
 *   per unit of motion (libinput's acceleration applied); the desktop draws
 *   its own pointer. On a touchscreen the first finger points and holds the
 *   left button, mapped to the picture as kmssink shows it (scaled to fit,
 *   centred).
 *   Needs access to /dev/input (root, or the input group).
 * - On a text console it switches it to graphics and turns its keyboard off,
 *   so keys don't also go to a login prompt; both are put back at exit.
 * - Sound: ALSA (STONE_ALSA_OUT, STONE_ALSA_IN; stone-link-audio-alsa.c), or
 *   PulseAudio if built with stone-link-audio-pulse.c.
 * - -A no sound, -M no microphone, -n no input, -a MS the sound's output
 *   buffer (default 30). A click or key while the phone says the desktop
 *   isn't running starts it.
 * - -m measure: every 5 s, how long frames spent in the pipeline, from
 *   the moment each was pushed in to its arrival at the sink (h264parse and
 *   the decoder), median and worst, and the frames a second; to compare
 *   decoders on a board.
 *
 * Build: make -f Makefile.receiver stone-dock
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <glib-unix.h>
#include <gst/app/gstappsrc.h>
#include <gst/gst.h>
#include <libinput.h>
#include <libudev.h>
#include <linux/input-event-codes.h>
#include <dirent.h>
#if __has_include(<drm/drm_mode.h>)
#include <drm/drm.h>
#include <drm/drm_mode.h>
#else
#include <libdrm/drm.h>
#include <libdrm/drm_mode.h>
#endif
#include <linux/kd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "stone-link.h"

static const char *host = "10.15.19.82";
static GMainLoop *loop;
static GstElement *video, *appsrc, *status_pipe, *status_text;
static const char *sink_name = "kmssink";
static int discont = 1;
static int frame_w = 1360, frame_h = 768;    /* the stream's size, from the decoder's caps */
static int screen_sent;
static int disp_w, disp_h;                   /* the screen, from kmssink */
static int measure;
#define MAXS 4096
static int lat_us[MAXS], n_lat, frames_in, dec_us[MAXS], n_dec;

/* ---- the console ---- */
static int tty_fd = -1, tty_kbmode = -1;

static void console_take(void) {
  if (!isatty(STDIN_FILENO)) return;
  tty_fd = STDIN_FILENO;
  if (ioctl(tty_fd, KDGKBMODE, &tty_kbmode) < 0) { tty_fd = -1; return; }
  ioctl(tty_fd, KDSETMODE, KD_GRAPHICS);
  ioctl(tty_fd, KDSKBMODE, K_OFF);
}

static void console_give_back(void) {
  if (tty_fd < 0) return;
  ioctl(tty_fd, KDSKBMODE, tty_kbmode);
  ioctl(tty_fd, KDSETMODE, KD_TEXT);
  tty_fd = -1;
}

/* ---- GStreamer ---- */

/* GStreamer's H.264 decoders (GstH264Decoder: VA, V4L2 stateless, ...)
 * hold each picture until the next one comes, for the reordering rules, when
 * the stream doesn't say it has none; stone-cast's frames come only when
 * the desktop changes, so a change stayed off the screen until the next one
 * (a still desktop showed nothing). compliance=flexible outputs at once. */
static void low_delay(GstElement *e) {
  if (g_object_class_find_property(G_OBJECT_GET_CLASS(e), "compliance"))
    gst_util_set_object_arg(G_OBJECT(e), "compliance", "flexible");
}

static GstElement *make_decoder(void) {
  const char *env = getenv("STONE_DOCK_DECODER");
  static const char *order[] = { "v4l2slh264dec", "v4l2h264dec", "mppvideodec", "vah264dec", "avdec_h264", NULL };
  if (env && *env) {
    GstElement *e = gst_element_factory_make(env, "decoder");
    if (!e) fprintf(stderr, "no decoder %s\n", env);
    else low_delay(e);
    return e;
  }
  for (int i = 0; order[i]; i++) {
    GstElement *e = gst_element_factory_make(order[i], "decoder");
    if (!e) continue;
    if (!strcmp(order[i], "avdec_h264")) {
      /* software: slice threads only, no frame delay */
      g_object_set(e, "max-threads", 0, NULL);
      if (g_object_class_find_property(G_OBJECT_GET_CLASS(e), "thread-type"))
        gst_util_set_object_arg(G_OBJECT(e), "thread-type", "slice");
      fprintf(stderr, "decoder: avdec_h264, in software (no hardware decoder found)\n");
    } else {
      fprintf(stderr, "decoder: %s\n", order[i]);
      low_delay(e);
    }
    return e;
  }
  fprintf(stderr, "no H.264 decoder (install gstreamer1.0-plugins-bad or gstreamer1.0-libav)\n");
  return NULL;
}

/* The display's DRM driver, for kmssink. Left to itself, kmssink tries a
 * list of drivers in order (i915, radeon, nouveau, vmwgfx, exynos, amdgpu,
 * imx-dcss, imx-drm, imx-lcdif, then rockchip...), and libdrm looks for each
 * absent one in /dev/dri/card0..63, waiting up to 50 x 20 us for every card
 * that doesn't exist: on an RK3399 about 2 s of a busy main loop at each
 * start of a kmssink (the status screen and the video, each time they
 * change over), no frames meanwhile. The driver of the first card with a
 * connector (in /sys/class/drm), asked with DRM_IOCTL_VERSION, makes it the
 * first try. STONE_DOCK_DRM_DRIVER names another. */
static int display_card = -1;          /* the card with a connector */

static char *display_driver(void) {
  const char *env = getenv("STONE_DOCK_DRM_DRIVER");
  if (env && *env) return g_strdup(env);
  DIR *d = opendir("/sys/class/drm");
  if (!d) return NULL;
  struct dirent *e;
  int card = -1;
  while ((e = readdir(d))) {
    int n, len = 0;
    /* a connector: cardN-NAME */
    if (sscanf(e->d_name, "card%d-%n", &n, &len) == 1 && len > 0 && (card < 0 || n < card)) card = n;
  }
  closedir(d);
  if (card < 0) return NULL;
  display_card = card;
  char path[64], name[64] = "";
  snprintf(path, sizeof(path), "/dev/dri/card%d", card);
  int fd = open(path, O_RDWR | O_CLOEXEC);
  if (fd < 0) return NULL;
  struct drm_version v = { .name_len = sizeof(name) - 1, .name = name };
  int ok = ioctl(fd, DRM_IOCTL_VERSION, &v) == 0;
  close(fd);
  if (!ok || !name[0]) return NULL;
  name[v.name_len < sizeof(name) ? v.name_len : sizeof(name) - 1] = 0;
  fprintf(stderr, "display: %s (%s)\n", path, name);
  return g_strdup(name);
}

/* The screen's refresh rate, in whole Hz (0: unknown): the mode of the CRTC
 * driving the first connected connector (kmssink keeps the mode it finds),
 * or that connector's preferred mode. The phone caps the stream at it. */
static int refresh_rate(void) {
  if (display_card < 0) return 0;
  char path[64];
  snprintf(path, sizeof(path), "/dev/dri/card%d", display_card);
  int fd = open(path, O_RDWR | O_CLOEXEC), hz = 0;
  if (fd < 0) return 0;
  struct drm_mode_card_res res = { 0 };
  uint32_t conns[32];
  if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) == 0 && res.count_connectors) {
    if (res.count_connectors > 32) res.count_connectors = 32;
    struct drm_mode_card_res r2 = { .count_connectors = res.count_connectors,
                                    .connector_id_ptr = (uint64_t) (uintptr_t) conns };
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &r2) == 0) {
      for (uint32_t i = 0; i < r2.count_connectors && !hz; i++) {
        struct drm_mode_modeinfo modes[64];
        struct drm_mode_get_connector c = { .connector_id = conns[i] };
        if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) || c.connection != 1 /* connected */) continue;
        uint32_t nmodes = c.count_modes > 64 ? 64 : c.count_modes;
        struct drm_mode_get_connector c2 = { .connector_id = conns[i], .count_modes = nmodes,
                                             .modes_ptr = (uint64_t) (uintptr_t) modes };
        if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c2)) continue;
        /* the mode it shows now */
        if (c2.encoder_id) {
          struct drm_mode_get_encoder e = { .encoder_id = c2.encoder_id };
          if (ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &e) == 0 && e.crtc_id) {
            struct drm_mode_crtc cr = { .crtc_id = e.crtc_id };
            if (ioctl(fd, DRM_IOCTL_MODE_GETCRTC, &cr) == 0 && cr.mode_valid && cr.mode.htotal && cr.mode.vtotal)
              hz = (int) ((cr.mode.clock * 1000.0) / (cr.mode.htotal * (double) cr.mode.vtotal) + 0.5);
          }
        }
        /* else its preferred one */
        for (uint32_t m = 0; m < nmodes && !hz; m++)
          if (modes[m].type & DRM_MODE_TYPE_PREFERRED && modes[m].htotal && modes[m].vtotal)
            hz = (int) ((modes[m].clock * 1000.0) / (modes[m].htotal * (double) modes[m].vtotal) + 0.5);
      }
    }
  }
  close(fd);
  return hz;
}

static GstElement *make_sink(const char *name) {
  static char *driver;
  static int looked;
  GstElement *s = gst_element_factory_make(sink_name, name);
  if (!s) { fprintf(stderr, "no %s\n", sink_name); return NULL; }
  if (!strcmp(sink_name, "kmssink")) {
    if (!looked) { driver = display_driver(); looked = 1; }
    if (driver) g_object_set(s, "driver-name", driver, NULL);
  }
  g_object_set(s, "sync", FALSE, NULL);
  /* kmssink waits for the vertical blank itself; on an atomic driver (all
   * current boards' display drivers) the commit already does, so each
   * picture took two refreshes (30 a second on a 60 Hz panel) */
  if (g_object_class_find_property(G_OBJECT_GET_CLASS(s), "skip-vsync"))
    g_object_set(s, "skip-vsync", TRUE, NULL);
  return s;
}

/* The decoder's output: the stream's size (for the pointer) */
static GstPadProbeReturn on_caps(GstPad *pad, GstPadProbeInfo *info, gpointer data) {
  (void) pad; (void) data;
  GstEvent *ev = GST_PAD_PROBE_INFO_EVENT(info);
  if (GST_EVENT_TYPE(ev) == GST_EVENT_CAPS) {
    GstCaps *caps; gst_event_parse_caps(ev, &caps);
    GstStructure *st = gst_caps_get_structure(caps, 0);
    int w, h;
    if (gst_structure_get_int(st, "width", &w) && gst_structure_get_int(st, "height", &h)) {
      frame_w = w; frame_h = h;
      printf("stream: %dx%d\n", w, h);
      fflush(stdout);
    }
  }
  return GST_PAD_PROBE_OK;
}

static void report_screen(GstElement *sink) {
  if (screen_sent || !stone_link_control_up() || !sink) return;
  if (!g_object_class_find_property(G_OBJECT_GET_CLASS(sink), "display-width")) return;
  int w = 0, h = 0;
  g_object_get(sink, "display-width", &w, "display-height", &h, NULL);
  if (w <= 0 || h <= 0) return;
  disp_w = w; disp_h = h;
  stone_link_screen(w, h, refresh_rate());
  screen_sent = 1;
}

static gboolean on_bus(GstBus *bus, GstMessage *m, gpointer data) {
  (void) bus; (void) data;
  if (GST_MESSAGE_TYPE(m) == GST_MESSAGE_ERROR) {
    GError *e; char *dbg;
    gst_message_parse_error(m, &e, &dbg);
    fprintf(stderr, "%s: %s\n", GST_OBJECT_NAME(GST_MESSAGE_SRC(m)), e->message);
    g_error_free(e); g_free(dbg);
  } else if (GST_MESSAGE_TYPE(m) == GST_MESSAGE_STATE_CHANGED && GST_MESSAGE_SRC(m) == GST_OBJECT(video)) {
    GstState old, now;
    gst_message_parse_state_changed(m, &old, &now, NULL);
    if (now == GST_STATE_PLAYING) {
      GstElement *sink = gst_bin_get_by_name(GST_BIN(video), "sink");
      report_screen(sink);
      gst_object_unref(sink);
    }
  }
  return G_SOURCE_CONTINUE;
}

/* -m: a frame's time in the pipeline (appsrc stamped it when pushed), at
 * the decoder's input (data set) and at the sink */
static GstPadProbeReturn on_sink_buffer(GstPad *pad, GstPadProbeInfo *info, gpointer data) {
  int *v = data ? dec_us : lat_us, *n = data ? &n_dec : &n_lat;
  GstBuffer *b = GST_PAD_PROBE_INFO_BUFFER(info);
  GstElement *e = gst_pad_get_parent_element(pad);
  GstClock *clock = e ? gst_element_get_clock(e) : NULL;
  if (clock && GST_BUFFER_PTS_IS_VALID(b) && *n < MAXS) {
    GstClockTime now = gst_clock_get_time(clock) - gst_element_get_base_time(e);
    if (now > GST_BUFFER_PTS(b)) v[(*n)++] = (int) ((now - GST_BUFFER_PTS(b)) / 1000);
  }
  if (clock) gst_object_unref(clock);
  if (e) gst_object_unref(e);
  return GST_PAD_PROBE_OK;
}

static int cmp_int(const void *a, const void *b) { return *(const int *) a - *(const int *) b; }
static gboolean print_stats(gpointer data) {
  (void) data;
  int n = n_lat;
  if (n) {
    qsort(lat_us, (size_t) n, sizeof(int), cmp_int);
    printf("pipeline: %d frames in, %d shown, %.1f a second; pushed -> sink median %.1f ms, p90 %.1f, worst %.1f\n",
           frames_in, n, n / 5.0, lat_us[n / 2] / 1000.0, lat_us[n * 9 / 10] / 1000.0, lat_us[n - 1] / 1000.0);
  } else {
    printf("pipeline: %d frames in, none shown\n", frames_in);
  }
  if (n_dec) {
    qsort(dec_us, (size_t) n_dec, sizeof(int), cmp_int);
    printf("          %d into the decoder; pushed -> decoder median %.1f ms, worst %.1f\n",
           n_dec, dec_us[n_dec / 2] / 1000.0, dec_us[n_dec - 1] / 1000.0);
  }
  unsigned long w, r, b, f;
  stone_link_stream_stats(&w, &r, &b, &f);
  printf("          stream: %.0f wake-ups, %.0f reads, %.0f frames a second, %.1f Mbit/s, %.0f bytes a read\n",
         w / 5.0, r / 5.0, f / 5.0, b * 8 / 5e6, r ? (double) b / r : 0);
  n_lat = n_dec = frames_in = 0;
  return G_SOURCE_CONTINUE;
}

static int build_video(void) {
  video = gst_pipeline_new("video");
  appsrc = gst_element_factory_make("appsrc", "src");
  GstElement *parse = gst_element_factory_make("h264parse", "parse");
  GstElement *dec = make_decoder(), *sink = make_sink("sink");
  if (!appsrc || !parse || !dec || !sink) return -1;
  /* a software decoder's pictures are in system memory, in a format the sink
   * may not take: converted. Hardware decoders link straight to the sink, so
   * their dma-bufs reach the display untouched. */
  GstElement *conv = NULL;
  if (!strcmp(GST_OBJECT_NAME(gst_element_get_factory(dec)), "avdec_h264"))
    conv = gst_element_factory_make("videoconvert", "convert");
  /* the newest decoded picture only (see above) */
  GstElement *newest = gst_element_factory_make("queue", "newest");
  if (!newest) return -1;
  g_object_set(newest, "max-size-buffers", 1, "max-size-bytes", 0, "max-size-time", (guint64) 0, NULL);
  gst_util_set_object_arg(G_OBJECT(newest), "leaky", "downstream");
  GstCaps *caps = gst_caps_from_string("video/x-h264,stream-format=byte-stream,alignment=au");
  g_object_set(appsrc, "caps", caps, "is-live", TRUE, "format", GST_FORMAT_TIME,
               "do-timestamp", TRUE, "min-latency", (gint64) 0, "max-bytes", (guint64) (8 << 20), NULL);
  gst_caps_unref(caps);
  /* GStreamer's H.264 decoders (those with "compliance": V4L2 stateless,
   * VA, ...) parse the stream themselves, and stone-link hands over whole
   * access units, so h264parse would only parse it twice: without it, 1.6 %
   * of a core less on an RK3399 at 110 frames a second, the same latency.
   * The others (stateful V4L2, MPP, software) keep it. */
  if (g_object_class_find_property(G_OBJECT_GET_CLASS(dec), "compliance")) {
    gst_object_unref(parse);
    parse = NULL;
  }
  gst_bin_add_many(GST_BIN(video), appsrc, dec, newest, sink, NULL);
  if (parse) gst_bin_add(GST_BIN(video), parse);
  if (conv) gst_bin_add(GST_BIN(video), conv);
  GstElement *first = parse ? parse : dec;
  if (parse && !gst_element_link(parse, dec)) first = NULL;
  if (!first || !gst_element_link(appsrc, first) ||
      !(conv ? gst_element_link_many(dec, conv, newest, sink, NULL)
             : gst_element_link_many(dec, newest, sink, NULL))) {
    fprintf(stderr, "can't link appsrc ! h264parse ! %s ! %s\n", GST_OBJECT_NAME(gst_element_get_factory(dec)), sink_name);
    return -1;
  }
  GstPad *pad = gst_element_get_static_pad(dec, "src");
  gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM, on_caps, NULL, NULL);
  gst_object_unref(pad);
  if (measure) {
    pad = gst_element_get_static_pad(sink, "sink");
    gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BUFFER, on_sink_buffer, NULL, NULL);
    gst_object_unref(pad);
    pad = gst_element_get_static_pad(dec, "sink");
    gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BUFFER, on_sink_buffer, GINT_TO_POINTER(1), NULL);
    gst_object_unref(pad);
  }
  GstBus *bus = gst_element_get_bus(video);
  gst_bus_add_watch(bus, on_bus, NULL);
  gst_object_unref(bus);
  return 0;
}

/* The status screen: black, with a line of text; NULL if textoverlay (the
 * pango plugin) isn't there */
static void build_status(void) {
  GstElement *src = gst_element_factory_make("videotestsrc", NULL);
  GstElement *filter = gst_element_factory_make("capsfilter", NULL);
  status_text = gst_element_factory_make("textoverlay", NULL);
  GstElement *conv = gst_element_factory_make("videoconvert", NULL);
  GstElement *sink = make_sink("status-sink");
  if (!src || !filter || !status_text || !conv || !sink) {
    fprintf(stderr, "no status screen (textoverlay needs gstreamer1.0-plugins-base's pango plugin)\n");
    status_text = NULL;
    return;
  }
  status_pipe = gst_pipeline_new("status");
  g_object_set(src, "pattern", 2 /* black */, "is-live", TRUE, NULL);
  /* one small picture a second, scaled up by the display: at 1280x720 twice a
   * second it took 6 % of an RK3399 core while waiting, for a line of text */
  GstCaps *caps = gst_caps_from_string("video/x-raw,width=960,height=540,framerate=1/1");
  g_object_set(filter, "caps", caps, NULL);
  gst_caps_unref(caps);
  g_object_set(status_text, "font-desc", "Sans 21", "valignment", 4 /* center */,
               "halignment", 1 /* center */, "wrap-mode", 0, NULL);
  gst_bin_add_many(GST_BIN(status_pipe), src, filter, status_text, conv, sink, NULL);
  gst_element_link_many(src, filter, status_text, conv, sink, NULL);
}

/* Only one of the two holds the display at a time; they change over only
 * when the stream starts or stops (the link repeats its status each try) */
static void show_status(const char *text) {
  static char *shown;
  static int streaming = -1;
  if (text && shown && !strcmp(text, shown)) return;
  g_free(shown);
  shown = g_strdup(text);
  printf("status: %s\n", text ? text : "streaming");
  fflush(stdout);
  if (text) {
    if (!status_pipe) { if (streaming != 0) gst_element_set_state(video, GST_STATE_NULL); streaming = 0; return; }
    g_object_set(status_text, "text", text, NULL);
    if (streaming != 0) {
      gst_element_set_state(video, GST_STATE_NULL);
      gst_element_set_state(status_pipe, GST_STATE_PLAYING);
    }
    streaming = 0;
  } else if (streaming != 1) {
    if (status_pipe) gst_element_set_state(status_pipe, GST_STATE_NULL);
    gst_element_set_state(video, GST_STATE_PLAYING);
    streaming = 1;
  }
}

/* ---- the SPS's picture buffer ---- */

typedef struct { const uint8_t *p; size_t n, bit; int err; } BitReader;

static unsigned get_bit(BitReader *r) {
  if (r->bit >= r->n * 8) { r->err = 1; return 0; }
  unsigned b = (r->p[r->bit / 8] >> (7 - r->bit % 8)) & 1;
  r->bit++;
  return b;
}
static unsigned get_bits(BitReader *r, int k) { unsigned v = 0; while (k--) v = v << 1 | get_bit(r); return v; }
static unsigned get_ue(BitReader *r) {
  int zeros = 0;
  while (!get_bit(r) && !r->err && zeros < 32) zeros++;
  return ((1u << zeros) - 1) + get_bits(r, zeros);
}
static int get_se(BitReader *r) { unsigned v = get_ue(r); return v & 1 ? (int) (v + 1) / 2 : -(int) (v / 2); }

static void skip_hrd(BitReader *r) {
  unsigned cpb = get_ue(r) + 1;
  get_bits(r, 8);   /* bit_rate_scale, cpb_size_scale */
  for (unsigned i = 0; i < cpb && !r->err; i++) { get_ue(r); get_ue(r); get_bit(r); }
  get_bits(r, 20);  /* four 5-bit lengths */
}

static void skip_scaling_list(BitReader *r, int size) {
  int last = 8, next = 8;
  for (int j = 0; j < size && !r->err; j++) {
    if (next) next = (last + get_se(r) + 256) % 256;
    last = next ? next : last;
  }
}

/* The bit position and length of max_dec_frame_buffering in an SPS's RBSP,
 * or -1 if the SPS has no bitstream restriction */
static long find_max_dec_frame_buffering(const uint8_t *rbsp, size_t n, unsigned *value, int *len) {
  BitReader r = { rbsp, n, 8, 0 };   /* after the NAL header */
  unsigned profile = get_bits(&r, 8);
  get_bits(&r, 16);                  /* constraint flags, level */
  get_ue(&r);                        /* seq_parameter_set_id */
  if (profile == 100 || profile == 110 || profile == 122 || profile == 244 || profile == 44 ||
      profile == 83 || profile == 86 || profile == 118 || profile == 128 || profile == 138 ||
      profile == 139 || profile == 134 || profile == 135) {
    unsigned chroma = get_ue(&r);
    if (chroma == 3) get_bit(&r);
    get_ue(&r); get_ue(&r); get_bit(&r);
    if (get_bit(&r))
      for (int i = 0; i < (chroma != 3 ? 8 : 12); i++)
        if (get_bit(&r)) skip_scaling_list(&r, i < 6 ? 16 : 64);
  }
  get_ue(&r);                        /* log2_max_frame_num_minus4 */
  unsigned poc_type = get_ue(&r);
  if (poc_type == 0) get_ue(&r);
  else if (poc_type == 1) {
    get_bit(&r); get_se(&r); get_se(&r);
    unsigned k = get_ue(&r);
    for (unsigned i = 0; i < k && !r.err; i++) get_se(&r);
  }
  get_ue(&r); get_bit(&r);           /* max_num_ref_frames, gaps */
  get_ue(&r); get_ue(&r);            /* width, height in macroblocks */
  if (!get_bit(&r)) get_bit(&r);     /* frame_mbs_only, mb_adaptive */
  get_bit(&r);                       /* direct_8x8_inference */
  if (get_bit(&r)) { get_ue(&r); get_ue(&r); get_ue(&r); get_ue(&r); }   /* cropping */
  if (!get_bit(&r)) return -1;       /* no VUI */
  if (get_bit(&r) && get_bits(&r, 8) == 255) get_bits(&r, 32);         /* aspect ratio */
  if (get_bit(&r)) get_bit(&r);      /* overscan */
  if (get_bit(&r)) { get_bits(&r, 4); if (get_bit(&r)) get_bits(&r, 24); }  /* video signal */
  if (get_bit(&r)) { get_ue(&r); get_ue(&r); }                          /* chroma location */
  if (get_bit(&r)) { get_bits(&r, 32); get_bits(&r, 32); get_bit(&r); } /* timing */
  int nal_hrd = get_bit(&r);
  if (nal_hrd) skip_hrd(&r);
  int vcl_hrd = get_bit(&r);
  if (vcl_hrd) skip_hrd(&r);
  if (nal_hrd || vcl_hrd) get_bit(&r);   /* low_delay_hrd */
  get_bit(&r);                       /* pic_struct_present */
  if (!get_bit(&r)) return -1;       /* no bitstream restriction */
  get_bit(&r);
  for (int i = 0; i < 5; i++) get_ue(&r);   /* ... max_num_reorder_frames */
  long at = (long) r.bit;
  *value = get_ue(&r);
  *len = (int) (r.bit - (size_t) at);
  return r.err ? -1 : at;
}

typedef struct { uint8_t *p; size_t bit; } BitWriter;
static void put_bit(BitWriter *w, unsigned b) {
  if (b) w->p[w->bit / 8] |= (uint8_t) (0x80 >> (w->bit % 8));
  w->bit++;
}
static void put_ue(BitWriter *w, unsigned v) {
  int k = 0;
  while ((v + 1) >> (k + 1)) k++;
  for (int i = 0; i < k; i++) put_bit(w, 0);
  for (int i = k; i >= 0; i--) put_bit(w, ((v + 1) >> i) & 1);
}

/* An SPS NAL (with its header, escaped) with max_dec_frame_buffering at
 * least 2: a new buffer (g_free), or NULL if it needs no change */
static uint8_t *sps_room_for_two(const uint8_t *nal, size_t n, size_t *out_n) {
  uint8_t *rbsp = g_malloc(n);
  size_t m = 0;
  for (size_t i = 0; i < n; i++) {
    if (i >= 2 && nal[i] == 3 && nal[i - 1] == 0 && nal[i - 2] == 0 && m >= 2 && rbsp[m - 1] == 0 && rbsp[m - 2] == 0)
      continue;                      /* emulation prevention byte */
    rbsp[m++] = nal[i];
  }
  unsigned value; int len;
  long at = find_max_dec_frame_buffering(rbsp, m, &value, &len);
  if (at < 0 || value >= 2) { g_free(rbsp); return NULL; }
  /* the end of the data: the stop bit */
  size_t end = m * 8;
  while (end > 0 && !((rbsp[(end - 1) / 8] >> (7 - (end - 1) % 8)) & 1)) end--;
  uint8_t *out = g_malloc0(m + 4);
  BitWriter w = { out, 0 };
  BitReader r = { rbsp, m, 0, 0 };
  while (r.bit < (size_t) at) put_bit(&w, get_bit(&r));
  put_ue(&w, 2);
  r.bit += (size_t) len;
  while (r.bit < end) put_bit(&w, get_bit(&r));   /* the rest, with the stop bit */
  size_t rn = (w.bit + 7) / 8;
  g_free(rbsp);
  /* escaped again */
  uint8_t *esc = g_malloc(rn * 3 / 2 + 4);
  size_t e = 0; int zeros = 0;
  for (size_t i = 0; i < rn; i++) {
    if (zeros >= 2 && out[i] <= 3) { esc[e++] = 3; zeros = 0; }
    esc[e++] = out[i];
    zeros = out[i] == 0 ? zeros + 1 : 0;
  }
  g_free(out);
  *out_n = e;
  return esc;
}

/* An access unit with its SPS changed, or NULL if it has none to change.
 * The SPS comes first (after an AUD or SEI at most), before any slice: only
 * the NAL units up to the first slice are looked at, so the frames between
 * sync frames cost a few bytes' look, not a scan. */
static const uint8_t *next_start(const uint8_t *p, const uint8_t *end) {
  static const uint8_t sc[] = { 0, 0, 1 };
  const uint8_t *q = memmem(p, (size_t) (end - p), sc, sizeof(sc));
  return q ? q : end;
}

static GstBuffer *fix_access_unit(const uint8_t *au, size_t n) {
  static int told;
  const uint8_t *end = au + n, *p = next_start(au, end), *sps = NULL, *sps_end = NULL;
  while (p + 3 < end) {
    const uint8_t *nal = p + 3;
    int type = nal[0] & 0x1f;
    if (type >= 1 && type <= 5) return NULL;          /* a slice: no SPS before it */
    const uint8_t *next = next_start(nal, end);
    if (type == 7) {
      sps = nal;
      sps_end = next;
      if (sps_end < end && sps_end[-1] == 0) sps_end--;   /* a 4-byte start code's leading zero */
      break;
    }
    p = next;
  }
  if (!sps) return NULL;
  size_t fixed_n;
  uint8_t *fixed = sps_room_for_two(sps, (size_t) (sps_end - sps), &fixed_n);
  if (!fixed) return NULL;
  if (!told) { fprintf(stderr, "stream: SPS picture buffer 1 -> 2 frames, for immediate output\n"); told = 1; }
  size_t before = (size_t) (sps - au), after = (size_t) (end - sps_end);
  GstBuffer *b = gst_buffer_new_allocate(NULL, before + fixed_n + after, NULL);
  gst_buffer_fill(b, 0, au, before);
  gst_buffer_fill(b, before, fixed, fixed_n);
  gst_buffer_fill(b, before + fixed_n, sps_end, after);
  g_free(fixed);
  return b;
}

/* ---- the link's callbacks ---- */

static void on_status(const char *text, void *data) {
  (void) data;
  show_status(text);
}

static void on_stream_started(void *data) {
  (void) data;
  discont = 1;
}

static void on_access_unit(const uint8_t *au, size_t n, void *data) {
  (void) data;
  GstBuffer *b = fix_access_unit(au, n);
  if (!b) b = gst_buffer_new_memdup(au, n);
  if (discont) { GST_BUFFER_FLAG_SET(b, GST_BUFFER_FLAG_DISCONT); discont = 0; }
  frames_in++;
  gst_app_src_push_buffer(GST_APP_SRC(appsrc), b);
}

static void on_control_up(void *data) {
  (void) data;
  screen_sent = 0;
  GstElement *sink = gst_bin_get_by_name(GST_BIN(video), "sink");
  report_screen(sink);
  gst_object_unref(sink);
}

/* ---- input ---- */
static struct libinput *li;
static int input_devices;   /* devices that appeared; none means no access to /dev/input */
static double px = 0.5, py = 0.5;     /* the pointer, 0..1 over the desktop */
static int touch_slot = -1;           /* the finger that points, or -1 */

static int open_restricted(const char *path, int flags, void *data) {
  (void) data;
  int fd = open(path, flags | O_CLOEXEC);
  return fd < 0 ? -errno : fd;
}
static void close_restricted(int fd, void *data) { (void) data; close(fd); }
static const struct libinput_interface li_iface = { open_restricted, close_restricted };

static void send_pointer(void) {
  px = px < 0 ? 0 : px > 1 ? 1 : px;
  py = py < 0 ? 0 : py > 1 ? 1 : py;
  stone_link_input(SI_MOTION, 0, (int32_t) (px * 65535 + 0.5), (int32_t) (py * 65535 + 0.5));
}

static void on_input_event(struct libinput_event *ev) {
  enum libinput_event_type t = libinput_event_get_type(ev);
  /* the desktop isn't running on the phone: a click or key starts it */
  if (stone_link_stopped() && (t == LIBINPUT_EVENT_KEYBOARD_KEY || t == LIBINPUT_EVENT_POINTER_BUTTON ||
                               t == LIBINPUT_EVENT_TOUCH_DOWN)) {
    stone_link_knock();
    return;
  }
  switch (t) {
  case LIBINPUT_EVENT_KEYBOARD_KEY: {
    struct libinput_event_keyboard *k = libinput_event_get_keyboard_event(ev);
    stone_link_input(SI_KEY, libinput_event_keyboard_get_key_state(k) == LIBINPUT_KEY_STATE_PRESSED,
                     (int32_t) libinput_event_keyboard_get_key(k), 0);
    break;
  }
  case LIBINPUT_EVENT_POINTER_MOTION: {
    struct libinput_event_pointer *p = libinput_event_get_pointer_event(ev);
    px += libinput_event_pointer_get_dx(p) / frame_w;
    py += libinput_event_pointer_get_dy(p) / frame_h;
    send_pointer();
    break;
  }
  case LIBINPUT_EVENT_POINTER_MOTION_ABSOLUTE: {
    struct libinput_event_pointer *p = libinput_event_get_pointer_event(ev);
    px = libinput_event_pointer_get_absolute_x_transformed(p, 65535) / 65535.0;
    py = libinput_event_pointer_get_absolute_y_transformed(p, 65535) / 65535.0;
    send_pointer();
    break;
  }
  case LIBINPUT_EVENT_TOUCH_DOWN:
  case LIBINPUT_EVENT_TOUCH_MOTION: {
    struct libinput_event_touch *tc = libinput_event_get_touch_event(ev);
    int slot = libinput_event_touch_get_seat_slot(tc);
    if (t == LIBINPUT_EVENT_TOUCH_DOWN && touch_slot < 0) touch_slot = slot;
    if (slot != touch_slot) break;
    double tx = libinput_event_touch_get_x_transformed(tc, 65535) / 65535.0;
    double ty = libinput_event_touch_get_y_transformed(tc, 65535) / 65535.0;
    if (disp_w > 0 && disp_h > 0) {
      /* the picture, scaled to fit and centred */
      double sc = MIN((double) disp_w / frame_w, (double) disp_h / frame_h);
      double cw = frame_w * sc / disp_w, ch = frame_h * sc / disp_h;
      tx = (tx - (1 - cw) / 2) / cw;
      ty = (ty - (1 - ch) / 2) / ch;
    }
    px = tx; py = ty;
    send_pointer();
    if (t == LIBINPUT_EVENT_TOUCH_DOWN) stone_link_input(SI_BUTTON, 1, BTN_LEFT, 0);
    break;
  }
  case LIBINPUT_EVENT_TOUCH_UP:
  case LIBINPUT_EVENT_TOUCH_CANCEL: {
    struct libinput_event_touch *tc = libinput_event_get_touch_event(ev);
    if (t == LIBINPUT_EVENT_TOUCH_UP && libinput_event_touch_get_seat_slot(tc) != touch_slot) break;
    if (touch_slot >= 0) stone_link_input(SI_BUTTON, 0, BTN_LEFT, 0);
    touch_slot = -1;
    break;
  }
  case LIBINPUT_EVENT_POINTER_BUTTON: {
    struct libinput_event_pointer *p = libinput_event_get_pointer_event(ev);
    stone_link_input(SI_BUTTON, libinput_event_pointer_get_button_state(p) == LIBINPUT_BUTTON_STATE_PRESSED,
                     (int32_t) libinput_event_pointer_get_button(p), 0);
    break;
  }
  case LIBINPUT_EVENT_POINTER_SCROLL_WHEEL:
  case LIBINPUT_EVENT_POINTER_SCROLL_FINGER:
  case LIBINPUT_EVENT_POINTER_SCROLL_CONTINUOUS: {
    struct libinput_event_pointer *p = libinput_event_get_pointer_event(ev);
    double dx = 0, dy = 0;
    int src = t == LIBINPUT_EVENT_POINTER_SCROLL_WHEEL ? SI_SCROLL_WHEEL
            : t == LIBINPUT_EVENT_POINTER_SCROLL_FINGER ? SI_SCROLL_FINGER : SI_SCROLL_CONTINUOUS;
    for (int axis = 0; axis < 2; axis++) {
      enum libinput_pointer_axis a = axis ? LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL : LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL;
      if (!libinput_event_pointer_has_axis(p, a)) continue;
      /* wheels in clicks (120ths), the rest in surface units (10 a step, as stone-view) */
      double v = t == LIBINPUT_EVENT_POINTER_SCROLL_WHEEL ? libinput_event_pointer_get_scroll_value_v120(p, a) / 120.0
                                                          : libinput_event_pointer_get_scroll_value(p, a) / 10.0;
      if (axis) dx = v; else dy = v;
    }
    if (dx != 0 || dy != 0) stone_link_input(SI_SCROLL, src, (int32_t) (dx * 1000), (int32_t) (dy * 1000));
    break;
  }
  default:
    break;
  }
}

static gboolean on_libinput(gint fd, GIOCondition cond, gpointer data) {
  (void) fd; (void) cond; (void) data;
  libinput_dispatch(li);
  struct libinput_event *ev;
  while ((ev = libinput_get_event(li))) {
    if (libinput_event_get_type(ev) == LIBINPUT_EVENT_DEVICE_ADDED) {
      input_devices++;
      printf("input: %s\n", libinput_device_get_name(libinput_event_get_device(ev)));
    } else if (stone_link_control_up() || stone_link_stopped()) on_input_event(ev);
    libinput_event_destroy(ev);
  }
  return G_SOURCE_CONTINUE;
}

static gboolean check_input(gpointer data) {
  (void) data;
  if (!input_devices)
    fprintf(stderr, "input: no keyboard or mouse could be opened (run as root, or in the input group)\n");
  return G_SOURCE_REMOVE;
}

static int start_input(void) {
  struct udev *udev = udev_new();
  li = libinput_udev_create_context(&li_iface, NULL, udev);
  if (!li || libinput_udev_assign_seat(li, "seat0") < 0) {
    fprintf(stderr, "input: libinput on seat0 failed (access to /dev/input?)\n");
    return -1;
  }
  g_unix_fd_add(libinput_get_fd(li), G_IO_IN, on_libinput, NULL);
  on_libinput(0, 0, NULL);
  g_timeout_add_seconds(3, check_input, NULL);
  return 0;
}

static gboolean on_signal(gpointer data) {
  (void) data;
  g_main_loop_quit(loop);
  return G_SOURCE_REMOVE;
}

int main(int argc, char **argv) {
  int input = 1, audio = 1, mic = 1, audio_ms = 30;
  gst_init(&argc, &argv);
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-H") && i + 1 < argc) host = argv[++i];
    else if (!strcmp(argv[i], "-A")) audio = 0;
    else if (!strcmp(argv[i], "-M")) mic = 0;
    else if (!strcmp(argv[i], "-n")) input = 0;
    else if (!strcmp(argv[i], "-a") && i + 1 < argc) audio_ms = atoi(argv[++i]);
    else if (!strcmp(argv[i], "-m")) measure = 1;
    else { fprintf(stderr, "usage: %s [-H HOST] [-A] [-M] [-n] [-a MS] [-m]\n", argv[0]); return 2; }
  }
  setvbuf(stdout, NULL, _IOLBF, 0);
  const char *s = getenv("STONE_DOCK_SINK");
  if (s && *s) sink_name = s;

  if (build_video()) return 1;
  build_status();
  loop = g_main_loop_new(NULL, FALSE);
  g_unix_signal_add(SIGINT, on_signal, NULL);
  g_unix_signal_add(SIGTERM, on_signal, NULL);
  if (!strcmp(sink_name, "kmssink")) console_take();
  if (input) start_input();

  StoneLinkCallbacks cbs = {
    .status = on_status, .stream_started = on_stream_started, .access_unit = on_access_unit,
    .control_up = on_control_up,
  };
  StoneLinkOptions lo = {
    .flags = (input ? STONE_LINK_INPUT : 0) | (audio ? STONE_LINK_AUDIO : 0) | (audio && mic ? STONE_LINK_MIC : 0),
    .audio_target_ms = audio_ms,
  };
  stone_link_start(host, &lo, &cbs, NULL);
  if (measure) g_timeout_add_seconds(5, print_stats, NULL);
  g_main_loop_run(loop);

  gst_element_set_state(video, GST_STATE_NULL);
  if (status_pipe) gst_element_set_state(status_pipe, GST_STATE_NULL);
  console_give_back();
  return 0;
}
