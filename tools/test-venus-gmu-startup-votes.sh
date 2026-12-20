#!/bin/bash
# Host-only HFI startup vote state-machine tests. No device access or MMIO.
set -euo pipefail
repo_dir="$(cd "$(dirname "$0")/.." && pwd)"
test_dir="$(mktemp -d "${TMPDIR:-/tmp}/venus-gmu-startup-votes.XXXXXX")"
trap 'rm -rf "$test_dir"' EXIT
python3 "$repo_dir/tools/xnu-series-file.py" "$test_dir" \
  bsd/dev/venus_gpu/venus_gmu_startup_votes.c \
  bsd/dev/venus_gpu/venus_gmu_startup_votes.h \
  bsd/dev/venus_gpu_votes/venus_gmu_votes.c \
  bsd/dev/venus_gpu_votes/venus_gmu_votes.h \
  bsd/dev/venus_gpu_votes/venus_gmu_votes_profile.inc \
  bsd/dev/venus_gpu/venus_hfi_v2.c \
  bsd/dev/venus_gpu/venus_hfi_v2.h \
  bsd/dev/venus_gpu_resources.h >/dev/null
mkdir -p "$test_dir/dev/venus_gpu" "$test_dir/dev/venus_gpu_votes"
ln -s "$test_dir/venus_gpu_resources.h" "$test_dir/dev/venus_gpu_resources.h"
ln -s "$test_dir/venus_hfi_v2.h" "$test_dir/dev/venus_gpu/venus_hfi_v2.h"
ln -s "$test_dir/venus_gmu_startup_votes.h" "$test_dir/dev/venus_gpu/venus_gmu_startup_votes.h"
ln -s "$test_dir/venus_gmu_votes.h" "$test_dir/dev/venus_gpu_votes/venus_gmu_votes.h"
flags=(-std=c11 -Wall -Wextra -Werror -g -O1
       -fsanitize=address,undefined -fno-omit-frame-pointer
       -I"$test_dir" -I"$test_dir/dev")
clang "${flags[@]}" \
  "$repo_dir/tools/tests/venus-gmu-startup-votes/test_startup_votes.c" \
  "$test_dir/venus_gmu_startup_votes.c" \
  "$test_dir/venus_gmu_votes.c" \
  "$test_dir/venus_hfi_v2.c" \
  -o "$test_dir/test_startup_votes"
"$test_dir/test_startup_votes"
