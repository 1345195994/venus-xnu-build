#!/usr/bin/env python3
"""Execute the actual loader's header checks and complete segment loops.

Usage: test_loader.py FINAL_shim_loader.c
Only physical copy/zero and console calls are replaced by the host harness.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def through_return(source, start, message):
    opening = source.index(start)
    ending = source.index(f'return "{message}";', opening) + len(f'return "{message}";')
    return source[opening:ending]


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    source = Path(sys.argv[1]).read_text()
    structures = source[source.index("struct payload_seg {"):source.index("/* pexpert/pexpert/arm64/boot.h")]
    header = through_return(source, "\tif (payload_size < sizeof(*p)", "bad payload header")
    memory = through_return(source, "\tif (p->phys_base + p->mem_size", "bad payload memory")
    start = source.index("\t/* Validate every descriptor before the first destination write.")
    end = source.index('\tcon_hex2("SEGS",', start)
    loops = source[start:end]
    assert loops.count("for (uint32_t i = 0; i < p->nsegs; i++)") == 2
    wrapper = structures + "\nstatic const char *run_payload(const struct payload *p, uint64_t payload_size)\n{\n"
    wrapper += header + "\n\tuint64_t pa_of_va_base = p->phys_base - p->virt_base;\n" + memory + "\n"
    wrapper += loops + "\n\treturn NULL;\n}\n"
    with tempfile.TemporaryDirectory(prefix="venus-loader-contract-") as directory:
        temp = Path(directory)
        (temp / "loader_under_test.c").write_text(wrapper)
        binary = temp / "test"
        subprocess.run([
            os.environ.get("CC", "clang"), "-std=c11", "-Wall", "-Wextra", "-Werror",
            "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-I" + str(temp),
            str(Path(__file__).with_suffix(".c")), "-o", str(binary),
        ], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
