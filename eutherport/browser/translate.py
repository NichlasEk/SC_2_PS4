#!/usr/bin/env python3
"""WASI Python entry point run inside browser python.wasm to lift StarCraft: Brood War binaries -> /work/out/*.c."""
import os
import sys
from pathlib import Path


def main():
    work = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("/work")
    os.environ["RECOMP_PURE_DECODER"] = "1"
    sys.path.insert(0, str(work))
    import lift_x86
    pe_specs = [
        (work / "slus_207_12.elf", None),       # StarCraft.exe passed via GradiusTranslator.translateElf
        (work / "storm.dll", 0x01000000),
        (work / "smackw32.dll", 0x01100000),
        (work / "standard.snp", 0x01200000),
    ]
    out_dir = work / "out"
    out_dir.mkdir(parents=True, exist_ok=True)
    lift_x86.discover_and_lift(pe_specs, out_dir, num_chunks=16)


if __name__ == "__main__":
    main()
