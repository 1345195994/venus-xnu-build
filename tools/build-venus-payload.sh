#!/usr/bin/env bash
# Build the Venus payload vendor ramdisk and a matching shim boot image.
# Local files only. Installing the vendor ramdisk requires separately
# authorized vendor_boot partition work; fastboot boot alone cannot supply it.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)

if [ "$#" -lt 4 ] || [ "$#" -gt 5 ]; then
	cat >&2 <<'USAGE'
usage: build-venus-payload.sh XNU_MACHO TEMPLATE_BOOT TEMPLATE_VENDOR_BOOT OUT_DIR [ROOT_IMAGE]

XNU_MACHO must be a plain arm64 SWEET kernel Mach-O. TEMPLATE_BOOT must be a
verified Android Boot Header v3 image such as the Lineage venus boot image.
TEMPLATE_VENDOR_BOOT must be its verified vendor_boot v3 image. Venus ABL
loads this vendor ramdisk; putting the payload only in boot.img is ineffective.
ROOT_IMAGE, when supplied, is packed as the iOS md0 ramdisk segment and selected
with rd=md0; otherwise the existing userdata UFS root is selected.
Only local artifacts are produced. Device writes need separate authorization.
USAGE
	exit 2
fi

kernel=$1
template=$2
vendor_template=$3
out=$4
root_image=${5:-}
root_device=ufsroot0
if [ -n "$root_image" ]; then
  root_device=md0
fi
mkdir -p "$out"
out=$(cd "$out" && pwd)

adt="$out/venus.adt"
payload="$out/SWEETXNU.payload"
boot="$out/shim-boot.img"
vendor_boot="$out/payload-vendor-boot.img"

# A production W3+/W5 ADT is assembled separately with the phone's exposed
# firmware (venus-add-gmu-firmware.py, venus-add-g2-firmware.py and
# venus-add-gmu-platform.py). Never silently replace it with the minimal ADT.
if [ -n "${VENUS_ADT:-}" ]; then
	adt=$VENUS_ADT
	[ -s "$adt" ] || { echo "VENUS_ADT is missing or empty: $adt" >&2; exit 2; }
else
	python3 "$here/mkadt.py" "$adt" --venus
fi
cmdline="debug=0xc serial=3 cpus=1 keepsyms=1 venus=1 venususb=1 venusfb=1 sweetgpu=0 sweetwifi=0 sweettouch=0 sweetkeys=0 sweetusb=0 sweetfb_probe=0 sweetcpufreq=0 rd=$root_device ufsroot=userdata ufsrw=1 rootrw=1 unentitled_ios_sim_launch=1 ignition_level=1 launchd_unsecure_cache=1 wdt_test=no_user_checkin wdt=-1"
# Venus W3+/W5 images need a longer board-specific command line (all GPU
# gates, EPSS domains, Wi-Fi station and the permanent ST touch worker).
# Supplying a file keeps that policy auditable without changing the compact
# generic diagnostic default above.  mkpayload.py's boot_args buffer holds
# 608 bytes including its terminating NUL.
if [ -n "${VENUS_CMDLINE_FILE:-}" ]; then
	cmdline=$(tr -d '\r\n' < "$VENUS_CMDLINE_FILE")
	[ ${#cmdline} -le 607 ] || {
		echo "VENUS_CMDLINE_FILE is ${#cmdline} bytes; boot_args holds at most 607" >&2
		exit 2
	}
fi
[ -n "$root_image" ] || [[ " $cmdline " == *" rd=ufsroot0 "* ]] || {
	echo "no ROOT_IMAGE: VENUS_CMDLINE_FILE must select rd=ufsroot0" >&2
	exit 2
}
payload_args=(python3 "$here/mkpayload.py" "$kernel" "$adt" "$payload"
	--cmdline "$cmdline")
if [ -n "$root_image" ]; then
	payload_args+=(--ramdisk "$root_image")
fi
"${payload_args[@]}"

# Rebuild the shim for these inputs; an old Image can contain stale board maps.
SHIM_CFLAGS="${SHIM_CFLAGS:-} -DSHIM_HANDOFF_ONLY" \
  "$root/shim/build-clang.sh" "$out/shim"
python3 "$here/mkbootv3.py" "$template" "$out/shim/Image" "$boot"
python3 "$here/mkminimalvendorboot.py" "$vendor_template" "$payload" "$vendor_boot"
echo "ADT=$adt"
echo "PAYLOAD=$payload"
echo "BOOT=$boot"
echo "VENDOR_BOOT=$vendor_boot"
