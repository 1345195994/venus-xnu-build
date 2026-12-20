#!/bin/sh
set -eu
repo_dir=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
test_dir=$(mktemp -d "${TMPDIR:-/tmp}/venus-cpufreq-test.XXXXXX")
trap 'rm -rf "$test_dir"' EXIT
python3 "$repo_dir/tools/xnu-series-file.py" "$test_dir" bsd/dev/venus_cpufreq.c bsd/dev/venus_cpufreq.h
cp "$repo_dir/tools/tests/venus-cpufreq/venus_cpufreq_test_shim.h" "$test_dir/"
cp "$repo_dir/tools/tests/venus-cpufreq/test_driver.c" "$test_dir/"
clang -std=c11 -Wall -Wextra -Werror -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
    -DVENUS_CPUFREQ_HOST_TEST -I"$test_dir" "$test_dir/test_driver.c" -o "$test_dir/test_driver"
"$test_dir/test_driver"
