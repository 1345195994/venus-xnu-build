#!/usr/bin/env python3
"""Build a minimal vendor_boot v3 image that carries only a SWEETXNU payload.

ABL hands the *vendor* ramdisk to the kernel as ``/chosen`` initrd, so under
``fastboot boot`` a payload placed in the boot image ramdisk is never visible
(verified on venus 2026-10-30: the initrd always starts with the gzip stream of
the flashed vendor ramdisk).  This tool replaces that ramdisk with a small
stored-DEFLATE gzip archive holding a single ``newc`` member: the payload.

Stored DEFLATE keeps the archive fast to inflate in the shim (its inflater runs
with the MMU off), and the archive stays well under the loader's 64 MiB output
cap.  Writing the result to a device partition needs a separate explicit
authorization; only local files are produced here.
"""

from __future__ import annotations

import argparse
import gzip
import struct
from pathlib import Path

MAGIC = b"VNDRBOOT"
PAGE = 4096
HEADER_SIZE = 2112
MAX_RAW_CPIO = 0x04000000  # shim/loader.c's inflater output limit
RAMDISK_SIZE_OFF = 24
HEADER_SIZE_OFF = 2096
DTB_SIZE_OFF = 2100


def align(value: int, to: int = PAGE) -> int:
    return (value + to - 1) & ~(to - 1)


def newc_entry(name: bytes, data: bytes, base_offset: int, marker_align: int = 16) -> bytes:
    """One ``newc`` member whose data marker starts on ``marker_align``."""
    name_field = name + b"\0"
    data_start = align(110 + len(name_field), 4)
    prefix = (-(base_offset + data_start)) % marker_align
    body = b"\0" * prefix + data
    values = [0, 0o100644, 0, 0, 1, 0, len(body), 0, 0, 0, 0, len(name_field), 0]
    header = b"070701" + b"".join(f"{value:08x}".encode() for value in values)
    entry = header + name_field
    entry += b"\0" * (data_start - len(entry))
    return entry + body


def newc_trailer(base_offset: int) -> bytes:
    name_field = b"TRAILER!!!\0"
    values = [0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, len(name_field), 0]
    header = b"070701" + b"".join(f"{value:08x}".encode() for value in values)
    entry = header + name_field
    entry += b"\0" * ((-len(entry)) % 4)
    del base_offset
    return entry


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("template", type=Path, help="official vendor_boot v3 image")
    parser.add_argument("payload", type=Path, help="SWEETXNU payload to embed")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()

    template = args.template.read_bytes()
    payload = args.payload.read_bytes()
    if template[:8] != MAGIC:
        raise SystemExit("template is not a vendor_boot image")
    version, page_size = struct.unpack_from("<II", template, 8)
    if version != 3 or page_size != PAGE:
        raise SystemExit(f"expected vendor_boot v3/{PAGE}, got v{version}/{page_size}")
    header_size = struct.unpack_from("<I", template, HEADER_SIZE_OFF)[0]
    dtb_size = struct.unpack_from("<I", template, DTB_SIZE_OFF)[0]
    if header_size != HEADER_SIZE:
        raise SystemExit(f"unexpected header size {header_size}")
    old_ramdisk_size = struct.unpack_from("<I", template, RAMDISK_SIZE_OFF)[0]
    table = template[HEADER_SIZE:align(HEADER_SIZE)]
    if any(table):
        raise SystemExit("template has a vendor ramdisk table; not supported")
    old_dtb_off = align(PAGE + old_ramdisk_size)
    dtb = template[old_dtb_off:old_dtb_off + dtb_size]
    if len(dtb) != dtb_size:
        raise SystemExit("template DTB is truncated")

    entry = newc_entry(b"sweetxnu", payload, base_offset=0)
    raw = entry + newc_trailer(len(entry))
    if len(raw) > MAX_RAW_CPIO:
        raise SystemExit(f"vendor cpio {len(raw)} exceeds the shim's {MAX_RAW_CPIO}-byte inflater limit")
    packed = gzip.compress(raw, compresslevel=0, mtime=0)
    if gzip.decompress(packed) != raw:
        raise SystemExit("stored gzip round trip failed")
    marker = packed.find(b"SWEETXNU")
    if marker < 0:
        raise SystemExit("payload marker not visible in the stored stream")

    header = bytearray(template[:HEADER_SIZE])
    struct.pack_into("<I", header, RAMDISK_SIZE_OFF, len(packed))
    out = bytearray(header)
    out.extend(b"\0" * (PAGE - len(out)))
    out.extend(packed)
    out.extend(b"\0" * (align(len(out)) - len(out)))
    out.extend(dtb)
    out.extend(b"\0" * (align(len(out)) - len(out)))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(out)

    print(f"payload={len(payload)} raw_cpio={len(raw)} gzip={len(packed)} dtb={dtb_size}")
    print(f"marker_offset_in_gzip={marker}")
    print(f"output={args.output} size={len(out)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
