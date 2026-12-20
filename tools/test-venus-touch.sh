#!/bin/bash
# Host protocol/geometry tests. These do not validate physical touch hardware.
set -euo pipefail
repo_dir="$(cd "$(dirname "$0")/.." && pwd)"
venus_test_dir="$(mktemp -d "${TMPDIR:-/tmp}/venus-touch-test.XXXXXX")"
trap 'rm -rf "$venus_test_dir"' EXIT
fixtures="$repo_dir/tools/tests/venus-touch"
python3 "$repo_dir/tools/xnu-series-file.py" "$venus_test_dir" \
  bsd/dev/sweet_rpmh.c bsd/dev/venus_touch.c bsd/dev/venus_fts_events.c bsd/dev/venus_fts_events.h \
  iokit/Kernel/arm/hid/SweetTouchGeometry.h
python3 "$fixtures/stage_rpmh_dependencies.py" "$venus_test_dir"

flags=(-std=c11 -Wall -Wextra -Werror -g -O1
       -fsanitize=address,undefined -fno-omit-frame-pointer
       -I"$venus_test_dir" -I"$venus_test_dir/dev" -I"$fixtures")
clang "${flags[@]}" "$fixtures/test_geometry.c" -o "$venus_test_dir/geometry"
"$venus_test_dir/geometry"
clang "${flags[@]}" "$fixtures/test_fts_events.c" \
  "$venus_test_dir/venus_fts_events.c" -o "$venus_test_dir/events"
"$venus_test_dir/events"
clang "${flags[@]}" "$fixtures/test_venus_touch.c" \
  "$venus_test_dir/venus_fts_events.c" -o "$venus_test_dir/transport"
"$venus_test_dir/transport" > "$venus_test_dir/transport.log"
tail -n 1 "$venus_test_dir/transport.log"

# Compile the complete current RPMh source, including its newer GMU owner.
# Unexercised external GMU dependencies are aborting tripwires, not ready mocks.
clang "${flags[@]}" "$fixtures/test_venus_rpmh.c" \
  "$fixtures/venus_rpmh_gmu_test_stubs.c" -o "$venus_test_dir/rpmh"
"$venus_test_dir/rpmh" > "$venus_test_dir/rpmh.log"
tail -n 1 "$venus_test_dir/rpmh.log"
