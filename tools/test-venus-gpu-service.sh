#!/bin/bash
# Host-only capability and IOVA contract tests. No device access or MMIO.
set -euo pipefail
repo_dir="$(cd "$(dirname "$0")/.." && pwd)"
service_test_dir="$(mktemp -d "${TMPDIR:-/tmp}/venus-gpu-service-test.XXXXXX")"
trap 'rm -rf "$service_test_dir"' EXIT
python3 "$repo_dir/tools/xnu-series-file.py" "$service_test_dir" \
  bsd/dev/venus_gpu/venus_gpu_descriptor.c \
  bsd/dev/venus_gpu/venus_gpu_descriptor.h \
  bsd/dev/venus_gpu/venus_gpu_service.c \
  bsd/dev/venus_gpu/venus_gpu_service.h
flags=(-std=c11 -Wall -Wextra -Werror -g -O1
       -fsanitize=address,undefined -fno-omit-frame-pointer
       -I"$service_test_dir")
clang "${flags[@]}" \
  "$repo_dir/tools/tests/venus-gpu-service/test_service.c" \
  "$service_test_dir/venus_gpu_service.c" \
  "$service_test_dir/venus_gpu_descriptor.c" \
  -o "$service_test_dir/test_service"
"$service_test_dir/test_service"
