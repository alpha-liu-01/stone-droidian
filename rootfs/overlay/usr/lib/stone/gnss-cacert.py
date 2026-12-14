#!/usr/bin/python3 -I
"""Stand-in for Qualcomm's CA certificate service, for the GNSS assistance downloads.

docs/roadmap-release.md, item 21 (from giuliac-ut, the same maintainer's OnePlus Ace 5 port). xtra-daemon (Qualcomm's GNSS assistance agent) fetches
XTRA orbit data over HTTPS. Its network layer (libpal_net_if.so) checks the server's chain
against a root certificate it asks for from vendor.qti.hardware.cacert@1.0::IService/default
(HIDL, declared in the vendor manifest). On Android that service is the vendor's
CACertService.apk, a Java app, which cannot run without Android's framework. Without it the
download waits after the TLS handshake and never finishes.

This registers the same service on /dev/hwbinder and answers from Ubuntu's CA certificates
(/etc/ssl/certs/ca-certificates.crt), as the app does from Android's store:
- IService.getCertificates(vec<uint8> subject, IServiceCallback callback), transaction 1,
  oneway: subject is the DER encoding of the root certificate's subject name.
- IServiceCallback.onCertificatesReceived(vec<Certificate>), transaction 1, oneway:
  every certificate with exactly that subject, as
  struct Certificate { vec<uint8> encodedCert; string alias; } (DER; this order, at offsets 0
  and 16, and their buffers in this order too), alias "system:<old OpenSSL subject hash>.0" as
  in Android's store.
(Read from CACertService.apk's bytecode: CACertServiceImpl.getCertificatesFromDn, and
Certificate.readEmbeddedFromParcel for the layout; dexdump lists the fields by name, not in
their order.)

python3-gbinder cannot write nested HIDL buffers (a vector of structs holding a string and a
vector), so this uses libgbinder through ctypes.
"""
import ctypes
import hashlib
import ssl
import sys

from gi.repository import GLib

IFACE = b"vendor.qti.hardware.cacert@1.0::IService"
CALLBACK_IFACE = b"vendor.qti.hardware.cacert@1.0::IServiceCallback"
BUNDLE = "/etc/ssl/certs/ca-certificates.crt"
TX_GET_CERTIFICATES = 1
TX_ON_CERTIFICATES_RECEIVED = 1

gb = ctypes.CDLL("libgbinder.so.1")
P = ctypes.c_void_p


class HidlVec(ctypes.Structure):
    # hidl_vec<T> and hidl_string share this layout: data pointer, 32-bit size, owns flag
    _fields_ = [("data", P), ("size", ctypes.c_uint32), ("owns", ctypes.c_uint8),
                ("pad", ctypes.c_uint8 * 3)]


class Certificate(ctypes.Structure):
    _fields_ = [("encodedCert", HidlVec), ("alias", HidlVec)]


class Parent(ctypes.Structure):
    _fields_ = [("index", ctypes.c_uint32), ("offset", ctypes.c_uint32)]


Opaque = ctypes.c_void_p * 16      # GBinderReader / GBinderWriter (6 and 8 pointers), with room
TransactFunc = ctypes.CFUNCTYPE(P, P, P, ctypes.c_uint, ctypes.c_uint,
                                ctypes.POINTER(ctypes.c_int), P)

for name, res, args in [
    ("gbinder_servicemanager_new", P, [ctypes.c_char_p]),
    ("gbinder_servicemanager_new_local_object", P, [P, ctypes.c_char_p, TransactFunc, P]),
    ("gbinder_servicemanager_add_service_sync", ctypes.c_int, [P, ctypes.c_char_p, P]),
    ("gbinder_remote_request_init_reader", None, [P, P]),
    ("gbinder_reader_read_hidl_vec", P, [P, ctypes.POINTER(ctypes.c_size_t),
                                         ctypes.POINTER(ctypes.c_size_t)]),
    ("gbinder_reader_read_object", P, [P]),
    ("gbinder_remote_object_unref", None, [P]),
    ("gbinder_client_new", P, [P, ctypes.c_char_p]),
    ("gbinder_client_unref", None, [P]),
    ("gbinder_client_new_request", P, [P]),
    ("gbinder_local_request_unref", None, [P]),
    ("gbinder_local_request_init_writer", None, [P, P]),
    ("gbinder_writer_append_buffer_object", ctypes.c_uint, [P, P, ctypes.c_size_t]),
    ("gbinder_writer_append_buffer_object_with_parent", ctypes.c_uint,
     [P, P, ctypes.c_size_t, ctypes.POINTER(Parent)]),
    ("gbinder_client_transact_sync_oneway", ctypes.c_int, [P, ctypes.c_uint32, P]),
]:
    f = getattr(gb, name)
    f.restype, f.argtypes = res, args


def log(msg):
    print(msg, flush=True)


