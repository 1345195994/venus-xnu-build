#!/usr/bin/env python3
"""Prepare host-only Venus performance candidates from a verified CI kernel.

Builds clean, independently verified vendor_boot images reusing the verified
baseline ADT (or EPSS-augmented ADT for cpufreq modes) and existing handoff
shim. Never accesses fastboot, adb, or any phone partition.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BASE = ROOT / "backup/bootstrap174-20261108"
UI = BASE / "candidate175"
TEMPLATES = BASE / "recovery-templates"

# Base command keeps all proven UI/touch/UFS/console settings while trimming
# redundant default-0 GMU flags so new single-variable switches stay well under
# the 608-byte SWEETXNU payload cmdline ceiling.
BASE_CMD = (
    "debug=0xc serial=3 keepsyms=1 venus=1 sweetgpu=0 sweetwifi=0 sweettouch=0 "
    "sweetkeys=0 sweetusb=0 sweetcpufreq=0 rd=ufsroot0 ufsroot=userdata ufsrw=1 "
    "rootrw=1 unentitled_ios_sim_launch=1 ignition_level=1 launchd_unsecure_cache=1 "
    "wdt_test=no_user_checkin wdt=-1 sweetfb_probe=0 sweetfb_noconsole=1 "
    "venustouch=1 venustouchstage=3 venustouchreset=1 venustouchavdd=1 "
    "venustouchvdd=2 venustouchseconds=0 sweetakslog=0 sweetsample=- sweetiolog=- "
    "ufslogsecs=10 venusgmu=0 venususb=1 venusfb=1"
)

PROFILES: dict[str, dict[str, str]] = {
    "x1-pair": {
        "extra": "cpumask=0x81 sweetfb_hz=10 venusxcall=1 venusbigfirst=1",
        "desc": "CPU0 + Cortex-X1 (0x700) pair with big-cores-first and xcall verification",
    },
    "a78-quad-native": {
        "extra": "cpumask=0x71 venusbigfirst=1 sweetfb_hz=30",
        "desc": "1xA55 + 3xA78 (all 4 timer-verified), big-cores-first, native 1440x3200 baseline ADT, 30 Hz",
    },
    "a78-quad-cpufreq-a78": {
        "extra": "cpumask=0x71 venusbigfirst=1 sweetfb_hz=30 venuscpufreq=1 venuscpufreq_mask=2",
        "desc": "a78-quad-native + EPSS domain 1 (3xA78 -> 2.42 GHz) only, native 1440x3200, 30 Hz",
        "epss_adt": "1",
    },
    "a78-quad-cpufreq-all": {
        "extra": "cpumask=0x71 venusbigfirst=1 sweetfb_hz=30 venuscpufreq=1 venuscpufreq_mask=7",
        "desc": "a78-quad-native + EPSS all 3 domains (1.80 / 2.42 / 2.84 GHz), native 1440x3200, 30 Hz",
        "epss_adt": "1",
    },
    "a78-quad-scale2x": {
        "extra": "cpumask=0x71 venusbigfirst=1 sweetfb_venus_fit=2 sweetfb_hz=60 venuscpufreq=1 venuscpufreq_mask=2",
        "desc": "a78-quad + EPSS A78 2.42 GHz + 720x1600 2x integer scale (75% fewer pixels, non-notched), 60 Hz",
        "epss_adt": "1",
        "scale2x_adt": "1",
    },
    "a78-quad-fit": {
        "extra": "cpumask=0x71 venusbigfirst=1 sweetfb_venus_fit=1 sweetfb_hz=30",
        "desc": "1xA55 + 3xA78 (all 4 timer-verified), big-cores-first, 1125x2436 disp0+scaled fit, 30 Hz",
        "fit_adt": "1",
    },
    "big5-native": {
        "extra": "cpumask=0xf1 venusbigfirst=1 sweetfb_hz=30",
        "desc": "1xA55 + 3xA78 + 1xX1, big-cores-first, native 1440x3200 baseline ADT, 30 Hz",
    },
    "big5-fast": {
        "extra": "cpumask=0xf1 venusbigfirst=1 sweetfb_venus_fit=1 sweetfb_hz=30",
        "desc": "1xA55 + 3xA78 + 1xX1, big-cores-first, 1125x2436 disp0+scaled fit (41% fewer pixels), 30 Hz",
        "fit_adt": "1",
    },
    "all8-fast": {
        "extra": "cpumask=0xff venusbigfirst=1 sweetfb_venus_fit=1 sweetfb_hz=30",
        "desc": "All 8 cores (4xA55+3xA78+1xX1), big-cores-first, 1125x2436 disp0+scaled fit, 30 Hz",
        "fit_adt": "1",
    },
    "big5-cpufreq-ro": {
        "extra": "cpumask=0xf1 venusbigfirst=1 sweetfb_venus_fit=1 sweetfb_hz=30 venuscpufreq=2",
        "desc": "big5-fast + read-only 3-domain EPSS frequency inspection (0 writes)",
        "fit_adt": "1",
        "epss_adt": "1",
    },
    "big5-cpufreq-big": {
        "extra": "cpumask=0xf1 venusbigfirst=1 sweetfb_venus_fit=1 sweetfb_hz=30 venuscpufreq=1 venuscpufreq_mask=6",
        "desc": "big5-fast + EPSS domain 1 (A78 2.42 GHz) & domain 2 (X1 2.84 GHz) only",
        "fit_adt": "1",
        "epss_adt": "1",
    },
}


def sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(args: list[str]) -> None:
    subprocess.run(args, cwd=ROOT, check=True)


def customize_adt(base_adt: Path, out_adt: Path, *, add_epss: bool, fit_1125: bool, scale_720: bool = False) -> None:
    """Clone baseline.adt and inject only exact requested Venus EPSS and/or disp0 canvas updates."""
    sys.path.insert(0, str(ROOT / "tools"))
    import adt  # type: ignore
    import struct

    def u32(*vals: int) -> bytes:
        return struct.pack(f"<{len(vals)}I", *vals)

    def u64(*vals: int) -> bytes:
        return struct.pack(f"<{len(vals)}Q", *vals)

    def cstr(s: str) -> bytes:
        return s.encode("ascii") + b"\x00"

    raw = base_adt.read_bytes()
    root, consumed = adt.parse(raw)
    if consumed != len(raw):
        raise SystemExit(f"unexpected ADT trailing bytes: {consumed} != {len(raw)}")

    if fit_1125 or scale_720:
        cw, ch = (720, 1600) if scale_720 else (1125, 2436)
        arm_io = next(c for c in root.children if c.name == "arm-io")
        disp0 = next(c for c in arm_io.children if c.name == "disp0")
        disp0.props = [
            (k, f, u32(cw) if k == "canvas-width" else (u32(ch) if k == "canvas-height" else v))
            for k, f, v in disp0.props
        ]

    if add_epss:
        max_ph = 0

        def scan_ph(node) -> None:
            nonlocal max_ph
            for name, _, val in node.props:
                if name == "AAPL,phandle" and len(val) == 4:
                    v = struct.unpack("<I", val)[0]
                    if v > max_ph:
                        max_ph = v
            for ch in node.children:
                scan_ph(ch)

        scan_ph(root)

        def next_ph() -> tuple[str, int, bytes]:
            nonlocal max_ph
            max_ph += 1
            return ("AAPL,phandle", 0, u32(max_ph))

        cpus_node = next(c for c in root.children if c.name == "cpus")
        for idx, c in enumerate(cpus_node.children):
            if any(p[0] == "qcom,freq-domain" for p in c.props):
                continue
            dom = 0 if idx < 4 else (1 if idx < 7 else 2)
            c.props.append(("qcom,freq-domain", 0, u32(3, dom, 4)))

        if not any(c.name == "soc" for c in root.children):
            epss = adt.Node()
            epss.props = [
                ("name", 0, cstr("qcom,cpufreq-hw")),
                next_ph(),
                ("compatible", 0, cstr("qcom,cpufreq-hw-epss")),
                ("reg", 0, u64(0x18591000, 0x1000, 0x18592000, 0x1000, 0x18593000, 0x1000)),
                ("qcom,lut-row-size", 0, u32(4)),
                ("qcom,skip-enable-check", 0, b""),
                ("#freq-domain-cells", 0, u32(2)),
            ]
            soc = adt.Node()
            soc.props = [
                ("name", 0, cstr("soc")),
                next_ph(),
                ("#address-cells", 0, u32(2)),
                ("#size-cells", 0, u32(2)),
            ]
            soc.children = [epss]
            root.children.append(soc)

    out_adt.write_bytes(adt.serialize(root))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kernel", type=Path, required=True)
    parser.add_argument("--output-root", type=Path, required=True)
    parser.add_argument("--profiles", nargs="+", choices=sorted(PROFILES),
                        default=["x1-pair", "big5-native", "big5-fast", "all8-fast", "big5-cpufreq-ro", "big5-cpufreq-big"])
    args = parser.parse_args()

    kernel = args.kernel.resolve()
    out_root = args.output_root.resolve()
    out_root.mkdir(parents=True, exist_ok=True)

    for p in (kernel, UI / "baseline.adt", UI / "shim-boot175.img", UI / "shim/Image",
              TEMPLATES / "boot.img", TEMPLATES / "vendor_boot.img"):
        if not p.is_file():
            raise SystemExit(f"missing required input: {p}")

    summary = {"kernel": str(kernel), "kernel_sha256": sha(kernel), "candidates": {}}
    for name in args.profiles:
        cfg = PROFILES[name]
        cmd = f"{BASE_CMD} {cfg['extra']}".encode("ascii")
        if len(cmd) > 607:
            raise SystemExit(f"{name}: cmdline too long ({len(cmd)} > 607)")

        cdir = out_root / name
        if cdir.exists():
            shutil.rmtree(cdir)
        cdir.mkdir(parents=True)

        adt_path = UI / "baseline.adt"
        if cfg.get("epss_adt") or cfg.get("fit_adt") or cfg.get("scale2x_adt"):
            adt_path = cdir / "custom.adt"
            customize_adt(
                UI / "baseline.adt",
                adt_path,
                add_epss=bool(cfg.get("epss_adt")),
                fit_1125=bool(cfg.get("fit_adt")),
                scale_720=bool(cfg.get("scale2x_adt")),
            )

        cmd_file = cdir / "cmdline.txt"
        cmd_file.write_bytes(cmd)
        payload = cdir / "SWEETXNU.payload"
        vendor = cdir / f"vendor-boot181-{name}.img"
        verification = cdir / "independent-verification.json"

        run([sys.executable, "tools/mkpayload.py", str(kernel), str(adt_path),
             str(payload), "--cmdline", cmd.decode("ascii")])
        run([sys.executable, "tools/mkminimalvendorboot.py", str(TEMPLATES / "vendor_boot.img"),
             str(payload), str(vendor)])
        run([sys.executable, "tools/verify-venus-bootstrap-image.py",
             "--kernel", str(kernel), "--shim-image", str(UI / "shim/Image"),
             "--boot", str(UI / "shim-boot175.img"), "--boot-template", str(TEMPLATES / "boot.img"),
             "--vendor-boot", str(vendor), "--vendor-template", str(TEMPLATES / "vendor_boot.img"),
             "--payload", str(payload), "--adt", str(adt_path),
             "--cmdline-file", str(cmd_file), "--output", str(verification)])

        vdata = json.loads(verification.read_text())
        if vdata.get("status") != "passed":
            raise SystemExit(f"{name}: independent verification failed")

        summary["candidates"][name] = {
            "description": cfg["desc"],
            "cmdline_bytes": len(cmd),
            "vendor_boot": str(vendor),
            "vendor_sha256": sha(vendor),
            "adt_bytes": adt_path.stat().st_size,
            "verification": "passed",
        }

    (out_root / "candidates-summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    print(json.dumps(summary, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
