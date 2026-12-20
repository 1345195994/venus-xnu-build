# Venus A660 capability service (0172)

The Apollo userland is useful as an ABI target, but its current accelerator
route describes an A650: it fixes the chip ID, GMEM size, UBWC mode and ring
layout in the driver. Those values are unsafe on Mi 11 `venus` (SM8350/A660),
and a short-lived GMU ACK cannot be treated as a renderer-ready GPU.

Patch 0172 adds `venus_gpu_service`, a source-only capability broker. It does
not start a thread, map registers, allocate memory, publish an IOService or
change the default boot path. A future adapter copies the authenticated
`v169_result` into `v173_snapshot` and calls `v173_profile_build` with the
current `venus_a660_expected` descriptor and GMU VMA.

The profile is published only when all of these are true for the same boot:

- stage is `V169_ACK_OBSERVED`, power is `V161_READY`, and P2 is complete;
- `mappings_retained`, fresh FW_INIT and a fresh sequence-matched HFI ACK are
  present, with ACK `0x30010008` and `confirmed_reset == 0`;
- the source chip ID is `0x06060001`, and `ownership_epoch == run_nonce`;
- every descriptor window and all four current A660 GMU VMA ranges are valid.

The first usable capability is deliberately small: CPU fallback, buffer
validation and a CP microprobe. The profile exposes A660 fields dynamically
(`660`, GMEM `0x180000`, UBWC `4`, PAS `13`, GMU stream `5/0x400`) and keeps
Mesa/Turnip disabled until a real command-buffer fence/readback proves the
hardware path. Command and fence buffers must be 4 KiB aligned, lie in the
current non-cached GMU VMA (`0x60000000..0x80000000`), and declare the shared
uncached policy. Each buffer handle and submission carries the same ownership
epoch minted by the ACK; stale epochs, duplicate command/fence handles and
nonzero queue IDs are rejected. Caller-supplied cache flushes, a shared global
ring, or a buffer free before fence quiescence are not accepted by this
contract.

The profile also carries a replay fingerprint over the boot identity, A660
geometry and VMA layout. That gives the later Mesa/Turnip bridge a stable
record for host replay and prevents a stale profile from being silently reused
across boots.

The 0171 worker now builds this profile after it has copied the real platform
result and prints `capability=...`, the A660 chip ID, feature bits and the
fingerprint. That log path is read-only and is compiled out of the worker's
host boundary model; it cannot turn a failed handshake into a renderer.

Run the host-only sanitizer test with:

```sh
tools/test-venus-gpu-service.sh
```

This proves the gate matrix and IOVA/submission boundaries. It does not prove
that the A660 firmware has executed on the phone; the next device milestone is
a one-shot CP memory write plus fence readback under this profile, with the
CPU framebuffer retained as the fallback.
