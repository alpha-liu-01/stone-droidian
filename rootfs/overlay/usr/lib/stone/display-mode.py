#!/usr/bin/python3 -I
"""Read or switch the panel's display mode (refresh rate) on stone.

phoc's hwcomposer backend (through libhwc2 and the hwc2 compat layer) only
ever reads the composer's active config; it has no call to list or set
configs, so the panel stays in whatever mode the composer started with
(config #0, 120 Hz). Qualcomm's composer also serves
vendor.display.config@2.0::IDisplayConfig on hwbinder, which Android's
display tools use to switch the active config from outside the composer
client. Its 2.0 interface is generic:

  registerClient(string name, IDisplayConfigCallback cb)
      generates (int32 error, uint64 handle)                    # code 1
  perform(uint64 handle, uint32 op, vec<uint8> in, vec<handle> h)
      generates (int32 error, vec<uint8> out, vec<handle> h)    # code 2

with the ops and packed structs of display-commonsys
services/config/src/opcode_types.h and config_defs.h.

  display-mode.py list            configs: index, refresh rate, resolution
  display-mode.py get             active config index and refresh rate
  display-mode.py set HZ|#INDEX   switch (e.g. "set 60", "set 120", "set #1")

From stone-ut (docs/roadmap-05-hardware.md item 24). On Droidian the binder
calls go through libgbinder by ctypes: python3-gbinder 1.1.2's buffer calls
(append_hidl_vec and the like) cast the Python object itself to void*, so
they send the object's memory instead of its bytes, and the composer
answered EINVAL.
"""
import ctypes
import struct
import sys

IFACE = "vendor.display.config@2.0::IDisplayConfig"
CB_IFACE = "vendor.display.config@2.0::IDisplayConfigCallback"
FQNAME = IFACE + "/default"
TX_REGISTER_CLIENT, TX_PERFORM = 1, 2
OP_GET_CONFIG_COUNT, OP_GET_ACTIVE_CONFIG, OP_SET_ACTIVE_CONFIG = 3, 4, 5
OP_GET_DISPLAY_ATTRIBUTES = 6
OP_REFRESH_SCREEN = 10
DPY_PRIMARY = 1                       # DisplayType::kPrimary

gb = ctypes.CDLL("libgbinder.so.1")
P = ctypes.c_void_p


def _fn(name, res, *args):
    f = getattr(gb, name)
    f.restype = res
    f.argtypes = list(args)
    return f


# GBinderWriter is gconstpointer d[4] and GBinderReader d[6], filled in by
# the library on the caller's stack; leave room to spare.
class _Opaque(ctypes.Structure):
    _fields_ = [("d", P * 16)]


TRANSACT = ctypes.CFUNCTYPE(P, P, P, ctypes.c_uint, ctypes.c_uint,
                            ctypes.POINTER(ctypes.c_int), P)
sm_new = _fn("gbinder_servicemanager_new", P, ctypes.c_char_p)
sm_get = _fn("gbinder_servicemanager_get_service_sync", P, P, ctypes.c_char_p,
             ctypes.POINTER(ctypes.c_int))
sm_local = _fn("gbinder_servicemanager_new_local_object", P, P, ctypes.c_char_p, TRANSACT, P)
client_new = _fn("gbinder_client_new", P, P, ctypes.c_char_p)
new_request = _fn("gbinder_client_new_request", P, P)
init_writer = _fn("gbinder_local_request_init_writer", None, P, ctypes.POINTER(_Opaque))
w_string = _fn("gbinder_writer_append_hidl_string", None, ctypes.POINTER(_Opaque), ctypes.c_char_p)
w_object = _fn("gbinder_writer_append_local_object", None, ctypes.POINTER(_Opaque), P)
w_int64 = _fn("gbinder_writer_append_int64", None, ctypes.POINTER(_Opaque), ctypes.c_uint64)
w_int32 = _fn("gbinder_writer_append_int32", None, ctypes.POINTER(_Opaque), ctypes.c_uint32)
w_vec = _fn("gbinder_writer_append_hidl_vec", None, ctypes.POINTER(_Opaque), P,
            ctypes.c_uint, ctypes.c_uint)
transact = _fn("gbinder_client_transact_sync_reply", P, P, ctypes.c_uint, P,
               ctypes.POINTER(ctypes.c_int))
init_reader = _fn("gbinder_remote_reply_init_reader", None, P, ctypes.POINTER(_Opaque))
r_int32 = _fn("gbinder_reader_read_int32", ctypes.c_bool, ctypes.POINTER(_Opaque),
              ctypes.POINTER(ctypes.c_int32))
r_uint64 = _fn("gbinder_reader_read_uint64", ctypes.c_bool, ctypes.POINTER(_Opaque),
               ctypes.POINTER(ctypes.c_uint64))
r_vec = _fn("gbinder_reader_read_hidl_vec", P, ctypes.POINTER(_Opaque),
            ctypes.POINTER(ctypes.c_size_t), ctypes.POINTER(ctypes.c_size_t))
reply_unref = _fn("gbinder_remote_reply_unref", None, P)
request_unref = _fn("gbinder_local_request_unref", None, P)


