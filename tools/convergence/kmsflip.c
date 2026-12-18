/* Page-flip rate on a KMS device (docs/desktop-convergence.md): how fast a sink
 * such as evdi + DisplayLink Manager takes new frames. Sets a mode, then flips
 * between two dumb buffers, waiting for each flip's completion event, for N
 * frames, and reports the flip-to-event times.
 *
 *   kmsflip CARD CONNECTOR_ID CRTC_ID WIDTH HEIGHT FRAMES CONTENT [FPS]
 *     CONTENT  full: every pixel changes each frame (worst case)
 *              small: a 256x256 square moves over a still picture (desktop-like)
 *              still: nothing changes after the first frame
 *     FPS      pace the flips to this rate, as a compositor would (default: as
 *              fast as the sink takes them)
 *
 * Build: gcc -O2 -I/usr/include/libdrm -o kmsflip kmsflip.c -ldrm
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

struct fb { uint32_t handle, pitch, id; uint64_t size; uint32_t *map; };

static int64_t now_ns(void) {
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static int make_fb(int fd, int w, int h, struct fb *b) {
  struct drm_mode_create_dumb c = { .width = w, .height = h, .bpp = 32 };
  if (drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &c)) return -1;
  b->handle = c.handle; b->pitch = c.pitch; b->size = c.size;
  if (drmModeAddFB(fd, w, h, 24, 32, b->pitch, b->handle, &b->id)) return -1;
  struct drm_mode_map_dumb m = { .handle = b->handle };
  if (drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &m)) return -1;
  b->map = mmap(0, b->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, m.offset);
  return b->map == MAP_FAILED ? -1 : 0;
}

static int pending;
static void on_flip(int fd, unsigned seq, unsigned s, unsigned us, void *data) {
  (void)fd; (void)seq; (void)s; (void)us; (void)data; pending = 0;
}

static int cmp(const void *a, const void *b) {
  int64_t x = *(const int64_t *)a, y = *(const int64_t *)b; return x < y ? -1 : x > y;
}

int main(int argc, char **argv) {
  if (argc < 8) { fprintf(stderr, "usage: %s CARD CONN CRTC W H FRAMES full|small|still\n", argv[0]); return 2; }
  int fd = open(argv[1], O_RDWR | O_CLOEXEC);
  if (fd < 0) { perror("open"); return 1; }
  uint32_t conn = atoi(argv[2]), crtc = atoi(argv[3]);
  int w = atoi(argv[4]), h = atoi(argv[5]), frames = atoi(argv[6]);
  const char *content = argv[7];
  int fps = argc > 8 ? atoi(argv[8]) : 0;
  int late = 0;

  drmModeConnector *c = drmModeGetConnector(fd, conn);
  drmModeModeInfo *mode = NULL;
  for (int i = 0; c && i < c->count_modes; i++)
    if (c->modes[i].hdisplay == w && c->modes[i].vdisplay == h) { mode = &c->modes[i]; break; }
  if (!mode) { fprintf(stderr, "no %dx%d mode\n", w, h); return 1; }

  struct fb fb[2];
  for (int i = 0; i < 2; i++) if (make_fb(fd, w, h, &fb[i])) { perror("fb"); return 1; }
  /* A still picture: gradient */
  for (int i = 0; i < 2; i++)
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++)
      fb[i].map[y * (fb[i].pitch / 4) + x] = ((x * 255 / w) << 16) | ((y * 255 / h) << 8) | 0x40;

  if (drmModeSetCrtc(fd, crtc, fb[0].id, 0, 0, &conn, 1, mode)) { perror("setcrtc"); return 1; }
  printf("mode %s %dx%d@%u set\n", mode->name, w, h, mode->vrefresh);
  usleep(500000);

  drmEventContext ev = { .version = 2, .page_flip_handler = on_flip };
  int64_t *dt = calloc(frames, sizeof(int64_t));
  int done = 0, busy = 0;
  int64_t start = now_ns();
  for (int f = 0; f < frames; f++) {
    struct fb *b = &fb[(f + 1) & 1];
    int stride = b->pitch / 4;
    if (!strcmp(content, "full")) {
      uint32_t v = (uint32_t)(f * 2654435761u);
      for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) b->map[y * stride + x] = v ^ (x * 7 + y * 13);
    } else if (!strcmp(content, "small")) {
      int x0 = (f * 8) % (w - 256), y0 = (f * 4) % (h - 256);
      int px0 = ((f - 2) * 8) % (w - 256), py0 = ((f - 2) * 4) % (h - 256);
      for (int y = 0; y < 256; y++) for (int x = 0; x < 256; x++) {  /* restore old, draw new */
        int ox = px0 + x, oy = py0 + y;
        if (f >= 2) b->map[oy * stride + ox] = ((ox * 255 / w) << 16) | ((oy * 255 / h) << 8) | 0x40;
      }
      for (int y = 0; y < 256; y++) for (int x = 0; x < 256; x++) b->map[(y0 + y) * stride + x0 + x] = 0xffffff ^ (f * 0x10101);
    }
    if (fps > 0) {  /* wait for this frame's slot */
      int64_t due = start + (int64_t)f * 1000000000LL / fps, t;
      if (now_ns() > due + 1000000000LL / fps) late++;
      while ((t = now_ns()) < due) { struct timespec sl = {0, due - t}; nanosleep(&sl, NULL); }
    }
    int64_t t0 = now_ns();
    while (drmModePageFlip(fd, crtc, b->id, DRM_MODE_PAGE_FLIP_EVENT, NULL)) {
      if (errno != EBUSY) { perror("pageflip"); goto out; }
      busy++; usleep(500);
    }
    pending = 1;
    while (pending) {
      struct pollfd p = { .fd = fd, .events = POLLIN };
      if (poll(&p, 1, 2000) <= 0) { fprintf(stderr, "flip timeout at frame %d\n", f); goto out; }
      drmHandleEvent(fd, &ev);
    }
    dt[done++] = now_ns() - t0;
  }
out:;
  int64_t total = now_ns() - start;
  if (done) {
    qsort(dt, done, sizeof(int64_t), cmp);
    printf("%s: %d frames in %.2f s = %.1f fps; flip->event ms: p50 %.1f p90 %.1f p99 %.1f max %.1f; EBUSY retries %d, late frames %d\n",
           content, done, total / 1e9, done / (total / 1e9), dt[done / 2] / 1e6, dt[done * 9 / 10] / 1e6,
           dt[done * 99 / 100] / 1e6, dt[done - 1] / 1e6, busy, late);
  }
  return 0;
}