def der_tlv(b, o):
    """Returns (start of value, end of element) of the DER element at o."""
    n = b[o + 1]
    p = o + 2
    if n & 0x80:
        k = n & 0x7F
        n = int.from_bytes(b[p:p + k], "big")
        p += k
    return p, p + n


def subject_of(der):
    tbs, _ = der_tlv(der, 0)                # Certificate ::= SEQUENCE { tbsCertificate, ... }
    o, _ = der_tlv(der, tbs)                # tbsCertificate ::= SEQUENCE {
    if der[o] == 0xA0:                      #   [0] version (optional)
        o = der_tlv(der, o)[1]
    for _ in range(4):                      #   serialNumber, signature, issuer, validity
        o = der_tlv(der, o)[1]
    return der[o:der_tlv(der, o)[1]]        #   subject


def load_store():
    store = {}
    text = open(BUNDLE).read()
    end = "-----END CERTIFICATE-----"
    for block in text.split(end)[:-1]:
        pem = block[block.index("-----BEGIN CERTIFICATE-----"):] + end + "\n"
        der = ssl.PEM_cert_to_DER_cert(pem)
        subject = subject_of(der)
        h = int.from_bytes(hashlib.md5(subject).digest()[:4], "little")
        store.setdefault(subject, []).append(("system:%08x.0" % h, der))
    log("%d CA certificates from %s" % (sum(map(len, store.values())), BUNDLE))
    return store


STORE = load_store()


def reply(remote, certs):
    client = gb.gbinder_client_new(remote, CALLBACK_IFACE)
    req = gb.gbinder_client_new_request(client)
    w = Opaque()
    gb.gbinder_local_request_init_writer(req, w)
    keep = []                               # the buffers must live until the transaction is sent
    elems = (Certificate * max(len(certs), 1))()
    vec = HidlVec(ctypes.cast(elems, P), len(certs), 0)
    top = gb.gbinder_writer_append_buffer_object(w, ctypes.byref(vec), ctypes.sizeof(vec))
    data = gb.gbinder_writer_append_buffer_object_with_parent(
        w, ctypes.cast(elems, P), ctypes.sizeof(Certificate) * len(certs),
        ctypes.byref(Parent(top, 0)))
    for i, (alias, der) in enumerate(certs):
        a = ctypes.create_string_buffer(alias.encode())     # with its terminating NUL
        d = ctypes.create_string_buffer(der, len(der))
        keep += [a, d]
        elems[i].encodedCert = HidlVec(ctypes.cast(d, P), len(der), 0)
        elems[i].alias = HidlVec(ctypes.cast(a, P), len(alias), 0)
        base = i * ctypes.sizeof(Certificate)
        gb.gbinder_writer_append_buffer_object_with_parent(
            w, ctypes.cast(d, P), len(der),
            ctypes.byref(Parent(data, base + Certificate.encodedCert.offset)))
        gb.gbinder_writer_append_buffer_object_with_parent(
            w, ctypes.cast(a, P), len(alias) + 1,
            ctypes.byref(Parent(data, base + Certificate.alias.offset)))
    st = gb.gbinder_client_transact_sync_oneway(client, TX_ON_CERTIFICATES_RECEIVED, req)
    gb.gbinder_local_request_unref(req)
    gb.gbinder_client_unref(client)
    del keep
    return st


@TransactFunc
def on_transact(obj, req, code, flags, status, user_data):
    status[0] = 0
    if code != TX_GET_CERTIFICATES:
        log("unknown transaction %d" % code)
        return None
    r = Opaque()
    gb.gbinder_remote_request_init_reader(req, r)
    count, size = ctypes.c_size_t(), ctypes.c_size_t()
    ptr = gb.gbinder_reader_read_hidl_vec(r, ctypes.byref(count), ctypes.byref(size))
    subject = ctypes.string_at(ptr, count.value) if ptr and count.value else b""
    remote = gb.gbinder_reader_read_object(r)
    if not remote:
        log("getCertificates without a callback")
        return None
    certs = STORE.get(subject, [])
    st = reply(remote, certs)
    gb.gbinder_remote_object_unref(remote)
    log("getCertificates(subject of %d bytes): %d certificate(s) %s, sent: %d" % (
        len(subject), len(certs), [a for a, _ in certs], st))
    return None


def main():
    sm = gb.gbinder_servicemanager_new(b"/dev/hwbinder")
    if not sm:
        sys.exit("no /dev/hwbinder service manager")
    obj = gb.gbinder_servicemanager_new_local_object(sm, IFACE, on_transact, None)
    st = gb.gbinder_servicemanager_add_service_sync(sm, b"default", obj)
    if st != 0:
        sys.exit("registering %s/default failed: %d" % (IFACE.decode(), st))
    log("registered %s/default" % IFACE.decode())
    GLib.MainLoop().run()


if __name__ == "__main__":
    main()
