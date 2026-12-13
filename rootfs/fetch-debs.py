#!/usr/bin/python3 -I
"""Fetch the packages in next-debs.txt from Droidian's `next` snapshot.

  fetch-debs.py OUTDIR [LOCKFILE]

Reads the snapshot's Packages indexes (arm64 and all), downloads each listed
package's current .deb into OUTDIR (cached by file name), checks its SHA256
against the index, and writes LOCKFILE: one "name version sha256 filename"
line per package. The snapshot moves; the lock file records what a build
used.
"""
import gzip
import hashlib
import os
import sys
import urllib.request

BASE = "http://releases.droidian.org/snapshots/next"
INDEXES = ["dists/rolling/main/binary-arm64/Packages.gz",
           "dists/rolling/main/binary-all/Packages.gz"]
HERE = os.path.dirname(os.path.abspath(__file__))


def fetch(url):
    with urllib.request.urlopen(url, timeout=120) as r:
        return r.read()


def parse(text):
    for para in text.split("\n\n"):
        fields = {}
        for line in para.splitlines():
            if line and not line[0].isspace() and ":" in line:
                k, v = line.split(":", 1)
                fields[k] = v.strip()
        if "Package" in fields:
            yield fields


def vkey(v):
    # Good enough to pick the newest of duplicates; the snapshot normally
    # has one version per package.
    return v


def main():
    outdir = sys.argv[1]
    lock = sys.argv[2] if len(sys.argv) > 2 else None
    os.makedirs(outdir, exist_ok=True)
    wanted = [l.strip() for l in open(os.path.join(HERE, "next-debs.txt"))
              if l.strip() and not l.startswith("#")]
    index = {}
    for path in INDEXES:
        for f in parse(gzip.decompress(fetch(BASE + "/" + path)).decode()):
            if f["Package"] in wanted:
                old = index.get(f["Package"])
                if old is None or vkey(f["Version"]) > vkey(old["Version"]):
                    index[f["Package"]] = f
    missing = [p for p in wanted if p not in index]
    if missing:
        sys.exit("not in next: " + " ".join(missing))
    lines = []
    for p in wanted:
        f = index[p]
        name = os.path.basename(f["Filename"])
        dest = os.path.join(outdir, name)
        if not os.path.exists(dest):
            data = fetch(BASE + "/" + f["Filename"])
            if hashlib.sha256(data).hexdigest() != f["SHA256"]:
                sys.exit("SHA256 mismatch: " + name)
            with open(dest + ".part", "wb") as o:
                o.write(data)
            os.rename(dest + ".part", dest)
        with open(dest, "rb") as i:
            if hashlib.sha256(i.read()).hexdigest() != f["SHA256"]:
                sys.exit("SHA256 mismatch (cached): " + name)
        lines.append("%s %s %s %s" % (p, f["Version"], f["SHA256"], name))
        print("ok", p, f["Version"])
    if lock:
        with open(lock, "w") as o:
            o.write("# Droidian next snapshot packages used by the last build\n")
            o.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
