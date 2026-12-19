"""The external desktop's settings (docs/desktop-convergence.md, route C).

Shared by the stone-desktop helper and the settings window:
  - the settings file, ${XDG_CONFIG_HOME:-~/.config}/stone/desktop (KEY=VALUE
    lines; the quick setting writes mode= in it too);
  - the modes the phone's hardware H.264 encoder takes;
  - the monitor scales mutter takes for a mode (meta-monitor.c, ported with
    its 32-bit float arithmetic, so the values match);
  - the receiver's screen, as pocketdesk-view reports it through stone-input.

  stonedesktop.py shell-vars     the settings as shell variables, for eval
  stonedesktop.py monitors-xml   the nested monitor's monitors.xml (its scale)
  stonedesktop.py scales WxH     the scales mutter takes at that size
"""
import math
import os
import struct
import sys

CONFIG_HOME = os.environ.get('XDG_CONFIG_HOME') or os.path.expanduser('~/.config')
CACHE_HOME = os.environ.get('XDG_CACHE_HOME') or os.path.expanduser('~/.cache')
CONF = os.path.join(CONFIG_HOME, 'stone', 'desktop')
RECEIVER = os.path.join(CACHE_HOME, 'stone', 'receiver')

DEFAULTS = {
    'mode': 'smooth',
    'listen': '10.15.19.82',
    'bitrate': '40000000',
    'audio': 'pc',
    'scale': '1',
    'im': 'auto',
    # start when a receiver asks (pocketdesk-view knocks on TCP 5601)
    'autostart': 'yes',
    # stop after this many minutes without a receiver (0: never)
    'autostop': '15',
    # the phone's screen goes off (and locks, as the phone is set to) when a
    # receiver arrives; 'on' leaves it alone
    'phone_screen': 'off',
}

AUTOSTOP_CHOICES = (5, 15, 30, 60, 0)

# The phone's video core (Venus; Snapdragon 4 Gen 1) encodes at most 489,600 macroblocks
# a second, shared with any decoding: 1360x768 at 120 Hz and 1920x1080 at
# 60 Hz each fill it.
MACROBLOCKS_PER_SECOND = 489600
# smooth and sharp take all of the video hardware's 489,600 macroblocks a
# second for the stream; video takes half, leaving the other half for
# Chromium's hardware decoder (chromium-stone): up to 1080p30 or 720p60
PRESETS = {
    'smooth': (1360, 768, 120),
    'video': (1360, 768, 60),
    'sharp': (1920, 1080, 60),
}
MIN_W, MIN_H = 800, 480
MAX_W, MAX_H = 3840, 2160
MAX_RATE = 120


# ---- the settings file ----

def read(path=CONF):
    """The settings, defaults filled in."""
    s = dict(DEFAULTS)
    try:
        with open(path) as f:
            for line in f:
                k, sep, v = line.rstrip('\n').partition('=')
                if sep and k in DEFAULTS:
                    s[k] = v
    except FileNotFoundError:
        pass
    return s


def write(changes, path=CONF):
    """Set some keys, keeping the file's other lines."""
    lines = []
    try:
        with open(path) as f:
            lines = [l.rstrip('\n') for l in f]
    except FileNotFoundError:
        pass
    out = [l for l in lines if l and l.partition('=')[0] not in changes]
    out += ['%s=%s' % (k, v) for k, v in changes.items()]
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = path + '.new'
    with open(tmp, 'w') as f:
        f.write('\n'.join(out) + '\n')
    os.replace(tmp, path)


# ---- modes ----

