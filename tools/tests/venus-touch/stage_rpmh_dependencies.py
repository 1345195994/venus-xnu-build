#!/usr/bin/env python3
"""Stage real final-series headers for the RPMh TU's newer GMU extension."""
from __future__ import annotations

import importlib.util
from pathlib import Path
import shutil
import subprocess
import sys


def main() -> None:
    if len(sys.argv) != 2:
        raise SystemExit("usage: stage_rpmh_dependencies.py TEST_DIRECTORY")
    root = Path(__file__).resolve().parents[3]
    output = Path(sys.argv[1]).resolve()
    spec = importlib.util.spec_from_file_location("validate_repo", root / "tools/validate-repo.py")
    validate = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(validate)
    paths = set()
    for patch in (root / "xnu/patches").glob("*.patch"):
        for relative, creates, _ in validate.file_sections(patch.read_text(errors="surrogateescape")):
            if creates and relative.startswith("bsd/dev/venus_") and Path(relative).suffix in {".h", ".inc"}:
                paths.add(relative)
    if not paths or len({Path(path).name for path in paths}) != len(paths):
        raise SystemExit("missing or colliding final-series RPMh dependencies")
    subprocess.run(
        [sys.executable, str(root / "tools/xnu-series-file.py"), str(output), *sorted(paths)],
        check=True, stdout=subprocess.PIPE, text=True,
    )
    # xnu-series-file deliberately flattens requested paths. Recreate BSD's
    # include hierarchy so both <dev/...> and "venus_gpu/..." remain real.
    for relative in paths:
        target = output / Path(relative).relative_to("bsd")
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(output / Path(relative).name, target)
    print(f"RPMh: staged {len(paths)} final-series headers and owner includes")


if __name__ == "__main__":
    main()
