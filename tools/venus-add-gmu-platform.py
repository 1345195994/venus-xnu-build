#!/usr/bin/env python3
"""Add this phone's exact native DT source to a new ADT; no device operation.

Run after venus-add-gmu-firmware.py when building an explicit GMU driver image.
Usage: venus-add-gmu-platform.py INPUT_ADT NATIVE_DTB OUTPUT_ADT
Existing ADT properties and children remain byte-identical. Inputs are external
artifacts and must not be committed. Output paths are never overwritten.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import struct

import adt

# All live captures are from real venus hardware.  The first is the original
# Lineage Recovery capture used by the upstream build.  The second was read as
# root from /sys/firmware/fdt on this project's Mi 11 while booted in its
# stock HyperOS OS2.0.6.0.UKBCNXM.  The third is the official Lineage Recovery
# 23.2 (20261209) runtime FDT; its hardware properties decode identically and
# patch 0225 binds the native GPU source to this exact capture.
CHECKED_CAPTURES = {
    (776903, "293dfa1058c1e5b11f707e5104aad2828e84944d15abae47172c2396b14ead90"),
    (804291, "820b6291e6eb16dc7ac60b194aa43e75d8f9248e07cbd7f4e7a161bc95520a74"),
    (807163, "d3ca16c2605349e20a65cc06976479f0740fa89351cfd2bc3e86f359e9880909"),
}
NODE = "venus-gmu-platform"
MAX_ADT_BYTES = 32 * 1024 * 1024


def require(value, message):
    if not value:
        raise ValueError(message)


def validate_adt(data):
    require(8 <= len(data) <= MAX_ADT_BYTES, "ADT size outside bounds")
    nodes = 0

    def walk(at, depth):
        nonlocal nodes
        nodes += 1
        require(depth <= 64 and nodes <= 4096, "ADT tree exceeds bounds")
        require(at + 8 <= len(data), "Truncated ADT node")
        props, children = struct.unpack_from("<II", data, at)
        require(props <= 256 and children <= 1024, "ADT count exceeds bounds")
        at += 8
        names = set()
        for _ in range(props):
            require(at + 36 <= len(data), "Truncated ADT property")
            name = data[at:at + 32].split(b"\0", 1)[0]
            require(name and name not in names, "Empty or duplicate ADT property")
            names.add(name)
            size = struct.unpack_from("<I", data, at + 32)[0] & 0x7fffffff
            at += 36
            require(size <= len(data) - at, "ADT property escapes input")
            at += (size + 3) & ~3
            require(at <= len(data), "Truncated ADT padding")
        for _ in range(children):
            at = walk(at, depth + 1)
        return at

    require(walk(0, 0) == len(data), "Trailing ADT data")


def build(original, native):
    capture = (len(native), hashlib.sha256(native).hexdigest())
    require(capture in CHECKED_CAPTURES,
            "Native DT is not one of the checked venus live captures")
    validate_adt(original)
    root, end = adt.parse(original)
    require(end == len(original) and adt.serialize(root) == original,
            "Input ADT is not byte-preserving under the canonical parser")
    require(all(child.name != NODE for child in root.children),
            "ADT already has a GMU platform source")
    source = adt.Node()
    source.props = [("name", 0, NODE.encode() + b"\0"),
                    ("native-dtb", 0, native)]
    root.children.append(source)
    result = adt.serialize(root)
    validate_adt(result)
    restored, end = adt.parse(result)
    require(end == len(result) and restored.children[-1].name == NODE,
            "New platform source failed roundtrip")
    require(restored.children[-1].prop("native-dtb") == native,
            "New native DT bytes differ")
    restored.children.pop()
    require(adt.serialize(restored) == original,
            "An original ADT field changed")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input_adt", type=Path)
    parser.add_argument("native_dtb", type=Path)
    parser.add_argument("output_adt", type=Path)
    args = parser.parse_args()
    require(args.input_adt.stat().st_size <= MAX_ADT_BYTES, "ADT too large")
    native_bytes = args.native_dtb.read_bytes()
    capture = (len(native_bytes), hashlib.sha256(native_bytes).hexdigest())
    require(capture in CHECKED_CAPTURES, "Native DT is not one of the checked venus live captures")
    original = args.input_adt.read_bytes()
    result = build(original, native_bytes)
    descriptor = os.open(args.output_adt, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(descriptor, "wb") as output:
        output.write(result)
        output.flush()
        os.fsync(output.fileno())
    require(args.output_adt.read_bytes() == result, "Output readback differs")
    print(json.dumps({"input_adt_sha256": hashlib.sha256(original).hexdigest(),
                      "output_adt_sha256": hashlib.sha256(result).hexdigest(),
                      "output_adt_bytes": len(result), "native_bytes": capture[0],
                      "native_sha256": capture[1],
                      "original_adt_preserved": True, "hardware_operations": 0}, indent=2))


if __name__ == "__main__":
    main()
