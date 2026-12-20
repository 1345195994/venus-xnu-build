#!/usr/bin/env python3
"""Emit a small, stable Mi 11 hardware summary from a live DTB.

This consumes the allow-listed values from :mod:`fdt_inventory`.  It is
intentionally narrower than ``--all`` so a captured device tree can be kept
outside the repository without accidentally publishing calibration, serial or
MAC data.
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
from typing import Any

from fdt_inventory import parse


def _nodes(dtb: Path) -> list[dict[str, Any]]:
    return parse(dtb)["nodes"]


def _by_path(nodes: list[dict[str, Any]], path: str) -> dict[str, Any]:
    for node in nodes:
        if node["path"] == path:
            return node
    return {"path": path, "props": {}}


def _compatible(nodes: list[dict[str, Any]], needle: str) -> dict[str, Any]:
    for node in nodes:
        values = node.get("props", {}).get("compatible", [])
        if any(needle in value for value in values):
            return node
    return {"path": "", "props": {}}


def _reg_pairs(node: dict[str, Any], address_cells: int = 1, size_cells: int = 1) -> list[dict[str, int]]:
    values = node.get("props", {}).get("reg", [])
    stride = address_cells + size_cells
    if not isinstance(values, list) or stride == 0 or len(values) % stride:
        return []

    def cells(items: list[int]) -> int:
        value = 0
        for cell in items:
            value = (value << 32) | cell
        return value

    pairs = []
    for off in range(0, len(values), stride):
        pairs.append({
            "base": cells(values[off : off + address_cells]),
            "size": cells(values[off + address_cells : off + stride]),
        })
    return pairs


def _interrupts(node: dict[str, Any], cells: int = 3) -> list[dict[str, int]]:
    """Decode the standard GIC triplets without publishing other DTB data."""
    values = node.get("props", {}).get("interrupts", [])
    if not isinstance(values, list) or cells != 3 or len(values) % cells:
        return []
    return [
        {"type": values[offset], "id": values[offset + 1], "flags": values[offset + 2]}
        for offset in range(0, len(values), cells)
    ]


def _gpu_node(node: dict[str, Any], *, include_status: bool = False) -> dict[str, Any]:
    props = node.get("props", {})
    result: dict[str, Any] = {
        "node": node["path"],
        "compatible": props.get("compatible", []),
        "reg": _reg_pairs(node),
        "interrupts": _interrupts(node),
    }
    if "iommus" in props:
        result["iommus"] = props["iommus"]
    if "#iommu-cells" in props:
        result["iommu_cells"] = props["#iommu-cells"]
    if include_status:
        result["status"] = props.get("status", [])
    return result


def summarize(dtb: Path) -> dict[str, Any]:
    nodes = _nodes(dtb)
    root = _by_path(nodes, "/")
    soc = _by_path(nodes, "/soc")
    gic = _by_path(nodes, "/soc/interrupt-controller@17a00000")
    memory = _by_path(nodes, "/memory")
    ufs = _by_path(nodes, "/soc/ufshc@1d84000")
    ufs_phy = _by_path(nodes, "/soc/ufsphy_mem@1d87000")
    mdp = _by_path(nodes, "/soc/qcom,mdss_mdp@ae00000")
    dsi0 = _by_path(nodes, "/soc/qcom,mdss_dsi_ctrl0@ae94000")
    dsi1 = _by_path(nodes, "/soc/qcom,mdss_dsi_ctrl1@ae96000")
    spmi = _by_path(nodes, "/soc/qcom,spmi@c440000")
    touch = _by_path(nodes, "/soc/xiaomi_touch")
    cam = _compatible(nodes, "qcom,cam-cpas")
    gpucc = _by_path(nodes, "/soc/qcom,gpucc@3d90000")
    kgsl = _by_path(nodes, "/soc/qcom,kgsl-3d0@3d00000")
    gmu = _by_path(nodes, "/soc/qcom,gmu@3d69000")
    gpu_smmu = _by_path(nodes, "/soc/kgsl-smmu@3da0000")

    reserved = {}
    for node in nodes:
        path = node["path"]
        if not path.startswith("/reserved-memory/") or path.count("/") != 2:
            continue
        name = path.rsplit("/", 1)[1].split("@", 1)[0]
        pairs = _reg_pairs(node, 2, 2)
        if pairs:
            reserved[name] = pairs

    return {
        "source": str(dtb),
        "root": {
            "model": root.get("props", {}).get("model", []),
            "compatible": root.get("props", {}).get("compatible", []),
        },
        "soc": {
            "node": soc["path"],
            "gic": {"node": gic["path"], "reg": _reg_pairs(gic)},
            "memory": {"reg": _reg_pairs(memory, 2, 2)},
            "ufs": {
                "host": {"node": ufs["path"], "reg": _reg_pairs(ufs)},
                "phy": {"node": ufs_phy["path"], "reg": _reg_pairs(ufs_phy)},
                "lanes_per_direction": ufs_phy.get("props", {}).get("lanes-per-direction"),
            },
            "display": {
                "mdp": {"node": mdp["path"], "reg": _reg_pairs(mdp)},
                "dsi0": {"node": dsi0["path"], "reg": _reg_pairs(dsi0)},
                "dsi1": {"node": dsi1["path"], "reg": _reg_pairs(dsi1)},
            },
            "spmi": {"node": spmi["path"], "reg": _reg_pairs(spmi)},
            "touch": {"node": touch["path"], "props": touch.get("props", {})},
            "camera": {"node": cam["path"], "compatible": cam.get("props", {}).get("compatible", [])},
            "gpu": {
                "gpucc": _gpu_node(gpucc),
                "kgsl": _gpu_node(kgsl, include_status=True),
                "gmu": _gpu_node(gmu),
                "smmu": _gpu_node(gpu_smmu),
                "reserved_memory": reserved.get("pil_gpu_region", []),
            },
        },
        "reserved_memory": reserved,
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("dtb", type=Path)
    parser.add_argument("--json", action="store_true")
    args = parser.parse_args()
    result = summarize(args.dtb)
    if args.json:
        print(json.dumps(result, ensure_ascii=False, indent=2))
    else:
        print(f"model: {', '.join(result['root']['model'])}")
        for name, values in result["soc"].items():
            print(f"{name}: {json.dumps(values, ensure_ascii=False)}")
        print(f"reserved_memory: {json.dumps(result['reserved_memory'], ensure_ascii=False)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
