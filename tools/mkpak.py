#!/usr/bin/env python3
"""Build, list or unpack PocketNetHack archives (.pak).

The Pocket has no general file system the game can use, so NetHack's
read-only data (its playground: Lua levels, help, rumors, ...) is packed into one archive that
an APF data slot loads into SDRAM. The save area ("user image") uses the
same format; see src/vfs.c, which reads both in place.

    mkpak.py pack OUT.pak ROOT DIR [DIR ...]   pack ROOT/DIR/** as DIR/**
                                               (DIR=PATH: pack PATH/** as DIR/**)
    mkpak.py list FILE.pak                     list the entries
    mkpak.py unpack FILE.pak DEST              extract into DEST/

Format (little endian, every entry 4-byte aligned):
    header:  b"PKAR"  u32 version(1)  u32 entry_count  u32 total_bytes
    entry:   u16 path_len (incl. NUL)  u16 flags (1 = directory)
             u32 data_len  u32 mtime
             path bytes + NUL, padded to 4
             data, padded to 4
"""
import os
import struct
import sys

MAGIC = b"PKAR"
VERSION = 1
FLAG_DIR = 1
SKIP = {"Makefile", ".DS_Store", ".gitignore"}


def pad4(n):
    return (4 - n % 4) % 4


def collect(root, dirs):
    entries = []
    for top in dirs:
        if "=" in top:
            top, base = top.split("=", 1)
        else:
            base = os.path.join(root, top)
        if not os.path.isdir(base):
            sys.exit(f"mkpak: no such directory {base}")
        for dirpath, dirnames, filenames in os.walk(base):
            dirnames.sort()
            rel = os.path.relpath(dirpath, base).replace(os.sep, "/")
            rel = top if rel == "." else f"{top}/{rel}"
            entries.append((rel, FLAG_DIR, b""))
            for name in sorted(filenames):
                if name in SKIP or name.startswith("."):
                    continue
                with open(os.path.join(dirpath, name), "rb") as f:
                    entries.append((f"{rel}/{name}", 0, f.read()))
    return entries


def encode(entries):
    body = bytearray()
    for path, flags, data in entries:
        p = path.encode("utf-8") + b"\0"
        body += struct.pack("<HHII", len(p), flags, len(data), 0)
        body += p + b"\0" * pad4(len(p))
        body += data + b"\0" * pad4(len(data))
    head = struct.pack("<4sIII", MAGIC, VERSION, len(entries), 16 + len(body))
    return bytes(head + body)


def decode(blob):
    magic, version, count, total = struct.unpack_from("<4sIII", blob, 0)
    if magic != MAGIC or version != VERSION:
        sys.exit("mkpak: not a version 1 PKAR archive")
    off = 16
    for _ in range(count):
        plen, flags, dlen, _mtime = struct.unpack_from("<HHII", blob, off)
        off += 12
        path = blob[off:off + plen - 1].decode("utf-8")
        off += plen + pad4(plen)
        yield path, flags, blob[off:off + dlen]
        off += dlen + pad4(dlen)


def main(argv):
    if len(argv) >= 4 and argv[1] == "pack":
        blob = encode(collect(argv[3], argv[4:]))
        with open(argv[2], "wb") as f:
            f.write(blob)
        print(f"{argv[2]}: {len(blob)} bytes")
    elif len(argv) == 3 and argv[1] == "list":
        with open(argv[2], "rb") as f:
            for path, flags, data in decode(f.read()):
                print(f"{'dir' if flags & FLAG_DIR else len(data):>8}  {path}")
    elif len(argv) == 4 and argv[1] == "unpack":
        with open(argv[2], "rb") as f:
            blob = f.read()
        for path, flags, data in decode(blob):
            # Refuse anything that would escape DEST.
            if path.startswith("/") or ".." in path.split("/"):
                sys.exit(f"mkpak: unsafe path {path!r}")
            dest = os.path.join(argv[3], path)
            if flags & FLAG_DIR:
                os.makedirs(dest, exist_ok=True)
            else:
                os.makedirs(os.path.dirname(dest), exist_ok=True)
                with open(dest, "wb") as out:
                    out.write(data)
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main(sys.argv)
