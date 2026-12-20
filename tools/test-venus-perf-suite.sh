#!/bin/bash
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
TMP=$(mktemp -d "${TMPDIR:-/tmp}/venus-perf-test.XXXXXX")
trap 'rm -rf "$TMP"' EXIT

python3 "$ROOT/tools/xnu-series-file.py" "$TMP" \
    iokit/Kernel/arm/hid/SweetTouchGeometry.h \
    bsd/dev/venus_cpufreq.h \
    bsd/dev/venus_cpufreq.c \
    bsd/dev/venus_gpu_resources.h \
    bsd/dev/venus_gpu/venus_gpu_descriptor.h \
    bsd/dev/venus_gpu/venus_gpu_fw.h \
    bsd/dev/venus_gpu/venus_hfi_v2.h \
    bsd/dev/venus_gpu/venus_gmu_contract.h \
    bsd/dev/venus_gpu/venus_gmu_startup_votes.h \
    bsd/dev/venus_gpu_votes/venus_gmu_votes.h \
    bsd/dev/venus_gpu/venus_gmu_p2.h \
    bsd/dev/venus_gpu/venus_gmu_power.h \
    bsd/dev/venus_gpu/venus_gmu_dependencies.h \
    bsd/dev/venus_gpu/venus_gmu_dependencies.c

mkdir -p "$TMP/dev/venus_gpu" "$TMP/dev/venus_gpu_votes"
ln -sf "$TMP/venus_gpu_resources.h" "$TMP/dev/venus_gpu_resources.h"
ln -sf "$TMP/venus_gpu_descriptor.h" "$TMP/dev/venus_gpu/venus_gpu_descriptor.h"
ln -sf "$TMP/venus_gpu_fw.h" "$TMP/dev/venus_gpu/venus_gpu_fw.h"
ln -sf "$TMP/venus_hfi_v2.h" "$TMP/dev/venus_gpu/venus_hfi_v2.h"
ln -sf "$TMP/venus_gmu_contract.h" "$TMP/dev/venus_gpu/venus_gmu_contract.h"
ln -sf "$TMP/venus_gmu_startup_votes.h" "$TMP/dev/venus_gpu/venus_gmu_startup_votes.h"
ln -sf "$TMP/venus_gmu_votes.h" "$TMP/dev/venus_gpu_votes/venus_gmu_votes.h"
ln -sf "$TMP/venus_gmu_p2.h" "$TMP/dev/venus_gpu/venus_gmu_p2.h"
ln -sf "$TMP/venus_gmu_power.h" "$TMP/dev/venus_gpu/venus_gmu_power.h"
ln -sf "$TMP/venus_gmu_dependencies.h" "$TMP/dev/venus_gpu/venus_gmu_dependencies.h"

cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -DVENUS_CPUFREQ_HOST_TEST \
    -I"$TMP" -I"$ROOT/tools/tests/venus-cpufreq" \
    "$ROOT/tools/tests/venus-perf/test_perf.c" \
    "$TMP/venus_gmu_dependencies.c" \
    -o "$TMP/test_perf"
"$TMP/test_perf"