class DisplayConfig:
    def __init__(self, name="stone-display-mode"):
        self.sm = sm_new(b"/dev/hwbinder")
        status = ctypes.c_int(0)
        remote = sm_get(self.sm, FQNAME.encode(), ctypes.byref(status))
        if not remote:
            raise RuntimeError("%s not registered (status %d)" % (FQNAME, status.value))
        self.client = client_new(remote, IFACE.encode())
        # The composer links to the callback's death to drop this client when
        # the process exits; it also calls unlinkToDeath() on it unchecked if
        # registration fails, so never pass a null callback. It never calls
        # it here: answer nothing.
        self._handler = TRANSACT(lambda obj, req, code, flags, st, user: None)
        self.cb = sm_local(self.sm, CB_IFACE.encode(), self._handler, None)
        req = new_request(self.client)
        w = _Opaque()
        init_writer(req, ctypes.byref(w))
        w_string(ctypes.byref(w), name.encode())
        w_object(ctypes.byref(w), self.cb)
        r, reply = self._transact(TX_REGISTER_CLIENT, req)
        try:
            err = self._int32(r)
            handle = ctypes.c_uint64()
            if not r_uint64(ctypes.byref(r), ctypes.byref(handle)):
                raise RuntimeError("short binder reply")
            self.handle = handle.value
        finally:
            reply_unref(reply)
        if err:
            raise RuntimeError("registerClient error %d" % err)

    def _transact(self, code, req):
        status = ctypes.c_int(0)
        reply = transact(self.client, code, req, ctypes.byref(status))
        request_unref(req)
        if not reply:
            raise RuntimeError("transaction %d failed: %d" % (code, status.value))
        r = _Opaque()
        init_reader(reply, ctypes.byref(r))
        self._int32(r)                                  # HIDL status
        return r, reply

    @staticmethod
    def _int32(r):
        v = ctypes.c_int32()
        if not r_int32(ctypes.byref(r), ctypes.byref(v)):
            raise RuntimeError("short binder reply")
        return v.value

    def perform(self, op, data=b""):
        req = new_request(self.client)
        w = _Opaque()
        init_writer(req, ctypes.byref(w))
        w_int64(ctypes.byref(w), self.handle)
        w_int32(ctypes.byref(w), op)
        buf = ctypes.create_string_buffer(data, len(data)) if data else None
        w_vec(ctypes.byref(w), ctypes.cast(buf, P) if buf else None, len(data), 1)
        w_vec(ctypes.byref(w), None, 0, 16)             # vec<handle>, empty
        r, reply = self._transact(TX_PERFORM, req)
        try:
            err = self._int32(r)
            count, elemsize = ctypes.c_size_t(), ctypes.c_size_t()
            ptr = r_vec(ctypes.byref(r), ctypes.byref(count), ctypes.byref(elemsize))
            out = ctypes.string_at(ptr, count.value * elemsize.value) if ptr and count.value else b""
        finally:
            reply_unref(reply)
        return err, out

    def count(self):
        err, out = self.perform(OP_GET_CONFIG_COUNT, struct.pack("<i", DPY_PRIMARY))
        if err:
            raise RuntimeError("GetConfigCount error %d" % err)
        return struct.unpack_from("<I", out)[0]

    def active(self):
        err, out = self.perform(OP_GET_ACTIVE_CONFIG, struct.pack("<i", DPY_PRIMARY))
        if err:
            raise RuntimeError("GetActiveConfig error %d" % err)
        return struct.unpack_from("<I", out)[0]

    def attributes(self, index):
        # AttributesParams {uint32 config_index; DisplayType dpy}
        err, out = self.perform(OP_GET_DISPLAY_ATTRIBUTES, struct.pack("<Ii", index, DPY_PRIMARY))
        if err:
            raise RuntimeError("GetDisplayAttributes(%d) error %d" % (index, err))
        # Attributes {uint32 vsync_period(ns); uint32 x_res, y_res;
        #             float x_dpi, y_dpi; DisplayPortType panel_type; bool is_yuv}
        vsync, xres, yres, xdpi, ydpi = struct.unpack_from("<IIIff", out)
        return {"index": index, "hz": round(1e9 / vsync, 2) if vsync else 0,
                "vsync_ns": vsync, "size": "%dx%d" % (xres, yres)}

    def configs(self):
        return [self.attributes(i) for i in range(self.count())]

    def set_active(self, index):
        # ConfigParams {DisplayType dpy; uint32 config}
        err, _ = self.perform(OP_SET_ACTIVE_CONFIG, struct.pack("<iI", DPY_PRIMARY, index))
        if err:
            raise RuntimeError("SetActiveConfig(%d) error %d" % (index, err))
        # The composer applies the new config at its next commit, so the panel
        # switches at the next frame phoc draws. The refresh request asks the
        # composer's client for one; phoc does not act on it, so the caller
        # makes sure something redraws (the quick setting does).
        self.perform(OP_REFRESH_SCREEN)


def pick(configs, arg):
    if arg.startswith("#"):
        return int(arg[1:])
    hz = float(arg)
    best = min(configs, key=lambda c: abs(c["hz"] - hz))
    if abs(best["hz"] - hz) > 2:
        raise SystemExit("no %s Hz config; have %s" % (arg, sorted({c["hz"] for c in configs})))
    return best["index"]


def main():
    args = sys.argv[1:] or ["get"]
    dc = DisplayConfig()
    if args[0] == "list":
        act = dc.active()
        for c in dc.configs():
            print("%s#%d  %6.2f Hz  %s  vsync %d ns" % (
                "*" if c["index"] == act else " ", c["index"], c["hz"], c["size"], c["vsync_ns"]))
    elif args[0] == "get":
        act = dc.active()
        print("#%d %.2f Hz" % (act, dc.attributes(act)["hz"]))
    elif args[0] == "set" and len(args) == 2:
        index = pick(dc.configs(), args[1])
        dc.set_active(index)
        act = dc.active()
        print("#%d %.2f Hz" % (act, dc.attributes(act)["hz"]))
    else:
        raise SystemExit(__doc__)


if __name__ == "__main__":
    main()
