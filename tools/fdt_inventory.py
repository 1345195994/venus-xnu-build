#!/usr/bin/env python3
"""Read a Linux Flattened Device Tree and emit a safe hardware inventory.

The output is intentionally allow-listed. Device trees can contain serials,
MAC addresses and calibration data, so the default mode reports node paths and
hardware properties needed for a port while omitting arbitrary property bytes.
Use --all only on a copy that will stay outside git.
"""

from __future__ import annotations

import argparse
import json
import struct
from pathlib import Path
from typing import Any


FDT_MAGIC = 0xD00DFEED
FDT_BEGIN_NODE = 1
FDT_END_NODE = 2
FDT_PROP = 3
FDT_NOP = 4
FDT_END = 9

SAFE_NAMES = {
    "compatible",
    "model",
    "device_type",
    "status",
    "reg",
    "ranges",
    "interrupts",
    "interrupts-extended",
    "iommus",
    "#address-cells",
    "#size-cells",
    "#iommu-cells",
    "clock-frequency",
    "qcom,board-id",
    "qcom,msm-id",
    "qcom,pmic-id",
    "qcom,spmi-channel",
    "qcom,qup-id",
    "qcom,wrapper-core",
    "qcom,phy-type",
    "qcom,mem-size",
    "qcom,version",
    "linux,phandle",
    "phandle",
}


class FdtError(ValueError):
    pass


def align4(value: int) -> int:
    return (value + 3) & ~3


def read_u32(data: bytes, off: int) -> int:
    if off + 4 > len(data):
        raise FdtError(f"truncated FDT at 0x{off:x}")
    return struct.unpack_from(">I", data, off)[0]


def decode_value(name: str, raw: bytes, all_props: bool) -> Any:
    if name in {"compatible", "model", "device_type", "status"}:
        return [part.decode("utf-8", "replace") for part in raw.split(b"\0") if part]
    if len(raw) % 4 == 0 and len(raw) <= 4096:
        return [read_u32(raw, off) for off in range(0, len(raw), 4)]
    return {"hex": raw.hex(), "bytes": len(raw)}


def parse(path: Path, all_props: bool = False) -> dict[str, Any]:
    data = path.read_bytes()
    if len(data) < 40 or read_u32(data, 0) != FDT_MAGIC:
        raise FdtError(f"{path}: not a Linux FDT blob")
    totalsize = read_u32(data, 4)
    off_struct = read_u32(data, 8)
    off_strings = read_u32(data, 12)
    size_strings = read_u32(data, 32)
    size_struct = read_u32(data, 36)
    end_struct = off_struct + size_struct
    end_strings = off_strings + size_strings
    if totalsize > len(data) or end_struct > len(data) or end_strings > len(data):
        raise FdtError(f"{path}: invalid FDT bounds")

    strings = data[off_strings:end_strings]
    nodes: list[dict[str, Any]] = []
    stack: list[str] = []
    off = off_struct
    current: dict[str, Any] | None = None
    while off < end_struct:
        token = read_u32(data, off)
        off += 4
        if token == FDT_BEGIN_NODE:
            name_end = data.find(b"\0", off, end_struct)
            if name_end < 0:
                raise FdtError("unterminated node name")
            raw_name = data[off:name_end].decode("utf-8", "replace")
            off = align4(name_end + 1)
            name = raw_name or "/"
            stack.append(name)
            current = {"path": "/" + "/".join(x for x in stack if x != "/"), "props": {}}
            nodes.append(current)
        elif token == FDT_END_NODE:
            if not stack:
                raise FdtError("unexpected FDT_END_NODE")
            stack.pop()
            current = nodes[-1] if nodes and stack else None
        elif token == FDT_PROP:
            length = read_u32(data, off)
            nameoff = read_u32(data, off + 4)
            off += 8
            end = off + length
            if end > end_struct or nameoff >= len(strings):
                raise FdtError("invalid FDT property")
            name_end = strings.find(b"\0", nameoff)
            if name_end < 0:
                raise FdtError("unterminated FDT property name")
            name = strings[nameoff:name_end].decode("utf-8", "replace")
            raw = data[off:end]
            off = align4(end)
            if current is not None and (all_props or name in SAFE_NAMES):
                current["props"][name] = decode_value(name, raw, all_props)
        elif token == FDT_NOP:
            continue
        elif token == FDT_END:
            break
        else:
            raise FdtError(f"unknown FDT token {token} at 0x{off - 4:x}")

    return {
        "source": str(path),
        "totalsize": totalsize,
        "struct_size": size_struct,
        "strings_size": size_strings,
        "nodes": nodes,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dtb", type=Path)
    parser.add_argument("--json", action="store_true", help="emit JSON")
    parser.add_argument("--all", action="store_true", help="include non-allow-listed values")
    args = parser.parse_args()
    result = parse(args.dtb, all_props=args.all)
    if args.json:
        print(json.dumps(result, ensure_ascii=False, indent=2))
    else:
        for node in result["nodes"]:
            props = ", ".join(sorted(node["props"]))
            print(f"{node['path']}: {props}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
