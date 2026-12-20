# `venus` porting status

## Latest checkpoint (2026-11-12 America/Chicago)

The authorized A78-pair sequence completed on the same `venus` B slot. A fresh
Recovery capture verified the exact 604-byte `cpumask=0x11` command, physical
CPU1 `MPIDR=0x400`, 2/2 initialization with SGI and advancing timers, and four
completed xcall rounds with ACK/bracket evidence. The user reported an
interactive desktop during the A78 run. The capture did not provide a runtime
kernel UUID or GPU/GMU execution evidence, and no performance improvement is
claimed; userland crash records remain in the diagnostic ring. The known
double-A55 UI image was restored afterward and its shim boot returned `OKAY`.
At 2026-11-13T02:12:53Z the user confirmed that the system entered normally
and the desktop Settings app opened. This accepts the restored UI image only;
GPU execution and performance remain unverified.

## Latest checkpoint (2026-11-08)

Full kernel CI through 0175 passed in run
[42544318157](https://github.com/xhf0713/venus-xnu-build/actions/runs/42544318157),
commit `ff43377509979b5323268ea138238cc4535a1c9f`. The corrected handoff shim
and a byte-verified original ADT were used for one authorized B-slot trial.
After initially reporting a black screen, the user reported that the desktop
appeared after waiting and that point, continuous scroll and back all work,
with slow response still present. That later observation supersedes the
black-screen rollback trigger; the running desktop is being preserved.

This trial still selects two A55s, the CPU framebuffer with nominal 10 Hz
copy scheduling and disabled GPU/GMU gates. No new measured FPS, speedup,
runtime kernel UUID or persistent-log attribution has been obtained. A78/X1,
eight-core and A660 execution acceptance remain pending. Separately sealed
175 A78-pair and G1 candidates have passed host verification; neither has a
new device authorization or runtime result. The next proposed device work
is current-log capture followed by an A78-pair trial and fresh readback.

## What has been established

The standard Xiaomi Mi 11 is a Qualcomm SM8350 board with an Adreno 660 and
UFS 3.1. Existing public work proves the general XNU/iOS 16 approach on other
Qualcomm boards, but the port is board-specific: the boot shim, device tree,
memory layout, panel, touch controller, power rails, storage controller and
firmware hand-off all have to be adapted.

The local baseline is the Mi 10T `apollo` project. It is useful for generic
XNU patches and the build tooling, but its `SM8250` MMIO constants, panel
driver, touch driver, GPU firmware and Wi-Fi path must not be reused as Mi 11
facts.

On 2026-10-29 the Mi 11 bootloader was unlocked through Xiaomi's official
China API client. The official LineageOS `venus` recovery set (`dtbo`,
`vendor_boot`, `boot`, build 23.2/20261028) was written to slot `b` and booted
successfully. Recovery's root ADB exported `/sys/firmware/fdt` (776,903 bytes)
and exposed read-only UFS block nodes. The captured DTB is a Lineage Recovery
DTB: it is valid evidence for SoC, memory, GIC, UFS and controller addresses,
but its primary panel node is a simulator panel, so stock panel timings remain
unverified.

## Gates before a real boot

| Gate | State | Evidence required |
| --- | --- | --- |
| Identify exact model | done | Android reported `M2011K2C`; Recovery USB descriptor reported `M2011K2G`; both are supported `venus` aliases |
| Extract live DTB | done | root ADB readback from `/sys/firmware/fdt`; stock HyperOS DTB still pending |
| Parse memory/GIC/PSCI/UFS map | done for Recovery DTB | redacted `fdt_inventory.py` output and `venus_hw_summary.py` |
| GPU/GMU/SMMU inventory | Recovery DTB plus KGSL runtime registration done | KGSL, GMU, GPUCC, SMMU registers/IRQs, GPU carve-out and `Adreno660v2` sysfs readback |
| Host shim checks | done for the diagnostic artifact | Homebrew LLVM cross-build, zero C `ABS64` relocations, zero unresolved symbols, and host framebuffer render |
| XNU build for `venus` | CI through0175 passed full build, every-patch and host validation in run42544318157, commitff43377 | one175 trial reached a user-reported interactive desktop; fresh runtime logs and performance acceptance remain pending |
| Diagnostic shim temporary boot | passed | `fastboot boot` returned `OKAY`; user photo shows shim loader and read-only UFS/GPT probe |
| XNU temporary boot | **done 2026-10-30**: public arm64 SWEET kernel + binary `0136` patch boots on venus to BSD userland (`execve("/sbin/launchd")`) | screen photos transcribed in `NOTES.md` |
| iOS root and services | journaled HFSX mount and natural keychain database creation verified on 2026-11-01 UTC after restoring the original Keychains uid | matched persistent-log readback and raw catalog metadata; the earlier migration traps are absent in this captured run |
| iOS UI | **interactive home screen and Settings verified with 0147 on 2026-11-01 UTC** | user confirms click and scroll but severe lag; root snapshot and matching persistent-log readback preserved; GPU acceleration and performance remain unverified |
| Touch hardware | XNU verifies fresh L2C ACKs, ST 36/39 ID, sysinfo and real HID; 0150 single10 continuous mode accepted | two user UI observations separated by 820.677 seconds; permanent=1/seconds=0 and no worker stop in matching double-read log |
| CPU concurrency | 0155 dual10xcall verifies two A55s, PSCI target 0x100, self SGI/timer progress, four rounds and twelve actual cross-core callbacks with compatible counter brackets | user confirms interactive home/Settings and slight subjective improvement; full eight-core, big-core and sustained-load acceptance remain pending; 0150 dual20 black screen stays historical evidence |
| Performance observations | 0152/0153 bounded domain0/copy observations and 0155 dual-core callback/UI sample | slight subjective improvement in 0155, no quantified UI speedup; chronod trial is closed and original bytes restored; CPU multi-core and A660 remain first priority |
| Physical keys / wake | 0153 reads actual arbiter VERSION 0x50020000 and stable PPID/APID 0x013/83, 0x18d/117 | mapping-only evidence; no PMIC transaction, HID producer, physical key or wake acceptance |
| Audio / Wi-Fi / Bluetooth | hardware/source mapping audited; none accepted in XNU | audio driver chain missing; existing radio backend targets Apollo, Wi-Fi gated and no Venus BT transport; native firmware candidates preserved without loading |

## Known blockers

- This remains a research port. An interactive desktop is verified, with
  severe lag. Touch beyond 600 seconds is verified; daily-use stability and
  the missing hardware functions remain unverified.
- Patch 0135 still excludes Apollo hardware initializers on Venus. The separate
  ST driver is opt-in; the shared HID layer now registers the actual 1440x3200
  geometry, and physical touch-to-UI response is verified in 0147. Continuous
  mode passes the 0150 duration check; consumer reconnect and sleep recovery
  remain pending.
- Recovery confirms working resident firmware and uses L2C 1.8V plus GPIO132
  AVDD. 0147 preserves the inherited completion source and gets three fresh
  ACKs, then valid chip replies and touch. This establishes the functional
  power/input chain without an analog voltage measurement. Recovery lacks
  CONFIG_DEVMEM and CONFIG_DEBUG_FS.
- Mi 11's Adreno 660, panel power control and remaining input/peripheral
  drivers still need their own verified implementations. The visible UI uses
  the framebuffer path; it does not establish GPU acceleration.
- The Recovery DTB intentionally selects a simulator DSI panel. Stock panel
  timing/selection remains unverified. Wi-Fi, cellular, camera, audio, App
  Store and Apple account support have not been established.

## GPU work order

The A660-specific work is tracked in
[docs/venus-gpu-plan.md](venus-gpu-plan.md). The first device milestone is a
read-only GPU/GMU inventory, followed by a firmware handshake and one fenced
2D command. CPU framebuffer output remains the fallback throughout these
stages.

The next proposed device sequence preserves the current175 desktop until
new authorization: capture its persistent log, test the separately sealed175
A78 pair, obtain fresh readback and user interaction evidence, then return to
the known UI configuration. The old158 A78 trial still has no accepted log;
it cannot satisfy the X1/all8 prerequisite. A separate175 G1 candidate still
requires fresh FW_INIT and a new HFI version ACK. It enables no renderer or
UI acceleration. The earlier root reconstruction/runbook is
[venus-root-plan.md](venus-root-plan.md).

## Host-only performance candidates (2026-11-12)

Two single-variable candidates were prepared from the restored, accepted UI image. The 30 Hz candidate changes only `sweetfb_hz=10` to `30`; the 60 Hz candidate changes only `sweetfb_hz=10` to `60`. Both keep the same kernel, ADT, root files, touch path, shim, two-A55 mask, `sweetgpu=0`, and `sweetcpufreq=0`. Independent structural verification passed for both, and neither performed a device operation. Because each additional frame copies about 18.4 MB through the CPU framebuffer, 30 Hz is the first A/B candidate; 60 Hz is a higher-load fallback. A device result still requires fresh boot attribution, persistent-log readback, bounded `sweetfb_stats=1` evidence, and user point/scroll/back comparison against the restored 10 Hz image.

## Remaining host-side performance work

The current A660 path now has a validated G1 foundation (firmware upload/readback, native pre-reset/PDC-RSC handoff, HFI init, queue and FW version ACK), but it still sends only the FW version query. The next default-off host change is to enqueue the existing stock-derived startup vote packets in order (performance, bandwidth, ACD, feature, core firmware start, default frequency and default bandwidth), with a fresh queue sequence, one bounded ACK per packet, and permanent failure on an unknown transport result. GX/CP/SQE/ZAP, a fenced 2D command, userland Turnip/Metal and scanout remain separate gates.

The Recovery DT also exposes Venus EPSS hardware at `0x18591000`, `0x18592000` and `0x18593000` under the exact `qcom,cpufreq-hw-epss` compatible. A future `venuscpufreq=1` experiment can safely start with domain 0 only, exact DT/range checks, bounded request/readback and no retry or automatic boost. No such write path has been enabled or run on the phone.

The new host-only patch `0176-venus-gmu-startup-votes-candidate.patch` adds a
default-off, one-shot state machine for the seven existing startup vote packet
templates. It consumes a fresh HFI sequence for every packet, rings the queue,
accepts only a matching queue-1 ACK, tolerates bounded stale ACKs, and stops on
an unknown enqueue/doorbell/dequeue result without retrying. It has no caller,
MMIO path or device result yet. The sanitizer-backed test is
`tools/test-venus-gmu-startup-votes.sh`.

For the next measurement, paired 10 Hz and 30 Hz candidates with the same
`sweetfb_stats=1` setting are also prepared. They replace the unused
`sweetnull=-` boot argument, keep the kernel and all hardware gates identical,
and pass the same independent image verification. Their statistics are
bounded to the existing 300-second FBST window.
The exact A/B order and readback requirements are recorded in
`backup/bootstrap174-20261108/performance-next/FB-AB-README.md`.

CI run [43364358708](https://github.com/xhf0713/venus-xnu-build/actions/runs/43364358708)
passed repository validation and reached kernel link with 0176 included. The
workflow then failed in the existing ath11k `ctfconvert` pass while resolving
`srng_key`; artifact upload also hit the repository storage quota. The new G1
source itself compiled successfully in that run.

The authorized framebuffer A/B sequence has now completed on the real device.
Both 10 Hz and 30 Hz stats candidates booted, passed exact command attribution,
Recovery vendor-prefix readback, userdata double-tail readback and 30 FBST
windows. Settings, scrolling and back worked at both rates, while the user
reported severe lag and no obvious 30 Hz improvement. The known UI
`vendor_boot_b` image and shim were restored afterward. This remains a CPU
framebuffer result; GPU, CPUfreq and renderer execution are still unverified.

The next A660 step is patch 0177, which adds the explicit `venusgmuvotes=1`
gate, builds the seven startup vote packets from the same live cmd-db report
before any P2 MMIO, and runs them inside the existing P2 lease after the fresh
FW version ACK. Every packet shares the FW query sequence, requires a matching
queue-1 ACK, and turns unknown enqueue, doorbell, ACK or remote errors into a
sticky terminal failure. The worker reports `VENUS GMU177: startup-votes=7/7
complete=1` before G1 acceptance. A new kernel CI artifact is required before
preparing a device image; the existing 0175 G1 image must not be reused.

## Host-only EPSS candidate (2026-11-13)

Patch 0178 is a separate, default-off domain0 experiment. It validates the same boot ADT's exact Venus EPSS resource and CPU0/1 domain before mapping, scans the bounded LUT without selecting boost or unknown alternate-source rows, performs one request and one bounded readback, and stops permanently on any mismatch. `mkadt.py --venus` now carries the exact provider shape and CPU0-7 domain cells needed for this pre-MMIO check; it does not carry LUT contents or claim a frequency. The sanitizer-backed host test covers the disabled path, DT mismatch, LUT filtering and one-write failure boundary. No device, CI or frequency result exists.

## Fresh 0177/0178 kernel candidates (2026-11-13)

CI run `43401833540` applied both patches and compiled their new source files; only the existing ath11k `ctfconvert` `srng_key` resolver prevented the workflow from being green after the linked kernel was produced. The linked kernel was retrieved with SHA-256 `d129432c6e484d1df33f4ba836c97db0b632923c7b43ed7acf666065665fd86a` and UUID `443e01eb-3d5e-32c1-8b04-b0f641273985`. Two host-only vendor candidates pass the independent bootstrap verifier: G1 startup-votes (`venusgmuvotes=1`, 600-byte command, vendor SHA-256 `852a015c0ed6b8b9d9d9d4db9de3356784d943e8a91f4b5862161b1d2cc75c99`) and EPSS domain0 (`venuscpufreq=1`, 599-byte command, vendor SHA-256 `060e0722ed4ab83a869e538ea9f3432f3cdb50da1e18cfd0fcea6dba05c7f687`). Device enumeration is currently empty; neither candidate has been written or run.

The CPUfreq candidate was then run once on the real B slot. The vendor flash and temporary shim boot returned `OKAY`, and the user reported a desktop, but point/scroll/back interaction was not normally operable. This is failed interaction acceptance with no accepted frequency or performance result. After Fastboot re-entry, one rollback flash of the known UI vendor image and one temporary shim boot also returned `OKAY`; the user then confirmed that the desktop was operable again. The G1 candidate has not been started.

## Host-only performance series 0179–0181 & GitHub research (2026-11-24)

GitHub review of active XNU/Qualcomm ports (`aTechGeekDev/ios-apollo` through patch `0186` / 2026-11-05, `akshaynexus/iOSPlus10`, `Sulee7z/UniXNU-venus`, `limonetexd/ios-sweet`) confirmed the primary performance levers beyond framebuffer copy rate: big-cores-first scheduling (`0177-apollo-big-cores-first.patch`), multi-domain EPSS frequency scaling, RPMh memory-bus BCM votes (`MC0`/`SH0`/`ACV`), logical display scaling to iPhone X `1125x2436`, disabling crash-looping/CPU-heavy daemons (`coreduetd`, `voicemail.vmd`, `ReportCrash`, `fairplayd.H2`, `accessoryupdaterd`, `geod`, `AegirPoster`), and ultimately Native Metal (`metal2vulkan` + `Turnip`) for 60 FPS UI compositing.

Three default-off, host-verified Venus patches and one CI fix were added:

- `tools/mk-ath11k.sh`: switched `-g` to `-g0` to eliminate the `ath11k` `ctfconvert` (`srng_key`) CI failure.
- `0179-venus-big-cores-first.patch`: opt-in `venusbigfirst=1` scheduler preference routing priority >= 31 and realtime threads to idle Cortex-X1/A78 cores before A55 cores, leaving default behavior unchanged when off.
- `0180-venus-scaled-display-fit.patch`: opt-in `sweetfb_venus_fit=1` presenting Mi 11's `1440x3200` panel as native iPhone X `1125x2436` (40.5% fewer pixels rendered by software CoreAnimation) with exact `32/25` row-cached upscaling (`1440x3118`, 41 px bands) and inverse touch mapping in `SweetTouchGeometry.h`/`SweetHID.cpp`.
- `0181-venus-cpufreq-multidomain.patch`: extends `venus_cpufreq.c` with opt-in `venuscpufreq_mask=1..7` (validating `cpu4`/`cpu7` ADT domain cells for A78/X1 domains `0x18592000`/`0x18593000`) and read-only inspection mode `venuscpufreq=2` (zero writes), keeping `venuscpufreq=1` default single-domain behavior untouched.
- `tools/root-files/venus-quiet-on.txt` + `launchd-disabled-venus-quiet.plist`: opt-in daemon override profile (not yet applied to any device or root volume).

All six host test suites (`validate-repo.py`, `test-venus-perf-suite.sh`, `test-venus-cpufreq.sh`, `test-venus-touch.sh`, `test-venus-bootstrap.sh`, `test-venus-gpu-service.sh`) pass with ASan/UBSan. CI run `45305424812` compiled and linked the full kernel cleanly (including `ctfconvert`), producing `out/host181/kernel.development.sweet` (SHA-256 `b0dbd0c9b9b319905163eef1f3d2d0542db0c6c8b331d85abbca80603887e696`, UUID `CA53BFEA-DC63-30C3-9FCD-5D1263DF6345`). Five host-only candidates (`x1-pair`, `big5-fast`, `all8-fast`, `big5-cpufreq-ro`, `big5-cpufreq-big`) passed independent verification via `tools/prepare-venus-perf-candidates.py`. No device operation or runtime performance improvement is claimed yet.
