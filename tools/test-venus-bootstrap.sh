#!/usr/bin/env bash
# Host-only tests of boot metadata, legacy hardware guards and shim tables.
set -euo pipefail
if [ "$#" -gt 1 ]; then
  echo 'usage: test-venus-bootstrap.sh [FINAL_XNU_SOURCE_DIRECTORY]' >&2
  exit 2
fi
repo_dir="$(cd "$(dirname "$0")/.." && pwd)"
test_dir="$(mktemp -d "${TMPDIR:-/tmp}/venus-bootstrap-test.XXXXXX")"
trap 'rm -rf "$test_dir"' EXIT
test_sources="$repo_dir/tools/tests/venus-bootstrap"
python3 "$repo_dir/tools/xnu-series-file.py" "$test_dir" \
  bsd/dev/venus_bootstrap.c iokit/Kernel/arm/SweetFramebuffer.cpp
flags=(-std=c11 -Wall -Wextra -Werror -g -O1
       -fsanitize=address,undefined -fno-omit-frame-pointer)
clang "${flags[@]}" -DV174_HOST_TEST -I"$test_sources" \
  "$test_sources/test_bootstrap.c" "$test_dir/venus_bootstrap.c" \
  -o "$test_dir/test_bootstrap"
"$test_dir/test_bootstrap"
python3 "$test_sources/test_usb_guard.py"
python3 "$test_sources/test_fb_guard.py" "$test_dir/SweetFramebuffer.cpp"
clang "${flags[@]}" -I"$repo_dir/shim" \
  "$test_sources/test_mmu.c" -o "$test_dir/test_mmu"
"$test_dir/test_mmu"
python3 "$test_sources/test_loader.py" "$repo_dir/shim/loader.c"
if [ "$#" -eq 1 ]; then
  python3 "$test_sources/test_early_console.py" "$1"
else
  echo 'early XNU integration: not checked (pass the final XNU source directory)'
fi
