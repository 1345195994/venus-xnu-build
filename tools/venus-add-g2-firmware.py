#!/usr/bin/env python3
"""Add this phone's checked Adreno 660 SQE and ZAP firmware bytes to a new ADT.

Usage: venus-add-g2-firmware.py INPUT_ADT SQE_FW ZAP_MDT ZAP_B02 OUTPUT_ADT
The firmware stays outside git. All pre-existing ADT data is preserved.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import struct

import adt

SQE_BYTES = 40496
SQE_SHA256 = "f911a4badf7b56719cb130492bc39f9edb85335f54e8b4983b5c67eb9e6204bb"
ZAP_MDT_BYTES = 6860
ZAP_MDT_SHA256 = "d2cb87cfcfcb05fc03575fde71719076042584fda0cfc593b193e8f14b99eb44"
ZAP_B02_BYTES = 1976
ZAP_B02_SHA256 = "1a5fdbf458ea547c5459b301ab577a83461797b77bde9501fb48fc62d2d5f185"
NODE = "venus-gpu-g2-firmware"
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


def build(original, sqe, zap_mdt, zap_b02):
    require(len(sqe) == SQE_BYTES, "Wrong a660_sqe.fw length")
    require(hashlib.sha256(sqe).hexdigest() == SQE_SHA256, "a660_sqe.fw SHA-256 mismatch")
    require(len(zap_mdt) == ZAP_MDT_BYTES, "Wrong a660_zap.mdt length")
    require(hashlib.sha256(zap_mdt).hexdigest() == ZAP_MDT_SHA256, "a660_zap.mdt SHA-256 mismatch")
    require(len(zap_b02) == ZAP_B02_BYTES, "Wrong a660_zap.b02 length")
    require(hashlib.sha256(zap_b02).hexdigest() == ZAP_B02_SHA256, "a660_zap.b02 SHA-256 mismatch")
    validate_adt(original)
    root, end = adt.parse(original)
    require(end == len(original) and adt.serialize(root) == original,
            "Input ADT is not byte-preserving under the canonical parser")
    require(all(child.name != NODE for child in root.children),
            "ADT already has a G2 firmware source")
    source = adt.Node()
    source.props = [
        ("name", 0, NODE.encode() + b"\0"),
        ("a660-sqe", 0, sqe),
        ("a660-zap-mdt", 0, zap_mdt),
        ("a660-zap-b02", 0, zap_b02),
    ]
    root.children.append(source)
    result = adt.serialize(root)
    validate_adt(result)
    restored, end = adt.parse(result)
    require(end == len(result) and restored.children[-1].name == NODE,
            "New source failed roundtrip")
    require(restored.children[-1].prop("a660-sqe") == sqe, "SQE bytes differ")
    require(restored.children[-1].prop("a660-zap-mdt") == zap_mdt, "ZAP MDT bytes differ")
    require(restored.children[-1].prop("a660-zap-b02") == zap_b02, "ZAP B02 bytes differ")
    restored.children.pop()
    require(adt.serialize(restored) == original, "An original ADT field changed")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input_adt", type=Path)
    parser.add_argument("sqe", type=Path)
    parser.add_argument("zap_mdt", type=Path)
    parser.add_argument("zap_b02", type=Path)
    parser.add_argument("output_adt", type=Path)
    args = parser.parse_args()
    original = args.input_adt.read_bytes()
    result = build(
        original,
        args.sqe.read_bytes(),
        args.zap_mdt.read_bytes(),
        args.zap_b02.read_bytes(),
    )
    args.output_adt.parent.mkdir(parents=True, exist_ok=True)
    descriptor = os.open(args.output_adt, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(descriptor, "wb") as output:
        output.write(result)
        output.flush()
        os.fsync(output.fileno())
    require(args.output_adt.read_bytes() == result, "Output readback differs")
    print(json.dumps({
        "input_adt_sha256": hashlib.sha256(original).hexdigest(),
        "output_adt_sha256": hashlib.sha256(result).hexdigest(),
        "output_adt_bytes": len(result),
        "sqe_bytes": SQE_BYTES,
        "zap_mdt_bytes": ZAP_MDT_BYTES,
        "zap_b02_bytes": ZAP_B02_BYTES,
        "original_adt_preserved": True,
        "hardware_operations": 0,
    }, indent=2))


if __name__ == "__main__":
    main()
