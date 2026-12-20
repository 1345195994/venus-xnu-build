#!/usr/bin/env python3
"""Test reconstructed final XNU early-console source, never physical memory.

Usage: test_early_console.py FINAL_XNU_SOURCE_DIRECTORY
The source directory must contain the final six files changed by patch 0175.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def function(source, signature):
    assert source.count(signature) == 1, signature
    start = source.index(signature)
    end = source.index("{", start) + 1
    depth = 1
    while depth:
        assert end < len(source), "unbalanced function"
        if source[end] == "{":
            depth += 1
        elif source[end] == "}":
            depth -= 1
        end += 1
    return source[start:end]


def host_barriers(source):
    return source.replace('__asm__ volatile("dsb sy" ::: "memory");', '(void)0;').replace(
        '__asm__ volatile("dsb ishst" ::: "memory");', '(void)0;')


def check_integration(root):
    start = (root / "osfmk/arm64/start.s").read_text()
    gen = (root / "osfmk/arm64/genassym.c").read_text()
    init = (root / "osfmk/arm/arm_init.c").read_text()
    assert "Lsweet_mark_row" not in start and "Lsweet_mark_pixel" not in start
    assert "Stage 0: white" not in start
    assert init.index("sweet_early_configure(&args->Video)") < init.index("sweet_early_mark(1,")
    assert init.index("sweet_early_mark(1,") < init.index("PE_init_platform(FALSE, args)")
    guard = start[start.index("\tldr\t\tx10, [x20, BA_VIDEO_BASEADDR]"):start.index("Lsweet_skip_legacy_fb:")]
    fields = [
        ("BASEADDR", "v_baseAddr", 0x9c000000), ("DISPLAY", "v_display", 1),
        ("ROWBYTES", "v_rowBytes", 4320), ("WIDTH", "v_width", 1080),
        ("HEIGHT", "v_height", 2400), ("DEPTH", "v_depth", 32),
    ]
    # Verify all assembly offsets are generated from the actual types, not
    # manually copied numeric offsets, and each comparison precedes the PTE store.
    before_store = guard[:guard.index("\tstr\t\tx11, [x13, x12, lsl #TTE_SHIFT]")]
    for name, field, _ in fields:
        expr = f'DECLARE("BA_VIDEO_{name}", offsetof(struct boot_args, Video) + offsetof(Boot_Video, {field}));'
        assert expr in gen
        assert before_store.count(f"[x20, BA_VIDEO_{name}]") == 1
    assert before_store.count("b.ne\tLsweet_skip_legacy_fb") == 6

    # Execute the actual six assembly comparisons with a tiny strict interpreter.
    # Unsupported syntax fails the test; the real assembler is checked separately.
    checks = before_store[:before_store.index("\t/*\n\t * Splash framebuffer")]
    instructions = [line.strip() for line in checks.splitlines() if line.strip()]
    expected = {"BA_VIDEO_" + name: value for name, _, value in fields}

    def allowed(values):
        registers = {}
        equal = False
        for instruction in instructions:
            load = re.fullmatch(r"ldr\s+(x\d+), \[x20, (BA_VIDEO_\w+)\]", instruction)
            move = re.fullmatch(r"(?:MOV64|mov)\s+(x\d+), #?(0x[0-9a-f]+|\d+)", instruction)
            compare = re.fullmatch(r"cmp\s+(x\d+), (x\d+|#\d+)", instruction)
            if load:
                registers[load[1]] = values[load[2]]
            elif move:
                registers[move[1]] = int(move[2], 0)
            elif compare:
                rhs = registers[compare[2]] if compare[2].startswith("x") else int(compare[2][1:])
                equal = registers[compare[1]] == rhs
            elif instruction == "b.ne\tLsweet_skip_legacy_fb":
                if not equal:
                    return False
            else:
                raise AssertionError("unmodeled assembly instruction: " + instruction)
        return True

    assert allowed(expected)
    count = 1
    for field, original in expected.items():
        for value in {0, 1, original - 1, original + 1, (1 << 64) - 1} - {original}:
            candidate = dict(expected, **{field: value})
            assert not allowed(candidate), (field, value)
            count += 1
    venus = dict(zip(expected, [0xe2a00000, 1, 5760, 1440, 3200, 32]))
    assert not allowed(venus)
    print(f"early-console assembly gate: {count + 1} metadata cases and call-order checks passed")


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    root = Path(sys.argv[1])
    check_integration(root)
    console = (root / "osfmk/arm64/sweet_early.c").read_text()
    # Kernel types/calls are replaced by host declarations in the C harness.
    console = re.sub(r"^#include[^\n]*\n", "", console, flags=re.M)
    mapping = function((root / "osfmk/arm64/arm_vm_init.c").read_text(), "static void\nsweet_early_map_final(void)")
    with tempfile.TemporaryDirectory(prefix="venus-early-console-") as directory:
        temp = Path(directory)
        (temp / "sweet_early_under_test.c").write_text(host_barriers(console))
        (temp / "sweet_early_map_under_test.c").write_text(host_barriers(mapping))
        binary = temp / "test"
        subprocess.run([
            os.environ.get("CC", "clang"), "-std=c11", "-Wall", "-Wextra", "-Werror",
            "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-DSWEET", "-I" + str(temp),
            str(Path(__file__).with_suffix(".c")), "-o", str(binary),
        ], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
