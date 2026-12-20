#!/usr/bin/env python3
"""Build a self-contained Android Boot Header v2 image for temporary boot.

Mi 11 normally uses boot/vendor_boot v3. A v2 image carries its own DTB and
ramdisk, which is useful for a RAM-only loader test when the bootloader keeps
the current vendor_boot ramdisk separate from a supplied v3 image.
"""

from __future__ import annotations

import argparse
import hashlib
import struct
from pathlib import Path


PAGE = 4096
HEADER_SIZE = 1660


def pad(data: bytearray) -> None:
    data.extend(b"\0" * ((-len(data)) & (PAGE - 1)))


def digest_part(sha: "hashlib._Hash", data: bytes) -> None:
    sha.update(data)
    sha.update(struct.pack("<I", len(data)))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kernel", type=Path)
    parser.add_argument("ramdisk", type=Path)
    parser.add_argument("dtb", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--kernel-offset", type=lambda s: int(s, 0), default=0x8000)
    parser.add_argument("--ramdisk-offset", type=lambda s: int(s, 0), default=0x1000000)
    parser.add_argument("--dtb-offset", type=lambda s: int(s, 0), default=0x1F00000)
    args = parser.parse_args()

    kernel = args.kernel.read_bytes()
    ramdisk = args.ramdisk.read_bytes()
    dtb = args.dtb.read_bytes()
    if not kernel or not ramdisk or not dtb:
        raise SystemExit("kernel, ramdisk and dtb must all be non-empty")

    sha = hashlib.sha1()
    for part in (kernel, ramdisk, dtb):
        digest_part(sha, part)

    header = bytearray(HEADER_SIZE)
    struct.pack_into(
        "<8s10I16s512s32s1024sIQIIQ",
        header,
        0,
        b"ANDROID!",
        len(kernel),
        args.kernel_offset,
        len(ramdisk),
        args.ramdisk_offset,
        0,
        0,
        0x100,
        PAGE,
        2,
        0,
        b"venus".ljust(16, b"\0"),
        b"console=null".ljust(512, b"\0"),
        sha.digest().ljust(32, b"\0"),
        b"".ljust(1024, b"\0"),
        0,
        0,
        HEADER_SIZE,
        len(dtb),
        args.dtb_offset,
    )
    out = bytearray(header)
    if args.kernel_offset < len(out):
        raise SystemExit("kernel offset overlaps header")
    out.extend(b"\0" * (args.kernel_offset - len(out)))
    out.extend(kernel)
    if args.ramdisk_offset < len(out):
        raise SystemExit("ramdisk offset overlaps kernel")
    out.extend(b"\0" * (args.ramdisk_offset - len(out)))
    out.extend(ramdisk)
    if args.dtb_offset < len(out):
        raise SystemExit("dtb offset overlaps ramdisk")
    out.extend(b"\0" * (args.dtb_offset - len(out)))
    out.extend(dtb)
    pad(out)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(out)
    print(f"kernel={len(kernel)} ramdisk={len(ramdisk)} dtb={len(dtb)}")
    print(f"output={args.output} size={len(out)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
