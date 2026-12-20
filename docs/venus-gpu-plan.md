# Mi 11 `venus` GPU bring-up plan

Mi 11 uses the Qualcomm SM8350 platform and Adreno 660. The GPU is the main
piece of hardware that prevents a direct Android-to-iOS transplant: Apple
AGX/Metal interfaces are private and are not compatible with Qualcomm's A660
command processor. A working port therefore needs a small, testable graphics
stack of its own.

The target is a staged bring-up. Every stage keeps the CPU-rendered splash
framebuffer as a fallback so a GPU failure cannot hide boot and storage
diagnostics.

## G0: identify the live GPU boundary

Use the Mi 11 recovery DTB and a read-only diagnostic shim to record:

- the `qcom,lahaina-gpucc` base and the GPU/GMU interrupt lines;
- the SMMU context-bank and IOMMU stream identifiers used by the GPU;
- power, clock and reset dependencies visible through the DTB;
- the GMU firmware names and sizes exposed by the `venus` Android/Lineage
  device configuration.

The current recovery DTB confirms the GPU clock controller at `0x03d90000`,
the KGSL/GMU/SMMU register windows and their declared interrupts. The compact
readback is emitted by `tools/venus_hw_summary.py`; it is still a Recovery DTB
inventory, not a stock-kernel runtime log. G0 writes no GPU registers.

### Recovery-DTB inventory (2026-10-29)

| Block | DTB evidence |
| --- | --- |
| KGSL/A660 | `0x03d00000/0x40000` plus the auxiliary windows; SPI 300 |
| GMU | actual `reg` value `0x03d6a000/0x34000` and `0x0b290000/0x10000`; SPI 304 and 305 |
| GPUCC | `0x03d90000/0x9000` (`qcom,lahaina-gpucc`) |
| GPU SMMU | `0x03da0000/0x20000` with TCU `0x03dc2000/0x20`; SPI 672, 673, 678–687 |
| GMU IOMMU reference | raw DTB cells `[235, 5, 1024]`; the SMMU declares `#iommu-cells = 2` |
| GPU carve-out | `pil_gpu_region`, `0x8e71a000/0x2000` |

These ranges and interrupt IDs are copied from the live Lineage Recovery DTB
at `/sys/firmware/fdt`. They do not establish that a future XNU driver may
write the registers, or that the stock HyperOS panel and firmware selection
match the Recovery configuration.

The node name `gmu@3d69000` is misleading: its actual `reg` property starts at
`0x03d6a000`. The 2026-11-01 double-captured DTB confirms that value; use the
property when checking address ranges.

### Recovery runtime readback (2026-10-29)

With **Enable ADB** selected, the Recovery kernel exposed root ADB and the
`kgsl-3d` driver. Its read-only sysfs values were:

- `gpu_model=Adreno660v2`;
- cached active level 315 MHz, with ten available levels from 315 to 840 MHz;
- `gpu_busy_percentage=0%` and `reset_count=0` during the idle sample;
- the bound driver path `kgsl-3d` and the same KGSL DTB node listed above.

The mounted Recovery roots contained no `a660_*`, `adreno`, `gmu`, `zap` or
`sqe` firmware file. This is expected to be incomplete because `/vendor` is
not mounted in this Recovery session. The runtime sample proves device
registration, not a GMU firmware handshake or a submitted GPU workload.

On 2026-11-01 bounded raw reads of this phone's super/vendor LP base supplied
the actual `a660_gmu.bin` (55,256 bytes), `a660_sqe.fw` (40,496 bytes) and
`a660_zap.*` files. The GMU has 15 records and 55,016 payload bytes; record
headers are not uploaded. Primary/backup LP metadata, EROFS checksums and
individual file hashes were checked. This is the raw LP base view: a Virtual
A/B snapshot/COW view has not been established. Firmware and detailed capture
receipts stay outside git. Extraction does not establish firmware execution or
authentication. A dedicated one-byte NVMEM cell also confirms speed-bin 0;
the current DT selects DDR type 8.

## G1: boot the A660 firmware under a minimal XNU driver

The first driver follows the source pinned to the actual Recovery kernel,
Lineage `7ede20c8692e0e0fc044754429e33cfd1d75c40d`: retain the shared RPMh,
clock and power providers, map owned GMU memory through the actual SMMU route,
upload the matching GMU firmware, finish native register/IRQ configuration and
the acknowledged minimum DDR request, then release CM3 reset. Fresh FW_INIT
and a new HFI version-query ACK are required. Static version words in the
firmware are not execution evidence. SQE/ZAP and the 3D command processor
belong to the subsequent workload stage.

Firmware is a device-specific binary dependency. Keep pulled files under
`research/` and record their SHA-256 and source partition; never commit them
or silently substitute an A650 blob. A firmware handshake is the acceptance
criterion for G1. No drawing or iOS framework is involved yet.

## G2: submit one controlled command buffer

Add the minimum memory-management layer needed for a single 2D clear:

1. allocate physically contiguous command and fence buffers;
2. map them through the GPU SMMU with explicit cache maintenance;
3. submit one validated ring-buffer packet;
4. wait for a fence or timeout and display the result in the CPU framebuffer.

