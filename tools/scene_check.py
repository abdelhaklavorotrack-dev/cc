#!/usr/bin/env python3
"""NOVA scene regression check.

Proves that a refactor of the entity code changed nothing in what scenes load and save.

  1. Before the refactor, with the current build:
       python tools/scene_check.py run   --exe <nova_guerrilla.exe> --out scene_check/baseline  [scene dirs...]
  2. After the refactor, with the new build:
       python tools/scene_check.py run   --exe <nova_guerrilla.exe> --out scene_check/after     [scene dirs...]
  3. Compare:
       python tools/scene_check.py compare scene_check/baseline scene_check/after

`run` loads every scene (.nscene / .nova.json, Autosave folders skipped) with
`<exe> --headless --scene-check <in> <out>`, which finishes all model imports and saves.
It then runs the saved file through the same build a second time (<name>.rt.nscene): a
correct save/load pair reproduces it exactly, so `run` also reports save/load drift.

Default scene dirs: assets/Scenes. Exit code 0 = no differences.
"""

import argparse
import os
import re
import struct
import subprocess
import sys
from pathlib import Path

TAGS = {"SCNT": "scene graph", "PMSH": "editable meshes", "PMGD": "editable mesh owners", "INFO": "info",
        "ENTX": "entities", "SETX": "settings", "TERR": "terrains"}
IGNORED = {"INFO"}  # engine version + save time
NEW_IN_LATER_BUILDS = {"PMGD"}  # added by entity step 3.5: present only in newer saves, not a regression


def tag_name(t):
    return struct.pack("<I", t).decode("ascii", "replace")


def read_container(path):
    data = Path(path).read_bytes()
    if data[:8] != b"NOVASCN1":
        raise ValueError(f"{path}: not a NOVA scene")
    _ver, count = struct.unpack_from("<II", data, 8)
    at = 16
    chunks = {}
    for _ in range(count):
        tag, size, _crc = struct.unpack_from("<IQI", data, at)
        at += 16
        chunks[tag_name(tag)] = data[at:at + size]
        at += size
    return chunks


class R:
    def __init__(self, b):
        self.b, self.at = b, 0

    def take(self, fmt):
        v = struct.unpack_from(fmt, self.b, self.at)
        self.at += struct.calcsize(fmt)
        return v

    def u32(self):
        return self.take("<I")[0]

    def u64(self):
        return self.take("<Q")[0]

    def s(self):
        n = self.u32()
        v = self.b[self.at:self.at + n].decode("utf-8", "replace")
        self.at += n
        return v


def read_record(r):
    out = {}
    for _ in range(r.u32()):
        k = r.s()
        t = r.take("<B")[0]
        if t == 1:
            v = r.take("<f")[0]
        elif t == 2:
            v = r.take("<i")[0]
        elif t == 3:
            v = r.u64()
        elif t == 4:
            v = bool(r.take("<B")[0])
        elif t == 5:
            v = r.s()
        elif t in (6, 7, 8):
            v = list(r.take("<" + "f" * (t - 4)))
        else:
            raise ValueError(f"unknown field type {t}")
        out[k] = v
    return out


def read_entx(b):
    r = R(b)
    ents = []
    for _ in range(r.u32()):
        guid = r.u64()
        name = r.s()
        ents.append((guid, name, read_record(r)))
    return ents


def close(a, b):
    if isinstance(a, float) and isinstance(b, float):
        return a == b or abs(a - b) <= 1e-5 * max(1.0, abs(a), abs(b))
    if isinstance(a, list) and isinstance(b, list):
        return len(a) == len(b) and all(close(x, y) for x, y in zip(a, b))
    return a == b


