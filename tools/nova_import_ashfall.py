#!/usr/bin/env python3
"""
nova_import_ashfall.py - installs an ASHFALL bundle (made by ASHFALL's "EXPORT TO NOVA") into NOVA-LuminaRT.

Only needed for the zip route; the direct-folder route already writes into assets/Imported/ASHFALL.

  python tools/nova_import_ashfall.py ASHFALL_NOVA_bundle.zip            # install
  python tools/nova_import_ashfall.py ASHFALL_NOVA_bundle.zip --play     # install + launch play mode
  python tools/nova_import_ashfall.py --check                            # validate an installed bundle

What it does:
  1. unpacks into <NOVA>/assets/Imported/ASHFALL (old copy is moved to Imported/_ASHFALL_prev)
  2. replaces the {{ASHFALL_DIR}} placeholder in the scene with the real absolute path
  3. validates: every scene line parses, every referenced .glb / material / texture exists,
     every GLB has a valid header, smart-actor links point at existing guids
  4. optionally launches nova_guerrilla.exe --game <bundle>/nova_game.json
"""
import argparse
import json
import os
import shutil
import struct
import subprocess
import sys
import zipfile
from pathlib import Path

NOVA_ROOT = Path(__file__).resolve().parents[1]
DEST_REL = Path("assets") / "Imported" / "ASHFALL"
SCENE = "ASHFALL_World.nova.json"
PLACEHOLDER = "{{ASHFALL_DIR}}"


def install(zip_path: Path, dest: Path) -> None:
    if dest.exists():
        prev = dest.parent / "_ASHFALL_prev"
        if prev.exists():
            shutil.rmtree(prev)
        dest.rename(prev)
        print(f"previous import kept in {prev}")
    dest.mkdir(parents=True)
    with zipfile.ZipFile(zip_path) as z:
        for info in z.infolist():
            target = (dest / info.filename).resolve()
            if not str(target).startswith(str(dest.resolve())):
                raise SystemExit(f"refusing unsafe path in zip: {info.filename}")
            if info.is_dir():
                continue
            target.parent.mkdir(parents=True, exist_ok=True)
            with z.open(info) as src, open(target, "wb") as out:
                shutil.copyfileobj(src, out)
    scene = dest / SCENE
    text = scene.read_text(encoding="utf-8")
    abs_dir = str(dest.resolve()).replace("\\", "\\\\")
    text = text.replace(PLACEHOLDER, abs_dir)
    scene.write_text(text, encoding="utf-8")
    print(f"installed into {dest}")


def glb_ok(p: Path) -> bool:
    with open(p, "rb") as f:
        head = f.read(12)
    if len(head) < 12:
        return False
    magic, version, length = struct.unpack("<4sII", head)
    return magic == b"glTF" and version == 2 and length == p.stat().st_size


def check(dest: Path) -> int:
    errors, warnings = [], []
    scene = dest / SCENE
    if not scene.exists():
        print(f"missing {scene}")
        return 1
    lines = scene.read_text(encoding="utf-8").splitlines()
    ents, guids = [], set()
    for ln in lines:
        s = ln.strip().rstrip(",")
        if s.startswith('{"name"'):
            try:
                e = json.loads(s)
            except json.JSONDecodeError as ex:
                errors.append(f"entity line is not valid JSON: {ex}: {s[:90]}")
                continue
            ents.append(e)
            if "guid" in e:
                guids.add(e["guid"])
    assets = NOVA_ROOT / "assets"
    for e in ents:
        src = e.get("source", "")
        if PLACEHOLDER in src:
            errors.append(f"{e['name']}: unresolved placeholder")
        elif src:
            p = Path(src.replace("\\", os.sep) if os.sep != "\\" else src)
            if not p.exists():
                errors.append(f"{e['name']}: model not found {p}")
            elif p.suffix.lower() == ".glb" and not glb_ok(p):
                errors.append(f"{e['name']}: corrupt GLB {p.name}")
        mat = e.get("mat_asset", "")
        if mat:
            mp = assets / mat
            if not mp.exists():
                errors.append(f"{e['name']}: material not found {mat}")
            else:
                mj = json.loads(mp.read_text(encoding="utf-8"))
                for k, t in mj.get("textures", {}).items():
                    if t and not (assets / t).exists():
                        warnings.append(f"{mj['name']}: {k} texture missing {t}")
        for key in ("smart_lguid", "smart_lguid2"):
            g = e.get(key, 0)
            if g and g not in guids:
                errors.append(f"{e['name']}: {key} {g} points at no entity")
    kinds = {}
    for e in ents:
        kinds[e["kind"]] = kinds.get(e["kind"], 0) + 1
    print(f"{len(ents)} entities, kinds={kinds}, {len(errors)} errors, {len(warnings)} warnings")
    for m in errors[:40]:
        print("  ERROR  ", m)
    for m in sorted(set(warnings))[:20]:
        print("  warning", m)
    return 1 if errors else 0


def find_exe() -> Path | None:
    found = []
    for base in (NOVA_ROOT / "build", NOVA_ROOT / "dist"):
        if base.exists():
            found += list(base.rglob("nova_guerrilla.exe")) + list(base.rglob("nova_guerrilla"))
    found = [p for p in found if p.is_file()]
    return max(found, key=lambda p: p.stat().st_mtime) if found else None


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("zip", nargs="?", help="ASHFALL_NOVA_bundle.zip")
    ap.add_argument("--play", action="store_true", help="launch NOVA in play mode on the imported world")
    ap.add_argument("--check", action="store_true", help="only validate the installed bundle")
    args = ap.parse_args()
    dest = NOVA_ROOT / DEST_REL
    if args.zip and not args.check:
        install(Path(args.zip), dest)
    rc = check(dest)
    if args.play:
        exe = find_exe()
        if not exe:
            print("nova_guerrilla executable not found under build/ or dist/ - build NOVA first")
            return 1
        print(f"launching {exe}")
        subprocess.Popen([str(exe), "--game", str(dest / "nova_game.json")], cwd=str(exe.parent))
    return rc


if __name__ == "__main__":
    sys.exit(main())