The first output should be a solid-color rectangle or a small software-built
test pattern. An unknown write outcome or timeout stops that one-shot session
and retains memory and owner references. Reset or resource release requires
an independently verified quiescence path; automatic rollback is not assumed. This
stage proves that the A660 can execute work on `venus`; it does not claim
Metal, CoreAnimation or App Store compatibility.

## G3: choose the userland graphics API

There are two practical routes:

- keep the early iOS/XNU UI on the CPU framebuffer and expose a small private
  `SweetGPU` service to test programs;
- port Mesa's freedreno path to that service, then provide an OpenGL ES/OSMesa
  compatibility layer for applications that need acceleration.

The existing Apollo userland already contains a Mesa/freedreno adapter in
`userland/mesa/sweet-drm/` and a CoreAnimation bridge in `userland/ca-bridge/`.
Those are concrete source candidates after G2, with their A650 assumptions
and kernel buffer/fence interface requiring review for A660. A GMU handshake
alone does not route the iOS interface through this stack or improve its frame
rate. AGX/Metal compatibility is not implied.

## Acceptance gates

| Stage | Evidence | Device writes |
| --- | --- | --- |
| G0 | Recovery-DTB inventory and KGSL runtime registration; direct register readback still pending | none |
| G1 | GMU firmware handshake and timeout log | temporary GPU power/clock setup |
| G2 | one fence-complete clear shown on the framebuffer | command buffers only |
| G3 | repeatable userland render test with CPU fallback | controlled graphics workload |

Until G1 and G2 pass on the real `venus`, an “iOS image with GPU support”
would only be a boot shim plus software rendering. The current hardware
acceptance remains G0. Default-off GMU/HFI protocol and native vote
constructors have passed host validation and CI compilation; the live resource
owner, firmware execution and renderer are not yet accepted.

The 0163 transport keeps the existing touch driver's apps-RSC serializer and
requires its actual completion plus a private, stable cmd-db snapshot. Its
QMP channel handshake and fresh request cookies are separate from immutable
resource data. The original 0164 provider observes fixed GPLL0 rates and the
CX→MX→MXC ARC chain without granting retained power capabilities; 0167 adds
the actual ACTIVE bootstrap producer behind its authenticated source query.
These dormant sources passed full-kernel build, every-patch checks and Linux
validation in CI run41332186914. Neither component has been invoked on the phone.

Parent rails/XO/GPLL0 must be held before local GMU/HUB clocks are prepared.
Requiring an already enabled HUB at that earlier dependency stage creates a
bootstrap cycle. SMMU and firmware execution still require the actual later
HUB and bus owner. The retained ACTIVE proxy follows the source-derived
384-level policy and must explicitly record transition from unknown old Apps
votes; it must not claim that this proves old requests cannot decrease. Sleep
and wake votes, deep sleep and resume are separate unimplemented ownership.

The 0165 owned-memory/NS-SMMU adapter and 0166 read-only diagnostic entry also
passed complete CI run41334545717. The SMMU adapter retains a single wired pool,
separates 16 KiB CPU cache granules from 4 KiB IOMMU pages, and refuses any
inherited valid route. Exclusive NS initialization uses only the specified NS
TLB commands once, with bounded sync and no retry after an unknown outcome.
Current missing retained providers still prevent all of its hardware access.
The diagnostic only reports 164 source observations and MISSING/held0; it has
not run on the phone. The 0167 ACTIVE producer and 0168 checked ADT firmware
source passed full CI run41337791651. A later opt-in startup caller is now
integrated in0171 but has not run on the phone. Firmware is passed as ADT data rather than committed into source or
written onto the existing root volume.

The current XNU-managed RAM starts at 4 GiB. Review found that 0165's initial
below-4-GiB allocator/table restriction cannot supply that RAM. The 0169
incremental source now allows owned physical addresses up to the architectural
table bound, then checks actual observed SMMU IAS/OAS before any controller
write. The GMU IOVA limit remains 32 bits. High-memory and insufficient-width
host witnesses pass; this correction is integrated in0169 but has not run on
the device. The 0166 read-only image never invokes the allocator.

The0169 concrete broker now connects the private native-DT and firmware
sources to the existing power, transport, memory and firmware stages. Its
initial source-only handoff remains immutable;0170 adds the reviewed native
management-clock/provider preparation before the first GPUCC read. The
provider only configures a stable cold domain. An already-on domain without
an owned handoff is reported as missing, before161 prepare access. The native
retain-regs bit11 operation follows the actual CX-on poll and precedes the
settle delay; the post-prepare producer independently reads it back. A fresh
typed provider query is required for each new root scope, while its derived
child retains the original observation and sample time.

The0171 thin worker is default off, requires all seven explicit driver gates,
and excludes the0166 diagnostic. It advances the real169 bounded API, keeps
short hardware polls continuous, and schedules or logs only after the backend
confirms no active or uncertain-release scope. It reports both worker and
driver status, real boot UUID/source identity, FW_INIT and a new sequence-
matched version ACK; renderer remains0. It stops at G1, before GX/CP/SQE/ZAP,
the startup HFI performance packets or drawing. The complete169–171 source
series passed build, every-patch checks and Linux validate in CI run41341951875. Host
models, single-TU compilation and independent source review do not establish
runtime firmware execution. The separate G1 image/helper preparation must
bind the actual successful CI kernel and preserve every original ADT field
and root file while adding only the checked firmware/native-DT source nodes.
