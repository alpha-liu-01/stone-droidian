#!/usr/bin/python3 -I
"""Set the modem's 5G mode through qcril's QtiRadio HAL (setNrConfig).

    nr-mode.py MODE SLOT [WAIT]
        MODE  nsa | combined | sa
        SLOT  slot1 | slot2 (IQtiRadio instance)
        WAIT  seconds to wait for the IQtiRadio service and its first answer
              (default 0)

With 5G standalone (SA) allowed, the modem keeps trying to register on SA
cells. Fizz rejects that (5GMM cause #27, "N1 mode not allowed") and each
attempt knocks IMS (VoLTE) off LTE. Android keeps such carriers on NSA with
this same call; nothing does that on Droidian. docs/roadmap-05-hardware.md
item 6.

The modem stores the mode itself (it survives reboots), so this writes it
only when the current value differs: query, set if needed, query again.
Use slot1 only: registering a callback on IQtiRadio/slot2 gets qcril's
second instance (vendor.qcrild2) killed by seccomp (SIGSYS).

Transaction codes are from the vendor's qtiradio@1.0/@2.5 HIDL proxies
(/vendor/lib64/vendor.qti.hardware.radio.qtiradio@*.so). The values pass
unchanged through qcril to the modem's QMI NAS "NR5G disable mode":
0 = disable nothing, 1 = disable SA, 2 = disable NSA.
"""
import os
import sys
import time

import gbinder
from gi.repository import GLib

PKG = "vendor.qti.hardware.radio.qtiradio"
MODES = {"combined": 0, "nsa": 1, "sa": 2}
NAMES = {v: k for k, v in MODES.items()}

SET_CALLBACK = 1           # @1.0 IQtiRadio (response, indication)
SET_NR_CONFIG = 20         # @2.5 IQtiRadio, oneway (serial, config)
QUERY_NR_CONFIG = 21       # @2.5 IQtiRadio, oneway (serial)
RESP_SET_NR_CONFIG = 17    # @2.5 IQtiRadioResponse (serial, error, status)
RESP_QUERY_NR_CONFIG = 18  # @2.5 IQtiRadioResponse (serial, error, config)

# Only the version we need plus 1.0: with the full 1.0-2.6 chain, qcril's
# cast to V2_5::IQtiRadioResponse failed and the 2.5 replies never came.
CHAIN_VERSIONS = ("2.5", "1.0")
REPLY_WAIT = 10            # s

replies = {}
serial = 0


def log(message):
    print(message, flush=True)


def on_response(req, code, flags):
    if code in (RESP_SET_NR_CONFIG, RESP_QUERY_NR_CONFIG):
        reader = req.init_reader()
        values = [reader.read_int32() for _ in range(3)]
        replies[values[0][1]] = (values[1][1], values[2][1])  # error, value
    return response_reply, 0


def on_indication(req, code, flags):
    return indication_reply, 0


def call(client, code, *args):
    """Oneway request; returns (error, value) from the response, or None."""
    global serial
    serial += 1
    req = client.new_request()
    req.append_int32(serial)
    for arg in args:
        req.append_int32(arg)
    client.transact_sync_oneway(code, req)
    deadline = time.monotonic() + REPLY_WAIT
    context = GLib.MainContext.default()
    while serial not in replies and time.monotonic() < deadline:
        if not context.iteration(False):
            time.sleep(0.05)
    return replies.pop(serial, None)


def query(client):
    reply = call(client, QUERY_NR_CONFIG)
    return reply[1] if reply and reply[0] == 0 else None


def main():
    if len(sys.argv) < 3 or sys.argv[1] not in MODES:
        log(__doc__.split("\n\n")[1])
        return 2
    want, slot = MODES[sys.argv[1]], sys.argv[2]
    wait = int(sys.argv[3]) if len(sys.argv) > 3 else 0

    deadline = time.monotonic() + wait
    while True:
        remote, _ = sm.get_service_sync("%s@2.6::IQtiRadio/%s" % (PKG, slot))
        if remote or time.monotonic() >= deadline:
            break
        time.sleep(2)
    if not remote:
        log("%s: no IQtiRadio service" % slot)
        return 1

    client10 = gbinder.Client(remote, "%s@1.0::IQtiRadio" % PKG)
    client25 = gbinder.Client(remote, "%s@2.5::IQtiRadio" % PKG)
    req = client10.new_request()
    req.append_local_object(response)
    req.append_local_object(indication)
    _, status = client10.transact_sync_reply(SET_CALLBACK, req)
    if status:
        log("%s: setCallback failed (%s)" % (slot, status))
        return 1

    # Early in a boot qcril can take the callback but not answer the query yet
    # (seen once: "no answer" a second after ofono started). Ask again until WAIT.
    current = query(client25)
    while current is None and time.monotonic() < deadline:
        time.sleep(2)
        current = query(client25)
    if current is None:
        log("%s: no answer to queryNrConfig" % slot)
        return 1
    if current == want:
        log("%s: 5G mode already %s" % (slot, NAMES.get(current, current)))
        return 0
    reply = call(client25, SET_NR_CONFIG, want)
    now = query(client25)
    log("%s: 5G mode %s -> %s (setNrConfig reply %s)" % (
        slot, NAMES.get(current, current), NAMES.get(now, now), reply))
    return 0 if now == want else 1


sm = gbinder.ServiceManager("/dev/hwbinder")
response = sm.new_local_object(
    ["%s@%s::IQtiRadioResponse" % (PKG, v) for v in CHAIN_VERSIONS], on_response)
indication = sm.new_local_object(
    ["%s@%s::IQtiRadioIndication" % (PKG, v) for v in CHAIN_VERSIONS], on_indication)
response_reply = response.new_reply()
indication_reply = indication.new_reply()

# os._exit: the binding's teardown at interpreter exit aborts
# ("unaligned tcache chunk detected").
os._exit(main())
