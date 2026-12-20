# iOS 16 research port for Xiaomi Mi 11 (`venus`)

This tree is a working base for adapting the public `ios-sweet`/`ios-apollo`
XNU bring-up to the standard Xiaomi Mi 11. The Mi 11 is `venus` with a
Qualcomm SM8350/Snapdragon 888 and Adreno 660. It is a different board from
the Mi 10T (`apollo`), Mi 11 Lite 5G (`renoir`) and POCO X5 Pro (`redwood`).

The current state is **verified XNU execution on real `venus` hardware reaching
BSD userland**. On 2026-10-30 the Mi 11 booted a public arm64 SWEET XNU payload
(0136 binary-patched) through the shim, ran kernel initialisation, mounted the
HFS+ iOS root from `userdata` and executed PID 1; the boot panics in
`execve("/sbin/launchd")` with errno 45 because the root image's files are
still decmpfs-compressed (`unregistered type 4`) and the port has no decoder
for that stream. The panic log is reproduced in `NOTES.md`.

Getting the payload to the kernel needed the vendor ramdisk: under Boot Header
v3 ABL only publishes the **vendor_boot** ramdisk as `/chosen` initrd, so
`tools/mkminimalvendorboot.py` embeds the payload in a minimal stored-DEFLATE
vendor ramdisk. See `NOTES.md` for the exact artifacts, hashes and the
`fastboot boot` sequence.
A real Mi 11 was used to obtain a root DTB readback through the official
Lineage Recovery. The B-slot recovery-related partitions now contain the
verified Lineage images; the Android system partition was not written.

The port must be built in this order:

1. obtain a stock Mi 11 boot image/DTB and read-only device facts;
2. generate a redacted hardware inventory and fill `devices/venus/profile.json`;
3. add the `venus` boot shim, memory map, GIC/PSCI topology and UFS root path;
4. add display/touch/GPU and other drivers one subsystem at a time;
5. build and run host/QEMU checks;
6. only then test a diagnostic image on a spare phone. The current phone has
   already supplied Recovery evidence, but no iOS image has been booted.

The iOS root and Apple firmware are not included. Do not download or use an
image labelled “Mi 11 iOS” until it is tied to this `venus` profile and has a
reproducible source build.

See [docs/venus-porting-status.md](docs/venus-porting-status.md),
[docs/venus-gpu-plan.md](docs/venus-gpu-plan.md),
[devices/venus/profile.json](devices/venus/profile.json),
[tools/fdt_inventory.py](tools/fdt_inventory.py), and
[tools/venus_hw_summary.py](tools/venus_hw_summary.py).

The freestanding diagnostic shim can be checked on macOS with Homebrew LLVM:

    ./shim/build-clang.sh

This produces `out-clang-venus/shim.elf` and a raw AArch64 `Image`, plus the
host framebuffer render check. It is not a boot image until a verified `venus`
DTB and an XNU payload are available.

For the first device milestone, a verified Lineage `boot_b.img` can be used
as a temporary Boot Header v3 container. Replace only its kernel and start it
with `fastboot boot`:

    python3 tools/mkbootv3.py /path/to/boot_b.img out-clang-venus/Image out-clang-venus/shim-boot.img
    fastboot boot out-clang-venus/shim-boot.img

This is a RAM-only diagnostic boot. It does not flash `boot`, `vendor_boot`,
`dtbo`, `vbmeta` or any data partition.

For a plain arm64 SWEET kernel from a verified Venus XNU build, the local
diagnostic packager requires matching complete boot/vendor_boot v3 templates:

    tools/build-venus-payload.sh kernel.development.sweet /path/to/boot.img /path/to/vendor_boot.img out-venus

That command creates a minimal diagnostic Venus ADT, a `SWEETXNU` payload,
`shim-boot.img` and `payload-vendor-boot.img`. It explicitly builds the shim
handoff path. Venus ABL takes this payload from the vendor ramdisk; temporary
boot alone does not install it. Each device partition write requires separate
authorization. For an existing iOS installation, preserve its verified ADT
and injected files when preparing a candidate instead of replacing them with
the minimal diagnostic tree. Current validation and image boundaries are in
[the bootstrap notes](docs/venus-bootstrap-host-validation.md).

The Venus payload builder adds `venus=1` to the kernel command line. Patch
0135 uses that gate to keep Apollo-only touch, CPU-frequency, GPU, USB and
Wi-Fi probes out of the first Venus XNU boot; 0136 also skips the unused
physical-timer mask that currently panics on the Venus trial. Those drivers
stay disabled until their register maps come from a Venus live-DT readback.

If a v3 bootloader keeps the generic ramdisk separate from `vendor_boot`,
`tools/mkbootv2.py` can build a self-contained v2 test image with the kernel,
ramdisk, and Venus DTB embedded in one file.
See also [docs/venus-root-plan.md](docs/venus-root-plan.md) for the root-image
build that the dyld/shared-cache stage needs, and the exact artifacts used for
the verified XNU run.
