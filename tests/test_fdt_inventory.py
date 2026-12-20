#!/usr/bin/env python3
"""Small dependency-free regression test for the redacted FDT reader."""

import struct
import tempfile
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).parents[1] / "tools"))
import fdt_inventory  # noqa: E402


def make_fixture() -> bytes:
    strings = b"compatible\0model\0reg\0serial-number\0"

    def u32(value: int) -> bytes:
        return struct.pack(">I", value)

    def padded_name(value: str) -> bytes:
        raw = value.encode() + b"\0"
        return raw + b"\0" * (-len(raw) & 3)

    def prop(name: str, raw: bytes) -> bytes:
        nameoff = strings.index(name.encode() + b"\0")
        return u32(3) + u32(len(raw)) + u32(nameoff) + raw + b"\0" * (-len(raw) & 3)

    structure = bytearray()
    structure += u32(1) + padded_name("")
    structure += prop("compatible", b"qcom,sm8350\0xiaomi,venus\0")
    structure += prop("model", b"Xiaomi Mi 11\0")
    structure += prop("serial-number", b"must-be-omitted\0")
    structure += u32(1) + padded_name("ufs@1d84000")
    structure += prop("reg", struct.pack(">II", 0x1D84000, 0x3000))
    structure += u32(2) + u32(2) + u32(9)

    reserve = b"\0" * 16
    struct_off = 40 + len(reserve)
    strings_off = struct_off + len(structure)
    total = strings_off + len(strings)
    header = struct.pack(
        ">10I",
        fdt_inventory.FDT_MAGIC,
        total,
        struct_off,
        strings_off,
        40,
        17,
        16,
        0,
        len(strings),
        len(structure),
    )
    return header + reserve + structure + strings


def main() -> None:
    with tempfile.TemporaryDirectory() as temp:
        path = Path(temp) / "venus.dtb"
        path.write_bytes(make_fixture())
        result = fdt_inventory.parse(path)
    root = result["nodes"][0]
    assert root["props"]["compatible"] == ["qcom,sm8350", "xiaomi,venus"]
    assert "serial-number" not in root["props"]
    assert result["nodes"][1]["props"]["reg"] == [0x1D84000, 0x3000]
    print("fdt_inventory test: PASS")


if __name__ == "__main__":
    main()
