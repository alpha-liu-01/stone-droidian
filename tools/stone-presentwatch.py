#!/usr/bin/env python3
# stone-presentwatch.py SECONDS: count Present CompleteNotify modes (copy, flip, skip, suboptimal copy) on
# every top-level window of $DISPLAY for SECONDS. Read only. libxcb + libxcb-present through ctypes.
import ctypes, sys, time, collections
secs = float(sys.argv[1]) if len(sys.argv) > 1 else 10
xcb = ctypes.CDLL("libxcb.so.1"); xp = ctypes.CDLL("libxcb-present.so.0"); libc = ctypes.CDLL("libc.so.6")
vp = ctypes.c_void_p; u32 = ctypes.c_uint32
class Cookie(ctypes.Structure): _fields_ = [("sequence", ctypes.c_uint)]
class Iter(ctypes.Structure): _fields_ = [("data", vp), ("rem", ctypes.c_int), ("index", ctypes.c_int)]
xcb.xcb_connect.restype = vp; xcb.xcb_connect.argtypes = [ctypes.c_char_p, vp]
xcb.xcb_get_setup.restype = vp; xcb.xcb_get_setup.argtypes = [vp]
xcb.xcb_setup_roots_iterator.restype = Iter; xcb.xcb_setup_roots_iterator.argtypes = [vp]
xcb.xcb_query_tree.restype = Cookie; xcb.xcb_query_tree.argtypes = [vp, u32]
xcb.xcb_query_tree_reply.restype = vp; xcb.xcb_query_tree_reply.argtypes = [vp, Cookie, vp]
xcb.xcb_query_tree_children.restype = ctypes.POINTER(u32); xcb.xcb_query_tree_children.argtypes = [vp]
xcb.xcb_query_tree_children_length.argtypes = [vp]
xcb.xcb_generate_id.restype = u32; xcb.xcb_generate_id.argtypes = [vp]
xcb.xcb_get_extension_data.restype = vp; xcb.xcb_get_extension_data.argtypes = [vp, vp]
xcb.xcb_poll_for_event.restype = vp; xcb.xcb_poll_for_event.argtypes = [vp]
xcb.xcb_flush.argtypes = [vp]
xp.xcb_present_select_input.restype = Cookie; xp.xcb_present_select_input.argtypes = [vp, u32, u32, u32]
libc.free.argtypes = [vp]
c = xcb.xcb_connect(None, None)
root = ctypes.cast(xcb.xcb_setup_roots_iterator(xcb.xcb_get_setup(c)).data, ctypes.POINTER(u32))[0]
ext = xcb.xcb_get_extension_data(c, ctypes.addressof(ctypes.c_char.in_dll(xp, "xcb_present_id")))
present_op = ctypes.cast(ext, ctypes.POINTER(ctypes.c_uint8))[9]
watched = set()
def scan():
    r = xcb.xcb_query_tree_reply(c, xcb.xcb_query_tree(c, root), None)
    if not r: return
    ch = xcb.xcb_query_tree_children(r)
    for i in range(xcb.xcb_query_tree_children_length(r)):
        w = ch[i]
        if w not in watched:
            watched.add(w); xp.xcb_present_select_input(c, xcb.xcb_generate_id(c), w, 2)  # CompleteNotify
    libc.free(r); xcb.xcb_flush(c)
names = {0: "copy", 1: "flip", 2: "skip", 3: "suboptimal copy"}
counts = collections.Counter(); per_win = collections.Counter()
t0 = last = time.time()
scan()
while time.time() - t0 < secs:
    e = xcb.xcb_poll_for_event(c)
    if not e:
        if time.time() - last > 0.5: scan(); last = time.time()
        time.sleep(0.002); continue
    b = ctypes.string_at(e, 32)
    if b[0] & 0x7f == 35 and b[1] == present_op and int.from_bytes(b[8:10], "little") == 1:
        mode = b[11]; win = int.from_bytes(b[16:20], "little")
        counts[names.get(mode, mode)] += 1; per_win[hex(win)] += 1
    libc.free(e)
print("Present completions:", dict(counts), "windows:", dict(per_win))
