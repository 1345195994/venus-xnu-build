#!/usr/bin/env python3
"""Validate that a local build is still scoped to Xiaomi Mi 11 `venus`."""

from __future__ import annotations

import argparse
import json
from pathlib import Path


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--profile", type=Path, default=Path("devices/venus/profile.json"))
    args = parser.parse_args()
    profile = json.loads(args.profile.read_text())
    errors: list[str] = []
    device = profile.get("device", {})
    soc = profile.get("soc", {})
    if device.get("codename") != "venus":
        errors.append("device.codename must be venus")
    if soc.get("qualcomm") != "SM8350":
        errors.append("soc.qualcomm must be SM8350")
    if profile.get("port", {}).get("verified_on_hardware"):
        errors.append("verified_on_hardware cannot be true before a readback is recorded")
    state = profile.get("port", {}).get("state")
    if state not in {"inventory-only", "hardware-inventory", "shim-diagnostic"}:
        errors.append("port.state must be inventory-only, hardware-inventory, or shim-diagnostic")
    if errors:
        for error in errors:
            print(f"ERROR: {error}")
        return 1
    print(f"venus profile preflight: PASS (state={state}; iOS boot remains unverified)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
