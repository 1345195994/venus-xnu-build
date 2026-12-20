#!/usr/bin/env python3
"""Add a SWEETXNU payload to an Android vendor_boot v3 ramdisk.

This only creates a local image. Writing it to ``vendor_boot`` requires a
separate explicit device authorization; keep the original image for restore.
Mi 11's vendor ramdisk is gzip-compressed ``newc`` cpio.  The payload is added
as a cpio member after decompression and the archive is compressed again; raw
bytes must not be appended to the gzip stream because ABL validates it while
loading the initrd.
"""

from __future__ import annotations

import argparse
import gzip
import struct
from pathlib import Path


MAGIC = b"VNDRBOOT"
PAGE = 4096
HEADER_SIZE = 2112


def align(value: int) -> int:
    return (value + PAGE - 1) & ~(PAGE - 1)


def align4(value: int) -> int:
    return (value + 3) & ~3


def cpio_entry(name: bytes, data: bytes, marker_align: int, base_offset: int) -> bytes:
    """Create one ``newc`` entry with the data marker at an aligned offset."""

    name_field = name + b"\0"
    data_start = align4(110 + len(name_field))
    prefix = (-(base_offset + data_start)) % marker_align
    body = b"\0" * prefix + data
    values = [
        0, 0o100644, 0, 0, 1, 0, len(body),
        0, 0, 0, 0, len(name_field), 0,
    ]
    header = b"070701" + b"".join(f"{value:08x}".encode() for value in values)
    entry = header + name_field
    entry += b"\0" * (align4(len(entry)) - len(entry))
    entry += body
    entry += b"\0" * (align4(len(entry)) - len(entry))
    return entry


def add_to_newc(raw: bytes, payload: bytes, marker_align: int = 8) -> tuple[bytes, int]:
    """Insert a payload member before the ``TRAILER!!!`` cpio entry."""

    if raw[:6] != b"070701":
        raise ValueError("decompressed vendor ramdisk is not newc cpio")
    pos = 0
    trailer = None
    while pos + 110 <= len(raw):
        header = raw[pos:pos + 110]
        if header[:6] != b"070701":
            raise ValueError(f"bad newc header at offset {pos}")
        fields = [int(header[i:i + 8], 16) for i in range(6, 110, 8)]
        filesize, namesize = fields[6], fields[11]
        name_start = pos + 110
        name_end = name_start + namesize
        if name_end > len(raw) or namesize == 0:
            raise ValueError("truncated newc name")
        name = raw[name_start:name_end - 1]
        data_start = align4(name_end)
        data_end = data_start + filesize
        if data_end > len(raw):
            raise ValueError("truncated newc data")
        if name == b"TRAILER!!!":
            trailer = pos
            break
        pos = align4(data_end)
    if trailer is None:
        raise ValueError("newc trailer is missing")

    entry = cpio_entry(b".sweetxnu-payload", payload, marker_align, trailer)
    marker = trailer + entry.find(b"SWEETXNU")
    return raw[:trailer] + entry + raw[trailer:], marker


