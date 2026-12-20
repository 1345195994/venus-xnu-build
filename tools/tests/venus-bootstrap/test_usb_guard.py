#!/usr/bin/env python3
"""Exercise the actual USB probe prologue without compiling its MMIO body.

The final patch-series source is reconstructed on the host. Its complete
function prologue, up to the first ml_io_map statement, is compiled unchanged;
the hardware body is replaced with a counter. This is a gate test, not a full
XNU translation-unit build or evidence of device USB support.
"""

from __future__ import annotations

import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[3]


def without_comments(source: str) -> str:
    """Remove C comments while preserving string and character literals."""
    pattern = r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*.*?\*/|//[^\n]*'
    return re.sub(
        pattern,
        lambda match: " " if match[0].startswith(("/*", "//")) else match[0],
        source,
        flags=re.S,
    )


def extract_prologue(source: str) -> tuple[str, str]:
    definitions = list(re.finditer(r"\bvoid\s+sweet_usb_probe\s*\(\s*void\s*\)\s*\{", source))
    if len(definitions) != 1:
        raise ValueError("expected exactly one sweet_usb_probe definition")
    begin = definitions[0].end()
    first_map = source.find("ml_io_map(", begin)
    if first_map < 0:
        raise ValueError("USB source no longer has the expected MMIO boundary")
    line_begin = source.rfind("\n", begin, first_map) + 1
    boundary = source[line_begin:first_map]
    if not re.fullmatch(r"\s*vm_offset_t\s+\w+\s*=\s*", boundary):
        raise ValueError("first ml_io_map is not a standalone declaration boundary")
    prologue = source[begin:line_begin]
    clean = without_comments(prologue)
    # The extracted region must end at function scope, rather than within a
    # conditional that would be silently closed by the test's replacement.
    if clean.count("{") != clean.count("}"):
        raise ValueError("prologue does not end at function scope")
    guard = re.search(r"\bif\s*\(\s*venus\s*\)\s*\{\s*return\s*;\s*\}", clean)
    if guard is None:
        raise ValueError("missing unconditional Venus return before MMIO")
    # No peripheral helper, mapper, inline assembly or direct volatile access
    # may precede the boundary. Only boot-argument parsing is needed here.
    calls = set(re.findall(r"\b([A-Za-z_]\w*)\s*\(", clean))
    unexpected = calls - {"if", "sizeof", "PE_parse_boot_argn"}
    if unexpected or re.search(r"\b(?:volatile|__asm__|asm)\b", clean):
        raise ValueError(f"unexpected operation before MMIO boundary: {sorted(unexpected)}")
    array = re.search(
        r"static\s+const\s+struct\s*\{[^}]*\}\s+usb_cbcr\[\]\s*=\s*\{.*?^\};",
        source,
        re.S | re.M,
    )
    if array is None:
        raise ValueError("cannot recover legacy usb_cbcr declaration")
    return prologue, array[0]


HARNESS = r'''
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct arg { const char *name; bool present; uint32_t value; };
static struct arg args[3];
static unsigned mmio_boundary_count, sweetusb_parse_count, venususb_parse_count;

static bool PE_parse_boot_argn(const char *name, void *value, int size)
{
    if (!strcmp(name, "sweetusb")) sweetusb_parse_count++;
    if (!strcmp(name, "venususb")) venususb_parse_count++;
    if (size != (int)sizeof(uint32_t)) abort();
    for (unsigned i = 0; i < 3; i++) {
        if (!strcmp(args[i].name, name) && args[i].present) {
            memcpy(value, &args[i].value, sizeof(uint32_t));
            return true;
        }
    }
    return false;
}

/* ACTUAL_ARRAY */

static void sweet_usb_probe(void)
{
/* ACTUAL_PROLOGUE */
    /* Replaces the whole MMIO body; reaching this point is the observation. */
    mmio_boundary_count++;
}

static unsigned cases;
static void check(bool venus_present, uint32_t venus, bool usb_present,
    uint32_t usb, bool sweet_present, uint32_t sweet)
{
    args[0] = (struct arg){"venus", venus_present, venus};
    args[1] = (struct arg){"venususb", usb_present, usb};
    args[2] = (struct arg){"sweetusb", sweet_present, sweet};
    mmio_boundary_count = sweetusb_parse_count = venususb_parse_count = 0;
    sweet_usb_probe();
    bool is_venus = venus_present && venus != 0;
    unsigned expected = !is_venus && (!sweet_present || sweet != 0);
    if (mmio_boundary_count != expected || venususb_parse_count != 0 ||
        sweetusb_parse_count != (unsigned)!is_venus) {
        fprintf(stderr, "USB gate failure: venus=%d/%u venususb=%d/%u "
            "sweetusb=%d/%u boundary=%u expected=%u parses=%u/%u\n",
            venus_present, venus, usb_present, usb, sweet_present, sweet,
            mmio_boundary_count, expected, sweetusb_parse_count, venususb_parse_count);
        exit(1);
    }
    cases++;
}

int main(void)
{
    const uint32_t values[] = {0, 1, 2, 3, UINT32_C(0x80000000), UINT32_MAX};
    /* The original declaration supplies sizeof() in the unchanged prologue;
     * keep a normal reference so Clang does not flag it as unneeded. */
    if (usb_cbcr[0].name == NULL) abort();
    /* Include absent arguments and signed/extreme representations. Venus
     * must win even with an explicit request for the old writable mode. */
    for (unsigned vp = 0; vp < 2; vp++)
        for (unsigned vi = 0; vi < sizeof(values) / sizeof(values[0]); vi++)
            for (unsigned up = 0; up < 2; up++)
                for (unsigned ui = 0; ui < sizeof(values) / sizeof(values[0]); ui++)
                    for (unsigned sp = 0; sp < 2; sp++)
                        for (unsigned si = 0; si < sizeof(values) / sizeof(values[0]); si++)
                            check(vp, values[vi], up, values[ui], sp, values[si]);
    printf("USB prologue: %u host-only gate cases passed; hardware body not executed\n", cases);
    return 0;
}
'''


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="venus-usb-guard-") as directory:
        output = Path(directory)
        subprocess.run(
            [sys.executable, str(ROOT / "tools/xnu-series-file.py"), str(output), "bsd/dev/sweet_usb.c"],
            check=True,
            stdout=subprocess.PIPE,
            text=True,
        )
        prologue, array = extract_prologue((output / "sweet_usb.c").read_text())
        harness = HARNESS.replace("/* ACTUAL_ARRAY */", array).replace("/* ACTUAL_PROLOGUE */", prologue)
        test_source = output / "test_usb_guard.c"
        test_source.write_text(harness)
        compiler = shlex.split(os.environ.get("CC", "clang"))
        subprocess.run(
            compiler + [
                "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-variable",
                "-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
                str(test_source), "-o", str(output / "test_usb_guard"),
            ],
            check=True,
        )
        subprocess.run([str(output / "test_usb_guard")], check=True)
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (ValueError, subprocess.CalledProcessError) as error:
        print(f"USB guard test failed: {error}", file=sys.stderr)
        raise SystemExit(1)
