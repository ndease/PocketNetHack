#!/usr/bin/env python3
"""Write RUNTIME.txt for the SD card: which openfpgaOS runtime this build
ships, where its source is, and checksums of the files as shipped.

    tools/runtime-provenance.py SDK_ROOT CORE_DIR COMMON_DIR > RUNTIME.txt

SDK_ROOT is the openfpgaSDK checkout; CORE_DIR and COMMON_DIR are the SD
card folders holding the bitstream/loader and os.bin. Each shipped file is
also checked against the SDK's runtime/MANIFEST (md5), so a hand-mixed
runtime set fails the build.
"""
import glob
import hashlib
import os
import re
import subprocess
import sys


def git(root, *args):
    try:
        return subprocess.run(["git", "-C", root] + list(args), check=True,
                              capture_output=True, text=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return "unknown"


def digest(path, algo):
    h = hashlib.new(algo)
    with open(path, "rb") as f:
        h.update(f.read())
    return h.hexdigest()


def main():
    sdk, core_dir, common_dir = sys.argv[1:4]
    manifest_path = os.path.join(sdk, "runtime", "MANIFEST")
    manifest = open(manifest_path).read()
    md5s = {m.group(2): m.group(1) for m in
            re.finditer(r"^([0-9a-f]{32})\s+\./pocket/(\S+)$", manifest, re.M)}
    src = re.search(r"openfpgaOS source (\w+)", manifest)
    src_full = re.search(r"source:\s*(\S+)", manifest)

    shipped = sorted(glob.glob(os.path.join(core_dir, "*.rbf_r")))
    shipped += [os.path.join(core_dir, "loader.bin"),
                os.path.join(common_dir, "os.bin")]
    rows = []
    for path in shipped:
        name = os.path.basename(path)
        md5 = digest(path, "md5")
        if md5s.get(name) != md5:
            sys.exit("runtime-provenance: %s does not match %s" % (path, manifest_path))
        rows.append("  %s  %s" % (digest(path, "sha256"), name))

    commit = git(sdk, "rev-parse", "HEAD")
    print("""openfpgaOS runtime shipped with PocketNetHack
=============================================

PocketNetHack runs as a program on openfpgaOS. These files come unmodified
from the openfpgaOS SDK and belong together; replace them only as a set:

  Cores/ndease.nethack/*.rbf_r          the FPGA bitstream
  Cores/ndease.nethack/loader.bin
  Assets/nethack/common/os.bin          the openfpgaOS kernel

openfpgaOS SDK: https://github.com/openfpgaOS/openfpgaSDK
  release  %s
  commit   %s (%s)
openfpgaOS source of these binaries: https://github.com/openfpgaOS/openfpgaCore
  commit   %s (%s)

Licences: openfpgaOS is Apache-2.0 (openfpgaOS-SDK-LICENSE.txt). The
bitstream also contains third-party parts under their own terms, listed in
openfpgaOS-SDK-NOTICE.txt and in openfpgaCore's NOTICE:
https://github.com/openfpgaOS/openfpgaCore/blob/main/NOTICE

SHA-256 of the files as shipped:
%s""" % (git(sdk, "describe", "--tags", "--always"), commit,
         git(sdk, "log", "-1", "--format=%cd", "--date=short"),
         src.group(1) if src else "unknown",
         src_full.group(1) if src_full else "see the SDK's runtime/MANIFEST",
         "\n".join(rows)))


if __name__ == "__main__":
    main()