def stored_blocks(gzip_blob: bytes) -> list[tuple[int, int, int]]:
    """Return (raw_start, raw_end, compressed_data_start) for stored blocks."""

    class Bits:
        def __init__(self, blob: bytes, pos: int):
            self.blob, self.pos, self.bit = blob, pos, 0

        def read(self, count: int) -> int:
            value = 0
            for index in range(count):
                value |= ((self.blob[self.pos] >> self.bit) & 1) << index
                self.bit += 1
                if self.bit == 8:
                    self.pos += 1
                    self.bit = 0
            return value

    bits = Bits(gzip_blob, 10)  # fixed gzip header: ID1/ID2/CM/FLG/MTIME/XFL/OS
    raw = 0
    result = []
    while bits.pos < len(gzip_blob) - 8:
        final = bits.read(1)
        block_type = bits.read(2)
        if block_type != 0:
            raise ValueError("stored mode produced a non-stored DEFLATE block")
        if bits.bit:
            bits.pos += 1
            bits.bit = 0
        length = int.from_bytes(gzip_blob[bits.pos:bits.pos + 2], "little")
        inverse = int.from_bytes(gzip_blob[bits.pos + 2:bits.pos + 4], "little")
        if length ^ inverse != 0xffff:
            raise ValueError("invalid stored DEFLATE length")
        data_start = bits.pos + 4
        result.append((raw, raw + length, data_start))
        raw += length
        bits.pos = data_start + length
        if final:
            break
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("template", type=Path)
    parser.add_argument("payload", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument(
        "--stored",
        action="store_true",
        help="use stored DEFLATE blocks so the payload marker remains visible in the gzip bytes",
    )
    parser.add_argument(
        "--header-extra",
        action="store_true",
        help="also place the payload in gzip FEXTRA so compressed-range scanners can see it",
    )
    args = parser.parse_args()

    template = args.template.read_bytes()
    payload = args.payload.read_bytes()
    if template[:8] != MAGIC:
        raise SystemExit("template is not a vendor_boot image")
    version, page_size = struct.unpack_from("<II", template, 8)
    if version != 3 or page_size != PAGE:
        raise SystemExit(f"expected vendor_boot v3/4096, got v{version}/{page_size}")
    header_size = struct.unpack_from("<I", template, 2096)[0]
    dtb_size = struct.unpack_from("<I", template, 2100)[0]
    if header_size != HEADER_SIZE:
        raise SystemExit(f"unexpected vendor_boot header size {header_size}")

    old_ramdisk_size = struct.unpack_from("<I", template, 24)[0]
    old_ramdisk_off = PAGE
    old_dtb_off = align(old_ramdisk_off + old_ramdisk_size)
    old_dtb_end = old_dtb_off + dtb_size
    if old_dtb_end > len(template):
        raise SystemExit("template DTB extends beyond the image")

    old_ramdisk = template[old_ramdisk_off:old_ramdisk_off + old_ramdisk_size]
    dtb = template[old_dtb_off:old_dtb_end]
    if old_ramdisk[:2] != b"\x1f\x8b":
        raise SystemExit("expected a gzip-compressed vendor ramdisk")
    try:
        original_raw_ramdisk = gzip.decompress(old_ramdisk)
        if args.stored and args.header_extra:
            raise SystemExit("--stored and --header-extra are mutually exclusive")
        if args.header_extra:
            raw_ramdisk, payload_offset = add_to_newc(original_raw_ramdisk, payload)
            compressed = gzip.compress(raw_ramdisk, compresslevel=9, mtime=0)
            # FEXTRA is ignored by gzip decompression but remains in the byte
            # range ABL publishes on devices that scan the compressed stream.
            pad = (-12) % 8
            extra = b"\0" * pad + payload
            if len(extra) > 0xffff:
                raise ValueError("payload is too large for a gzip FEXTRA field")
            gzip_header = bytearray(compressed[:10])
            gzip_header[3] |= 0x04  # FLG.FEXTRA
            new_ramdisk = bytes(gzip_header) + struct.pack("<H", len(extra)) + extra + compressed[10:]
            compressed_payload_offset = 12 + pad
        elif args.stored:
            # A stored DEFLATE stream leaves the marker literal in the gzip
            # bytes. Put the complete payload inside one stored block: block
            # headers are not part of the payload and would corrupt the ADT.
            extra = 0
            for _ in range(8):
                candidate_raw, candidate_offset = add_to_newc(
                    original_raw_ramdisk, b"\0" * extra + payload, marker_align=1
                )
                candidate_gzip = gzip.compress(candidate_raw, compresslevel=0, mtime=0)
                candidate_compressed_offset = candidate_gzip.find(b"SWEETXNU")
                blocks = stored_blocks(candidate_gzip)
                block = next(
                    (item for item in blocks if item[0] <= candidate_offset < item[1]),
                    None,
                )
                if block is None:
                    raise ValueError("payload marker is outside stored DEFLATE blocks")
                raw_start, raw_end, compressed_data_start = block
                complete = candidate_offset + len(payload) <= raw_end
                compressed_offset = compressed_data_start + (candidate_offset - raw_start)
                if complete and compressed_offset % 8 == 0:
                    raw_ramdisk = candidate_raw
                    payload_offset = candidate_offset
                    new_ramdisk = candidate_gzip
                    break
                if not complete:
                    extra += raw_end - candidate_offset
                else:
                    extra += (-compressed_offset) % 8
            else:
                raise ValueError("could not place the payload in one aligned stored block")
        else:
            raw_ramdisk, payload_offset = add_to_newc(original_raw_ramdisk, payload)
            new_ramdisk = gzip.compress(raw_ramdisk, compresslevel=9, mtime=0)
    except (OSError, ValueError) as exc:
        raise SystemExit(f"cannot update vendor ramdisk: {exc}") from exc
    header = bytearray(template[:PAGE])
    struct.pack_into("<I", header, 24, len(new_ramdisk))

    out = bytearray(header)
    out.extend(new_ramdisk)
    out.extend(b"\0" * (align(len(out)) - len(out)))
    out.extend(dtb)
    if len(template) > len(out):
        out.extend(b"\0" * (len(template) - len(out)))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(out)

    marker = payload_offset
    compressed_marker = new_ramdisk.find(b"SWEETXNU")
    print(f"old_ramdisk={old_ramdisk_size} new_ramdisk={len(new_ramdisk)}")
    print(f"decompressed_ramdisk={len(raw_ramdisk)} payload_offset={marker} aligned={marker % 8 == 0}")
    print(f"compressed_payload_offset={compressed_marker} aligned={compressed_marker % 8 == 0}")
    print(f"output={args.output} size={len(out)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
