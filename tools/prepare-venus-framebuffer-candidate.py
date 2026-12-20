#!/usr/bin/env python3
"""Prepare a host-only Venus framebuffer-rate candidate.

This changes exactly one boot argument in the known UI candidate and rebuilds
the payload/vendor_boot pair locally. It never invokes fastboot, adb, reboot,
or any partition operation. The resulting image still uses the CPU framebuffer
and does not enable GPU, GMU, SMP, or CPU-frequency experiments.
"""
from __future__ import annotations

import argparse
import datetime as dt
import hashlib
import json
import shutil
import subprocess
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
BASE = ROOT / "backup/bootstrap174-20261108"
UI = BASE / "candidate175"
KERNEL = BASE / "ci42544318157/download/kernel.development.sweet"
TEMPLATES = BASE / "recovery-templates"


def sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(args: list[str]) -> None:
    subprocess.run(args, cwd=ROOT, check=True)


def parse_cmdline(path: Path) -> tuple[list[str], dict[str, str]]:
    raw = path.read_bytes()
    if not raw or b"\n" in raw or len(raw) != 596:
        raise SystemExit(f"unexpected UI command bytes: {path}")
    tokens = raw.decode("ascii").split(" ")
    pairs: dict[str, str] = {}
    for token in tokens:
        if "=" not in token:
            raise SystemExit(f"boot argument has no value: {token}")
        key, value = token.split("=", 1)
        if not key or key in pairs:
            raise SystemExit(f"duplicate or empty boot argument: {key}")
        pairs[key] = value
    return tokens, pairs


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rate", type=int, choices=(10, 30, 60), default=60)
    parser.add_argument("--stats", action="store_true",
                        help="replace the unused sweetnull slot with bounded sweetfb_stats=1")
    parser.add_argument("--output", type=Path,
                        default=BASE / "performance-next" / "fb-rate-60")
    args = parser.parse_args()
    out = args.output.resolve()
    if out.exists() and any(out.iterdir()):
        raise SystemExit(f"refusing non-empty output directory: {out}")
    out.mkdir(parents=True, exist_ok=True)

    for path in (KERNEL, TEMPLATES / "vendor_boot.img", TEMPLATES / "boot.img",
                 UI / "baseline.adt", UI / "cmdline.txt", UI / "shim-boot175.img",
                 UI / "shim/Image"):
        if not path.is_file():
            raise SystemExit(f"missing sealed input: {path}")

    old_tokens, old = parse_cmdline(UI / "cmdline.txt")
    if old.get("sweetfb_hz") != "10":
        raise SystemExit(f"expected current UI sweetfb_hz=10, got {old.get('sweetfb_hz')!r}")
    if old.get("sweetgpu") != "0" or old.get("sweetcpufreq") != "0":
        raise SystemExit("current UI GPU/CPU-frequency gates changed")
    new_tokens = [f"sweetfb_hz={args.rate}" if t.startswith("sweetfb_hz=") else t
                  for t in old_tokens]
    if args.stats:
        if "sweetfb_stats=1" in new_tokens or "sweetnull=-" not in new_tokens:
            raise SystemExit("stats candidate requires the current unused sweetnull=- slot")
        new_tokens = ["sweetfb_stats=1" if t == "sweetnull=-" else t for t in new_tokens]
    command = " ".join(new_tokens).encode("ascii")
    changes = [{"key": "sweetfb_hz", "before": old["sweetfb_hz"],
                "after": str(args.rate)}]
    if args.stats:
        changes.append({"key": "sweetnull", "before": "-", "after": "sweetfb_stats=1"})
    (out / "cmdline.txt").write_bytes(command)

    payload = out / "SWEETXNU.payload"
    vendor = out / f"vendor-boot175-fb{args.rate}.img"
    run([sys.executable, "tools/mkpayload.py", str(KERNEL), str(UI / "baseline.adt"),
         str(payload), "--cmdline", command.decode("ascii")])
    run([sys.executable, "tools/mkminimalvendorboot.py", str(TEMPLATES / "vendor_boot.img"),
         str(payload), str(vendor)])

    for rel in ("shim-boot175.img", "shim/Image"):
        target = out / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(UI / rel, target)

    verification = out / "independent-verification.json"
    run([sys.executable, "tools/verify-venus-bootstrap-image.py",
         "--kernel", str(KERNEL), "--shim-image", str(out / "shim/Image"),
         "--boot", str(out / "shim-boot175.img"), "--boot-template", str(TEMPLATES / "boot.img"),
         "--vendor-boot", str(vendor), "--vendor-template", str(TEMPLATES / "vendor_boot.img"),
         "--payload", str(payload), "--adt", str(UI / "baseline.adt"),
         "--cmdline-file", str(out / "cmdline.txt"), "--output", str(verification)])
    result = json.loads(verification.read_text())
    if result.get("status") != "passed":
        raise SystemExit("independent image verification did not pass")

    report = {
        "prepared_utc": dt.datetime.now(dt.timezone.utc).isoformat(),
        "scope": "host-only single-variable framebuffer-rate candidate",
        "device_operations": [],
        "base_ui_vendor_sha256": sha(UI / "vendor-boot175-ui.img"),
        "kernel_sha256": sha(KERNEL),
        "rate_hz": args.rate,
        "parameter_delta": changes,
        "unchanged": {
            "cpus": old["cpus"],
            "sweetgpu": old["sweetgpu"],
            "sweetcpufreq": old["sweetcpufreq"],
            "sweetfb_stats": args.stats,
            "touch": True,
            "adt": True,
            "kernel": True,
            "shim": True,
        },
        "renderer": "CPU framebuffer only; no A660/GMU enable",
        "acceptance_required": [
            "fresh boot attribution and persistent-log readback",
            "user point/scroll/back comparison against the restored UI control",
            "framebuffer stats with sweetfb_stats=1 or an equivalent bounded readback",
        ],
        "risk": "higher rates increase CPU copy work; stats adds bounded measurement overhead",
        "independent_verification": str(verification),
    }
    (out / "preparation-review.json").write_text(json.dumps(report, indent=2) + "\n")

    entries = []
    for path in sorted(out.rglob("*")):
        if path.is_file() and path.name != "manifest.json":
            entries.append({"path": str(path.relative_to(out)), "bytes": path.stat().st_size,
                            "sha256": sha(path)})
    (out / "manifest.json").write_text(json.dumps({
        "scope": "host-only; no device operations", "files": entries,
    }, indent=2) + "\n")
    print(json.dumps({"status": "passed", "output": str(out), "rate_hz": args.rate,
                      "vendor_boot": str(vendor), "command_bytes": len(command)}, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
