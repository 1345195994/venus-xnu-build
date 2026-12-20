#!/usr/bin/env python3
"""Replace the kernel in an Android boot header v3 image.

The Mi 11 boot image uses the fixed 4 KiB layout from boot header v3.  This
tool keeps the template header and (unless ``--ramdisk`` is supplied) ramdisk,
changes the kernel bytes and sizes, and pads the result to the template size.
It is intended for a temporary ``fastboot boot`` image; it never writes a
partition.
"""

from __future__ import annotations

import argparse
import struct
from pathlib import Path


PAGE = 4096
MAGIC = b"ANDROID!"


def align(value: int) -> int:
    return (value + PAGE - 1) & ~(PAGE - 1)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("template", type=Path, help="Android boot header v3 image")
    parser.add_argument("kernel", type=Path, help="raw AArch64 Image")
    parser.add_argument("output", type=Path)
    parser.add_argument("--ramdisk", type=Path, help="replace the template ramdisk")
    args = parser.parse_args()

    template = args.template.read_bytes()
    kernel = args.kernel.read_bytes()
    if template[:8] != MAGIC:
        raise SystemExit("template is not an Android boot image")
    if len(template) < PAGE:
        raise SystemExit("template is shorter than one boot header page")

    old_kernel_size, ramdisk_size, _os_version, header_size = struct.unpack_from(
        "<4I", template, 8
    )
    header_version = struct.unpack_from("<I", template, 40)[0]
    if header_version != 3:
        raise SystemExit(f"expected boot header v3, got v{header_version}")
    if header_size > PAGE:
        raise SystemExit(f"header_size {header_size} exceeds one page")

    header_end = align(header_size)
    old_ramdisk_offset = align(header_end + old_kernel_size)
    old_ramdisk_end = old_ramdisk_offset + ramdisk_size
    if old_ramdisk_end > len(template):
        raise SystemExit("template ramdisk extends beyond the image")

    ramdisk = (args.ramdisk.read_bytes() if args.ramdisk else
               template[old_ramdisk_offset:old_ramdisk_end])
    header = bytearray(template[:header_end])
    struct.pack_into("<I", header, 8, len(kernel))
    struct.pack_into("<I", header, 12, len(ramdisk))
    new_ramdisk_offset = align(header_end + len(kernel))

    out = bytearray(header)
    out.extend(b"\0" * (header_end - len(out)))
    out.extend(kernel)
    out.extend(b"\0" * (new_ramdisk_offset - len(out)))
    out.extend(ramdisk)

    # Keep the template's partition-sized padding when it is larger.  A
    # shorter image is still valid, but retaining the size makes comparison
    # and bootloader diagnostics easier.
    if len(template) > len(out):
        out.extend(b"\0" * (len(template) - len(out)))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(out)

    print(f"template={args.template}")
    print(f"kernel={args.kernel} size={len(kernel)}")
    print(f"ramdisk_size={len(ramdisk)} ramdisk_offset=0x{new_ramdisk_offset:x}")
    print(f"output={args.output} size={len(out)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
