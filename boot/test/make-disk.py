#!/usr/bin/python3 -I
"""Test disk for boot/test.sh: a GPT image shaped like this phone's.

    make-disk.py OUT ROOTFS VENDOR ODM

Partitions (GPT names, as boot/init looks them up):
  super     liblp metadata with two slots. Metadata slot 0 is a stale _a
            layout (vendor_a pointing at zeros), metadata slot 1 has
            vendor_b, odm_b (the real crDroid 14 images), system_b, a
            vendor_b-cow snapshot and an empty partition, which
            parse-android-dynparts must skip.
  userdata  the stage 1 root filesystem image, with 2 GiB of free space
            after it, so boot/init's resize runs.

Data is copied with copy_file_range, so on btrfs the large images are
reflinked, not written.
"""
import errno
import os
import struct
import subprocess
import sys

SECTOR = 512
MAX_META = 65536
MIB = 1 << 20


def meta(parts):
    """One liblp metadata slot. parts: [(name, [(sectors, type, data)])]."""
    pe = b""
    ex = b""
    n = 0
    for name, exts in parts:
        pe += name.encode().ljust(36, b"\0") + struct.pack("<IIII", 0, n, len(exts), 0)
        for num, t, d in exts:
            ex += struct.pack("<QIQI", num, t, d, 0)
            n += 1
    groups = b"\0" * 48
    devices = b"\0" * 64
    hs = 128
    descs = struct.pack("<12I",
                        0, len(parts), 52,
                        len(pe), n, 24,
                        len(pe) + len(ex), 1, 48,
                        len(pe) + len(ex) + 48, 1, 64)
    hdr = struct.pack("<IHHI", 0x414C5030, 10, 2, hs).ljust(80, b"\0") + descs
    return (hdr.ljust(hs, b"\0") + pe + ex + groups + devices).ljust(MAX_META, b"\0")


def copy_into(dst_fd, src, dst_off):
    size = os.path.getsize(src)
    with open(src, "rb") as s:
        done = 0
        try:
            while done < size:
                n = os.copy_file_range(s.fileno(), dst_fd, size - done, done, dst_off + done)
                if n == 0:
                    raise OSError(f"short copy from {src}")
                done += n
        except OSError as e:
            if e.errno != errno.EXDEV:
                raise
            # Another filesystem: plain copy, leaving zero blocks as holes.
            zero = bytes(MIB)
            while done < size:
                buf = os.pread(s.fileno(), MIB, done)
                if buf != zero[:len(buf)]:
                    os.pwrite(dst_fd, buf, dst_off + done)
                done += len(buf)
    return size


def align(n, a=MIB):
    return (n + a - 1) // a * a


def main():
    out, rootfs, vendor, odm = sys.argv[1:5]
    vsize = os.path.getsize(vendor)
    osize = os.path.getsize(odm)
    v_off = 1 * MIB
    o_off = align(v_off + vsize)
    s_off = align(o_off + osize)            # system_b: 1 MiB of zeros
    super_size = align(s_off + MIB) + MIB

    geo = struct.pack("<II32sIII", 0x616C4467, 52, b"\0" * 32, MAX_META, 2, 4096)
    head = bytearray(4096) + geo.ljust(4096, b"\0") * 2
    head += meta([("vendor_a", [(vsize // SECTOR, 0, (super_size - MIB) // SECTOR)]),
                  ("system_a", [(2048, 0, s_off // SECTOR)])])
    head += meta([("system_b", [(2048, 0, s_off // SECTOR)]),
                  ("vendor_b", [(vsize // SECTOR, 0, v_off // SECTOR)]),
                  ("odm_b", [(osize // SECTOR, 0, o_off // SECTOR)]),
                  ("vendor_b-cow", [(8, 0, s_off // SECTOR)]),
                  ("product_b", [])])
    assert len(head) <= v_off

    rsize = os.path.getsize(rootfs)
    p1 = MIB                                 # super
    p2 = align(p1 + super_size)              # userdata
    u_size = align(rsize) + 2048 * MIB
    total = p2 + u_size + MIB
    with open(out, "wb") as f:
        f.truncate(total)
    script = (
        "label: gpt\n"
        f"start={p1 // SECTOR}, size={super_size // SECTOR}, name=super\n"
        f"start={p2 // SECTOR}, size={u_size // SECTOR}, name=userdata\n"
    )
    subprocess.run(["sfdisk", "--quiet", out], input=script, text=True, check=True)
    fd = os.open(out, os.O_WRONLY)
    try:
        os.pwrite(fd, bytes(head), p1)
        copy_into(fd, vendor, p1 + v_off)
        copy_into(fd, odm, p1 + o_off)
        copy_into(fd, rootfs, p2)
    finally:
        os.close(fd)
    print(f"{out}: {total} bytes; super {super_size} at {p1}, userdata {u_size} at {p2}")


if __name__ == "__main__":
    main()
