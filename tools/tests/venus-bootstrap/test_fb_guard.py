#!/usr/bin/env python3
"""Exercise the actual final-source Apollo DPU probe with fake MMIO only."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def probe_source(path):
    source = path.read_text()
    signature = "static void\nsweet_fb_probe("
    if source.count(signature) != 1:
        raise ValueError("expected exactly one sweet_fb_probe definition")
    start = source.index(signature)
    opening = source.index("{", start)
    depth = 1
    end = opening + 1
    # The current probe has no braces inside strings/comments. A truncation or
    # incompatible source change should fail compilation instead of passing.
    while depth and end < len(source):
        if source[end] == "{":
            depth += 1
        elif source[end] == "}":
            depth -= 1
        end += 1
    if depth:
        raise ValueError("unbalanced sweet_fb_probe definition")
    return source[start:end]


PRELUDE = r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
static uint32_t test_venus, test_level;
static bool has_venus, has_level;
static unsigned maps, sleeps;
static uint32_t fake_mdp[0x70000 / 4], fake_smmu[0x1000 / 4];
static int PE_parse_boot_argn(const char *name, void *out, int size) {
    assert(size == 4);
    if (!strcmp(name, "venus") && has_venus) {
        memcpy(out, &test_venus, 4); return 1;
    }
    if (!strcmp(name, "sweetfb_probe") && has_level) {
        memcpy(out, &test_level, 4); return 1;
    }
    return 0;
}
static void *ml_io_map(uint64_t address, uint64_t size) {
    ++maps;
    if (address == 0x0ae01000 && size == 0x70000) return fake_mdp;
    assert(address == 0x15000000 && size == 0x1000);
    return fake_smmu;
}
static void IOLog(const char *, ...) {}
static void IOSleep(unsigned ms) { assert(ms == 500); ++sleeps; }
'''

MAIN = r'''
int main() {
    unsigned cases = 0;
    for (auto venus : {1u, 2u, 0xffffffffu}) {
        for (int level = -1; level < 4; level++) {
            has_venus = true; test_venus = venus;
            has_level = level >= 0; test_level = level;
            maps = sleeps = 0;
            sweet_fb_probe(0xe2a00000);
            assert(maps == 0 && sleeps == 0);
            ++cases;
        }
    }
    for (bool present : {false, true}) {
        for (int level = -1; level < 4; level++) {
            has_venus = present; test_venus = 0;
            has_level = level >= 0; test_level = level;
            maps = sleeps = 0;
            sweet_fb_probe(0x9c000000);
            assert(maps == (level == 0 ? 0u : level >= 2 ? 2u : 1u));
            assert(sleeps == (level == 0 ? 0u : 1u));
            ++cases;
        }
    }
    printf("framebuffer probe gate: %u cases passed\n", cases);
}
'''


def main():
    if len(sys.argv) != 2:
        raise SystemExit("usage: test_fb_guard.py FINAL_SweetFramebuffer.cpp")
    probe = probe_source(Path(sys.argv[1]))
    with tempfile.TemporaryDirectory(prefix="venus-fb-guard-") as temp:
        source = Path(temp) / "test.cpp"
        binary = Path(temp) / "test"
        source.write_text(PRELUDE + probe + MAIN)
        subprocess.run([
            os.environ.get("CXX", "clang++"), "-std=c++11", "-Wall", "-Wextra", "-Werror",
            "-fsanitize=address,undefined", str(source), "-o", str(binary),
        ], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
