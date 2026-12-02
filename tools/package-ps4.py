#!/usr/bin/env python3
"""Build a PS4 fPKG for StarCraft (static recomp). Game data is included with --include-data."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import xml.etree.ElementTree as ET


def find_pkgtool(sdk: Path) -> Path:
    candidates = [
        sdk / "bin/linux/PkgTool.Core",
        Path("/run/media/nichlas/Kingston1TB/ps4-scummvm/PkgTool.Core-linux-x64-0.2.231/PkgTool.Core"),
    ]
    for c in candidates:
        if c.is_file() and os.access(c, os.X_OK):
            return c
    raise SystemExit("Missing PkgTool.Core (checked OpenOrbis SDK and local ps4-scummvm)")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--include-data", action="store_true", help="Bundle extracted/game into /app0/app")
    ap.add_argument("--title", default="StarCraft")
    ap.add_argument("--title-id", default="STCR00001")
    ap.add_argument("--content-id", default="IV0000-STCR00001_00-STARCRAFTRECOMP1")
    args = ap.parse_args()

    recomp_dir = Path(__file__).resolve().parents[1]
    sdk = Path(os.environ.get("OO_PS4_TOOLCHAIN", "/opt/openorbis/OpenOrbis/PS4Toolchain"))
    tool = find_pkgtool(sdk)

    eboot = recomp_dir / "build-ps4/runtime/eboot.bin"
    if not eboot.is_file():
        raise SystemExit(f"Missing {eboot} — run tools/build-ps4.sh first")

    dist = recomp_dir / "build-ps4/dist"
    dist.mkdir(parents=True, exist_ok=True)
    stage = Path(tempfile.mkdtemp(prefix="starcraft-pkg-", dir=recomp_dir / "build-ps4"))

    files: list[str] = []
    env = os.environ.copy()
    extract_dir = recomp_dir / "build-ps4/.dotnet-extract"
    extract_dir.mkdir(parents=True, exist_ok=True)
    env["DOTNET_BUNDLE_EXTRACT_BASE_DIR"] = str(extract_dir)

    def run(*cmd):
        subprocess.run([str(x) for x in cmd], cwd=stage, env=env, check=True)

    def copy(src: Path, rel: str):
        dst = stage / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src, dst)
        files.append(rel)

    copy(eboot, "eboot.bin")

    # Standard OpenOrbis runtime PRX modules (required on physical PS4)
    hello = sdk / "samples/hello_world"
    for rel in ("sce_sys/about/right.sprx", "sce_module/libc.prx", "sce_module/libSceFios2.prx"):
        src = hello / rel
        if src.is_file():
            copy(src, rel)

    # PS4 icon0.png (512x512 PNG24) & pic1.png (1920x1080 PNG24)
    is_bw = "brood" in args.title.lower()
    icon = recomp_dir / ("assets/icon0_bw.png" if is_bw else "assets/icon0.png")
    pic1 = recomp_dir / ("assets/pic1_bw.png" if is_bw else "assets/pic1.png")
    if not icon.is_file():
        icon = recomp_dir / "assets/icon0.png"
    if not pic1.is_file():
        pic1 = recomp_dir / "assets/pic1.png"
    if icon.is_file():
        copy(icon, "sce_sys/icon0.png")
    if pic1.is_file():
        copy(pic1, "sce_sys/pic1.png")

    # Bundle game data under /app0/app/
    if args.include_data:
        app_dir = recomp_dir / "extracted/game"
        if not (app_dir / "StarCraft.exe").is_file():
            raise SystemExit(f"Missing game data in {app_dir}")
        for src in sorted(app_dir.rglob("*")):
            if src.is_file():
                rel_path = src.relative_to(app_dir).as_posix()
                # Skip temporary local save/character files from Linux testing
                if rel_path.lower().startswith(("characters/", "save/")):
                    continue
                copy(src, "app/" + rel_path)

    # Generate param.sfo
    sfo = stage / "sce_sys/param.sfo"
    sfo.parent.mkdir(parents=True, exist_ok=True)
    run(tool, "sfo_new", sfo)
    for key, kind, size, val in [
        ("APP_TYPE", "Integer", "4", "1"),
        ("APP_VER", "Utf8", "8", "01.00"),
        ("ATTRIBUTE", "Integer", "4", "0"),
        ("CATEGORY", "Utf8", "4", "gd"),
        ("CONTENT_ID", "Utf8", "48", args.content_id),
        ("DOWNLOAD_DATA_SIZE", "Integer", "4", "0"),
        ("SYSTEM_VER", "Integer", "4", "0"),
        ("TITLE", "Utf8", "128", args.title),
        ("TITLE_ID", "Utf8", "12", args.title_id),
        ("VERSION", "Utf8", "8", "01.00"),
    ]:
        run(tool, "sfo_setentry", sfo, key, "--type", kind, "--maxsize", size, "--value", val)
    files.append("sce_sys/param.sfo")

    # Build GP4 project XML directly (handles spaces & deep trees cleanly)
    project = ET.Element("psproject", fmt="gp4", version="1000")
    volume = ET.SubElement(project, "volume")
    ET.SubElement(volume, "volume_type").text = "pkg_ps4_app"
    ET.SubElement(volume, "volume_id").text = "PS4VOLUME"
    ET.SubElement(volume, "volume_ts").text = "2026-12-01 00:00:00"
    ET.SubElement(
        volume,
        "package",
        content_id=args.content_id,
        passcode="0" * 32,
        storage_type="digital50",
        app_type="full",
    )
    nodes = ET.SubElement(project, "files", img_no="0")
    dirs = ET.SubElement(project, "rootdir")
    for rel in files:
        ET.SubElement(nodes, "file", targ_path=rel, orig_path=str(stage / rel))
        parent = dirs
        for part in Path(rel).parts[:-1]:
            child = next((x for x in parent if x.get("targ_name") == part), None)
            if child is None:
                child = ET.SubElement(parent, "dir", targ_name=part)
            parent = child
    tree = ET.ElementTree(project)
    ET.indent(tree)
    tree.write(stage / "project.gp4", encoding="utf-8", xml_declaration=True)

    run(tool, "pkg_build", "project.gp4", stage)

    out_name = "StarCraft-PS4-Private-Test.pkg" if args.include_data else "StarCraft-PS4-NoData.pkg"
    pkg_out = dist / out_name
    shutil.copyfile(stage / f"{args.content_id}.pkg", pkg_out)
    run(tool, "pkg_validate", pkg_out)

    with pkg_out.open("rb") as f:
        digest = hashlib.file_digest(f, "sha256").hexdigest()
    manifest = {
        "package": str(pkg_out),
        "content_id": args.content_id,
        "title_id": args.title_id,
        "title": args.title,
        "size_bytes": pkg_out.stat().st_size,
        "sha256": digest,
        "contains_game_data": args.include_data,
        "file_count": len(files),
    }
    pkg_out.with_suffix(".manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    pkg_out.with_suffix(".pkg.sha256").write_text(f"{digest}  {pkg_out.name}\n")
    shutil.rmtree(stage, ignore_errors=True)
    print(f"Built & validated: {pkg_out} ({pkg_out.stat().st_size / (1024*1024):.1f} MB)")
    print(f"SHA-256: {digest}")


if __name__ == "__main__":
    main()
