#!/usr/bin/env python3
"""Pack the Pocket's SD card tree into a release zip.

    python3 tools/mkrelease.py SD_DIR OUT.zip

The zip holds SD_DIR's contents at its root (Cores/, Assets/, Platforms/),
so players unzip it onto the card's root. Files are stored in sorted order
with a fixed timestamp (the last commit's, or SOURCE_DATE_EPOCH), and macOS
metadata (.DS_Store, ._*) is left out, so the same tree always gives the
same zip. OUT.zip.sha256 gets the zip's SHA-256 in sha256sum's format.
"""
import hashlib
import os
import subprocess
import sys
import time
import zipfile


def timestamp():
    if "SOURCE_DATE_EPOCH" in os.environ:
        t = int(os.environ["SOURCE_DATE_EPOCH"])
    else:
        try:
            t = int(subprocess.run(["git", "log", "-1", "--format=%ct"],
                                   capture_output=True, text=True,
                                   check=True).stdout.strip())
        except (OSError, subprocess.CalledProcessError, ValueError):
            t = int(time.time())
    # Zip timestamps are local date and time, from 1980 on.
    return max(time.gmtime(t)[:6], (1980, 1, 1, 0, 0, 0))


def files(root):
    out = []
    for d, dirs, names in os.walk(root):
        dirs[:] = [n for n in dirs if not n.startswith(".")]
        for n in names:
            if n == ".DS_Store" or n.startswith("._"):
                continue
            path = os.path.join(d, n)
            out.append(os.path.relpath(path, root).replace(os.sep, "/"))
    return sorted(out)


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    root, out = sys.argv[1], sys.argv[2]
    names = files(root)
    if not any(n.startswith("Cores/") for n in names):
        sys.exit(f"mkrelease: {root} has no Cores/; run make ofos first")
    when = timestamp()
    tmp = out + ".tmp"
    with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for n in names:
            info = zipfile.ZipInfo(n, when)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            with open(os.path.join(root, n), "rb") as f:
                z.writestr(info, f.read())
    os.replace(tmp, out)
    digest = hashlib.sha256(open(out, "rb").read()).hexdigest()
    with open(out + ".sha256", "w") as f:
        f.write(f"{digest}  {os.path.basename(out)}\n")
    print(f"{out}: {len(names)} files, {os.path.getsize(out)} bytes")
    print(f"sha256 {digest}")


if __name__ == "__main__":
    main()
