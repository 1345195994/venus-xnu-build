#!/usr/bin/env bash
# Build the freestanding venus diagnostic shim with Homebrew LLVM.
#
# This produces an ELF and raw AArch64 Image only.  It deliberately does not
# make a boot.img: the tree still has no stock venus DTB/payload suitable for
# an iOS boot, so this output is a host-validated diagnostic artifact.
set -euo pipefail

here=$(cd "$(dirname "$0")/.." && pwd)
out=${1:-$here/out-clang-venus}
mkdir -p "$out"

llvm_prefix=${LLVM_PREFIX:-}
if [ -z "$llvm_prefix" ] && command -v brew >/dev/null 2>&1; then
	llvm_prefix=$(brew --prefix llvm 2>/dev/null || true)
fi
if [ -z "$llvm_prefix" ]; then
	llvm_prefix=$(dirname "$(command -v clang)")/..
fi

cc=${CC:-$llvm_prefix/bin/clang}
objcopy=${OBJCOPY:-$llvm_prefix/bin/llvm-objcopy}
nm=${NM:-$llvm_prefix/bin/llvm-nm}
readelf=${READELF:-$llvm_prefix/bin/llvm-readelf}
size_tool=${SIZE:-$llvm_prefix/bin/llvm-size}

lld=${LLD:-}
if [ -z "$lld" ] && command -v brew >/dev/null 2>&1; then
	lld_prefix=$(brew --prefix lld 2>/dev/null || true)
	[ -n "$lld_prefix" ] && lld=$lld_prefix/bin/ld.lld
fi
[ -n "$lld" ] || lld=$(command -v ld.lld 2>/dev/null || true)

for tool in "$cc" "$objcopy" "$nm" "$readelf" "$size_tool" "$lld"; do
	[ -x "$tool" ] || { echo "build-clang.sh: missing executable: $tool" >&2; exit 1; }
done

target_flags=(
	--target=aarch64-none-elf
	-O2 -ffreestanding -nostdlib -fno-pic -DNDEBUG -fno-jump-tables
	-mgeneral-regs-only -mstrict-align -fno-stack-protector
	-Wall -Wextra
)
# Optional extra flags, e.g. SHIM_CFLAGS=-DSHIM_HANDOFF_ONLY
if [ -n "${SHIM_CFLAGS:-}" ]; then
	# shellcheck disable=SC2206
	read -r -a extra_flags <<< "$SHIM_CFLAGS"
	target_flags+=("${extra_flags[@]}")
fi
sources=(start.S shim.c console.c mmu.c fdt.c loader.c ufs.c tinflate.c)
objects=()

for source in "${sources[@]}"; do
	object=$out/${source%.*}.o
	"$cc" "${target_flags[@]}" -I"$here/shim" -c "$here/shim/$source" -o "$object"
	objects+=("$object")
done

# ABL may place the Image at a different address.  C objects therefore must
# not contain absolute 64-bit pointers.  start.S is the one intentional
# exception: its Linux Image header records _end as image_size.
abs=0
for object in "${objects[@]}"; do
	[ "${object##*/}" = start.o ] && continue
	count=$("$readelf" -r "$object" | grep -c 'R_AARCH64_ABS64' || true)
	abs=$((abs + count))
done
[ "$abs" -eq 0 ] || {
	echo "build-clang.sh: $abs absolute relocations in C objects" >&2
	exit 1
}

elf=$out/shim.elf
image=$out/Image
"$cc" "${target_flags[@]}" -static --ld-path="$lld" \
	-Wl,-T,"$here/shim/shim.ld" -Wl,--build-id=none -Wl,-N \
	"${objects[@]}" -o "$elf"
"$objcopy" -O binary "$elf" "$image"

end_hex=$("$nm" "$elf" | awk '$3 == "_end" { print $1; exit }')
[ -n "$end_hex" ] || { echo "build-clang.sh: _end is missing" >&2; exit 1; }
end=$((16#$end_hex))
truncate -s "$end" "$image"

undefined=$("$nm" -u "$elf" | wc -l | tr -d ' ')
[ "$undefined" -eq 0 ] || {
	echo "build-clang.sh: unresolved symbols in $elf" >&2
	"$nm" -u "$elf" >&2
	exit 1
}

# The existing host renderer remains a useful layout check.  It writes the
# ignored shim/out/host.ppm beside the original host test.
host_cc=${HOST_CC:-cc}
mkdir -p "$here/shim/out"
(cd "$here/shim" && "$host_cc" -O1 -Wall -Wextra -I. console.c host_test.c -o "$out/host_test" && "$out/host_test")

echo "build-clang.sh: target=aarch64-none-elf"
echo "build-clang.sh: ELF=$elf"
echo "build-clang.sh: Image=$image size=$(stat -f %z "$image" 2>/dev/null || stat -c %s "$image") bytes"
"$size_tool" "$elf"
echo "build-clang.sh: absolute C relocations=$abs; unresolved symbols=$undefined"