def compare_files(fa, fb, label):
    """Returns a list of human-readable differences."""
    diffs = []
    ca, cb = read_container(fa), read_container(fb)
    for t in sorted(set(ca) | set(cb)):
        if t in IGNORED:
            continue
        if t in NEW_IN_LATER_BUILDS and t not in ca:
            continue
        if t not in ca or t not in cb:
            diffs.append(f"chunk {t} ({TAGS.get(t, '?')}) only in {'A' if t in ca else 'B'}")
    # Entities: matched by position; GUIDs generated for old scenes differ run to run, so map A guid -> B guid.
    guid_map = {}
    if "ENTX" in ca and "ENTX" in cb:
        ea, eb = read_entx(ca["ENTX"]), read_entx(cb["ENTX"])
        if len(ea) != len(eb):
            diffs.append(f"entity count {len(ea)} -> {len(eb)}")
        for (ga, _, _), (gb, _, _) in zip(ea, eb):
            guid_map[ga] = gb
        for i, ((ga, na, ra), (gb, nb, rb)) in enumerate(zip(ea, eb)):
            if na != nb:
                diffs.append(f"entity #{i}: name '{na}' -> '{nb}'")
            for k in sorted(set(ra) | set(rb)):
                if k not in ra or k not in rb:
                    diffs.append(f"entity #{i} '{na}': field '{k}' only in {'A' if k in ra else 'B'}")
                    continue
                va, vb = ra[k], rb[k]
                if isinstance(va, int) and not isinstance(va, bool) and va in guid_map:
                    va = guid_map[va]
                if not close(va, vb):
                    diffs.append(f"entity #{i} '{na}': {k} = {va!r} -> {vb!r}")
    # Scene graph text: same text once A's guids are renamed to B's.
    if "SCNT" in ca and "SCNT" in cb:
        ta = ca["SCNT"].decode("utf-8", "replace")
        tb = cb["SCNT"].decode("utf-8", "replace")
        if guid_map:
            ta = re.sub(r"\d{6,20}", lambda m: str(guid_map.get(int(m.group(0)), m.group(0))), ta)
        if ta != tb:
            la, lb = ta.splitlines(), tb.splitlines()
            shown = 0
            for i in range(max(len(la), len(lb))):
                a = la[i] if i < len(la) else "<none>"
                b = lb[i] if i < len(lb) else "<none>"
                if a != b:
                    diffs.append(f"SCNT line {i + 1}:\n      A: {a[:300]}\n      B: {b[:300]}")
                    shown += 1
                    if shown >= 10:
                        diffs.append("SCNT: more lines differ...")
                        break
    for t in ("PMSH", "SETX", "TERR"):
        if t in ca and t in cb and ca[t] != cb[t]:
            if t == "SETX":
                ra, rb = read_record(R(ca[t])), read_record(R(cb[t]))
                for k in sorted(set(ra) | set(rb)):
                    if k not in ra or k not in rb or not close(ra[k], rb[k]):
                        diffs.append(f"setting {k}: {ra.get(k, '<none>')!r} -> {rb.get(k, '<none>')!r}")
            else:
                diffs.append(f"chunk {t} ({TAGS[t]}) bytes differ ({len(ca[t])} -> {len(cb[t])})")
    return [f"[{label}] {d}" for d in diffs]


def find_scenes(dirs):
    out = []
    for d in dirs:
        for p in sorted(Path(d).rglob("*")):
            if "Autosave" in p.parts or not p.is_file():
                continue
            if p.suffix == ".nscene" or p.name.endswith(".nova.json"):
                out.append(p)
    return out


def safe_name(p, root):
    try:
        rel = p.relative_to(root)
    except ValueError:
        rel = Path(p.name)
    return re.sub(r"[^A-Za-z0-9._-]+", "_", str(rel.with_suffix("")))


def cmd_run(a):
    exe = Path(a.exe)
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    dirs = a.dirs or ["assets/Scenes"]
    scenes = find_scenes(dirs)
    if not scenes:
        print("no scenes found in", dirs)
        return 1
    failures, drift = 0, []
    for s in scenes:
        name = safe_name(s, Path(dirs[0]))
        dst = out / (name + ".nscene")
        rt = out / (name + ".rt.nscene")
        for src, dest in ((s, dst), (dst, rt)):
            r = subprocess.run([str(exe), "--headless", "--scene-check", str(src), str(dest)],
                               cwd=a.cwd or None, timeout=900, capture_output=True, text=True)
            if r.returncode != 0 or not dest.exists():
                print(f"FAILED  {src}  (exit {r.returncode})")
                failures += 1
                break
        else:
            d = compare_files(dst, rt, name + " save->load->save")
            drift += d
            print(f"ok      {s}" + ("" if not d else f"  ({len(d)} save/load drift)"))
    for d in drift:
        print(d)
    print(f"\n{len(scenes)} scenes, {failures} failed, {len(drift)} save/load differences -> {out}")
    return 1 if failures or drift else 0


def cmd_compare(a):
    A, B = Path(a.a), Path(a.b)
    names = sorted(p.name for p in A.glob("*.nscene") if not p.name.endswith(".rt.nscene"))
    all_diffs = []
    for n in names:
        if not (B / n).exists():
            all_diffs.append(f"[{n}] missing in {B}")
            continue
        all_diffs += compare_files(A / n, B / n, n)
    for d in all_diffs:
        print(d)
    print(f"\n{len(names)} scenes compared, {len(all_diffs)} differences")
    return 1 if all_diffs else 0


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("run")
    r.add_argument("--exe", required=True)
    r.add_argument("--out", required=True)
    r.add_argument("--cwd", default=None, help="working folder for the exe (default: current)")
    r.add_argument("dirs", nargs="*")
    c = sub.add_parser("compare")
    c.add_argument("a")
    c.add_argument("b")
    a = p.parse_args()
    return cmd_run(a) if a.cmd == "run" else cmd_compare(a)


if __name__ == "__main__":
    sys.exit(main())