def macroblocks(w, h):
    return ((w + 15) // 16) * ((h + 15) // 16)


def max_rate(w, h):
    """The highest whole frame rate the encoder takes at w x h."""
    return min(MAX_RATE, MACROBLOCKS_PER_SECOND // macroblocks(w, h))


def parse_mode(mode):
    """(w, h, rate) for smooth, video, sharp or WxH[@RATE]; None if it isn't one.
    The size is clamped and made even, the rate capped at what the encoder
    takes at that size."""
    if mode in PRESETS:
        return PRESETS[mode]
    size, _, rate = mode.partition('@')
    w, x, h = size.partition('x')
    try:
        w, h = int(w), int(h)
        rate = int(float(rate)) if rate else MAX_RATE
    except ValueError:
        return None
    if not x:
        return None
    w = max(MIN_W, min(MAX_W, w)) & ~1
    h = max(MIN_H, min(MAX_H, h)) & ~1
    return w, h, max(1, min(rate, max_rate(w, h)))


def mode_name(w, h, rate):
    for name, preset in PRESETS.items():
        if preset == (w, h, rate):
            return name
    return '%dx%d@%d' % (w, h, rate)


def fit(rw, rh, rate):
    """The largest size with the receiver's shape that the encoder takes at
    this rate, no larger than the receiver; multiples of 8."""
    k = math.sqrt(MACROBLOCKS_PER_SECOND / rate / macroblocks(rw, rh))
    k = min(k, 1.0, MAX_W / rw, MAX_H / rh)
    while k > 0:
        w = int(rw * k) // 8 * 8
        h = int(rh * k) // 8 * 8
        if w >= MIN_W and h >= MIN_H and macroblocks(w, h) * rate <= MACROBLOCKS_PER_SECOND:
            return w, h, rate
        k -= 0.005
    return None


# ---- scales, as mutter 48 computes them (src/backends/meta-monitor.c) ----

def _f(x):
    """Round to a 32-bit float, as mutter's float arithmetic does."""
    return struct.unpack('f', struct.pack('f', x))[0]


_MIN_SCALE, _MAX_SCALE = 1.0, 4.0
_PER_INTEGER = 4
_STEP = 1.0 / _PER_INTEGER
_MIN_AREA = 800 * 480


def _valid_for_size(w, h, scale):
    if scale < _MIN_SCALE or scale > _MAX_SCALE:
        return False
    return math.floor(_f(w / scale)) * math.floor(_f(h / scale)) >= _MIN_AREA


def _closest(w, h, scale, threshold):
    """meta_get_closest_monitor_scale_factor_for_resolution()"""
    w, h = _f(w), _f(h)
    if math.fmod(w, scale) == 0.0 and math.fmod(h, scale) == 0.0:
        return scale
    best = 0.0
    base = math.floor(_f(w / scale))
    hi, lo = _f(scale + threshold), _f(scale - threshold)
    i = 0
    found = False
    while not found:
        for offset in (-i, i):
            scaled_w = _f(base + offset)
            if scaled_w <= 0:
                return best
            current = _f(w / scaled_w)
            scaled_h = _f(h / current)
            if current >= hi or current <= lo or current < _MIN_SCALE or current > _MAX_SCALE:
                return best
            if math.floor(scaled_h) == scaled_h:
                found = True
                if abs(_f(current - scale)) < abs(_f(best - scale)):
                    best = current
        i += 1
    return best


def scales(w, h):
    """meta_monitor_calculate_supported_scales(), fractional scales allowed
    (the nested monitor's logical layout)."""
    out = []
    for i in range(int(_MIN_SCALE), int(math.ceil(_MAX_SCALE)) + 1):
        bound = _STEP if i in (int(_MIN_SCALE), int(math.ceil(_MAX_SCALE))) else _STEP / 2.0
        for j in range(_PER_INTEGER):
            v = i + j * _STEP
            if not _valid_for_size(w, h, v):
                continue
            s = _closest(w, h, v, bound)
            if s > 0.0:
                out.append(s)
    return out or [1.0]


def snap_scale(w, h, want):
    """The scale mutter takes at w x h nearest to the one asked for."""
    try:
        want = float(want)
    except ValueError:
        want = 1.0
    return min(scales(w, h), key=lambda s: (abs(s - want), s))


def scale_text(s):
    return '%.9g' % s


# ---- the receiver ----

def receiver():
    """(w, h, rate) of the receiver's screen as last reported, or None."""
    try:
        with open(RECEIVER) as f:
            size, _, rate = f.read().strip().partition('@')
            w, _, h = size.partition('x')
            return int(w), int(h), int(rate or 60)
    except (FileNotFoundError, ValueError):
        return None


# ---- what the helper needs ----

def current():
    s = read()
    m = parse_mode(s['mode']) or PRESETS['smooth']
    w, h, rate = m
    return s, w, h, rate, snap_scale(w, h, s['scale'])


def _quote(v):
    return "'" + str(v).replace("'", "'\\''") + "'"


def monitors_xml(w, h, rate, scale):
    # The nested monitor (FuriLabs' wayland-nested backend): its connector is
    # named after the mode when MUTTER_WAYLAND_NESTED_DISPLAY_RESOLUTION is set.
    return '''<monitors version="2">
  <configuration>
    <layoutmode>logical</layoutmode>
    <logicalmonitor>
      <x>0</x>
      <y>0</y>
      <scale>%s</scale>
      <primary>yes</primary>
      <monitor>
        <monitorspec>
          <connector>WLNEST-%dx%d</connector>
          <vendor>FuriLabs</vendor>
          <product>Convergence</product>
          <serial>0xFURILABS</serial>
        </monitorspec>
        <mode>
          <width>%d</width>
          <height>%d</height>
          <rate>%d</rate>
        </mode>
      </monitor>
    </logicalmonitor>
  </configuration>
</monitors>
''' % (scale_text(scale), w, h, w, h, rate)


def main(argv):
    if len(argv) >= 2 and argv[1] == 'shell-vars':
        s, w, h, rate, scale = current()
        # vfree: what the stream leaves of the video hardware, for decoding
        vfree = max(0, MACROBLOCKS_PER_SECOND - macroblocks(w, h) * rate)
        try:
            autostop = max(0, int(s['autostop']))
        except ValueError:
            autostop = int(DEFAULTS['autostop'])
        print('w=%d h=%d rate=%d scale=%s mode=%s listen=%s bitrate=%s audio=%s im=%s vfree=%d '
              'autostart=%s autostop=%d phone_screen=%s' % (
                  w, h, rate, scale_text(scale), _quote(mode_name(w, h, rate)), _quote(s['listen']),
                  _quote(s['bitrate']), _quote(s['audio']), _quote(s['im']), vfree,
                  _quote(s['autostart']), autostop, _quote(s['phone_screen'])))
        return 0
    if len(argv) >= 2 and argv[1] == 'monitors-xml':
        s, w, h, rate, scale = current()
        sys.stdout.write(monitors_xml(w, h, rate, scale))
        return 0
    if len(argv) >= 3 and argv[1] == 'scales':
        m = parse_mode(argv[2])
        if not m:
            return 2
        print(' '.join(scale_text(x) for x in scales(m[0], m[1])))
        return 0
    sys.stderr.write('usage: stonedesktop.py shell-vars|monitors-xml|scales WxH\n')
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv))
