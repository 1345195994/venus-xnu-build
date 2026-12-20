#!/usr/bin/env python3
"""Add this phone's checked GMU bytes to a new ADT; never writes the device.

Usage: venus-add-gmu-firmware.py INPUT_ADT A660_GMU_BIN OUTPUT_ADT
The firmware stays outside git. All pre-existing ADT data is preserved.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import struct

import adt

GMU_BYTES = 55256
GMU_SHA256 = "6bb9360a1601253a86ee3ae1b9b916f5f1832a72d55e9b8573567f1740c94e2b"
NODE = "venus-gmu-firmware"
MAX_ADT_BYTES = 32 * 1024 * 1024


def require(value, message):
    if not value:
        raise ValueError(message)


def validate_adt(data):
    """Bounds-check before using the project's canonical ADT parser."""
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


def build(original, firmware):
    require(len(firmware) == GMU_BYTES, "Wrong GMU file length")
    require(hashlib.sha256(firmware).hexdigest() == GMU_SHA256,
            "GMU file is not this phone's checked LP source")
    validate_adt(original)
    root, end = adt.parse(original)
    require(end == len(original) and adt.serialize(root) == original,
            "Input ADT is not byte-preserving under the canonical parser")
    require(all(child.name != NODE for child in root.children),
            "ADT already has a GMU firmware source")
    source = adt.Node()
    source.props = [("name", 0, NODE.encode() + b"\0"),
                    ("a660-gmu", 0, firmware)]
    root.children.append(source)
    result = adt.serialize(root)
    validate_adt(result)
    restored, end = adt.parse(result)
    require(end == len(result) and restored.children[-1].name == NODE,
            "New source failed roundtrip")
    require(restored.children[-1].prop("a660-gmu") == firmware,
            "New source bytes differ")
    restored.children.pop()
    require(adt.serialize(restored) == original,
            "An original ADT field changed")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input_adt", type=Path)
    parser.add_argument("firmware", type=Path)
    parser.add_argument("output_adt", type=Path)
    args = parser.parse_args()
    require(args.input_adt.stat().st_size <= MAX_ADT_BYTES, "ADT too large")
    require(args.firmware.stat().st_size == GMU_BYTES, "Wrong GMU file length")
    original = args.input_adt.read_bytes()
    result = build(original, args.firmware.read_bytes())
    # Existing artifacts are never truncated, including a path alias to input.
    descriptor = os.open(args.output_adt, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(descriptor, "wb") as output:
        output.write(result)
        output.flush()
        os.fsync(output.fileno())
    require(args.output_adt.read_bytes() == result, "Output readback differs")
    print(json.dumps({"input_adt_sha256": hashlib.sha256(original).hexdigest(),
                      "output_adt_sha256": hashlib.sha256(result).hexdigest(),
                      "output_adt_bytes": len(result),
                      "gmu_bytes": GMU_BYTES, "gmu_sha256": GMU_SHA256,
                      "original_adt_preserved": True, "hardware_operations": 0},
                     indent=2))


if __name__ == "__main__":
    main()
