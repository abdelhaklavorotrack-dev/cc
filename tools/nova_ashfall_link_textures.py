#!/usr/bin/env python3
"""Links ASHFALL NOVA materials into the GLBs as external textures (../Textures/x.png).
NOVA applies mat_asset only to built-in entities, not to imported .glb, so the look must live in the GLB."""
import json, struct, sys
from pathlib import Path

d = Path(sys.argv[1] if len(sys.argv) > 1 else Path(__file__).resolve().parents[1] / "assets/Imported/ASHFALL")
mats = {}
for f in (d / "Materials").glob("*.nova.mat.json"):
    j = json.loads(f.read_text(encoding="utf-8"))
    mats[j["name"]] = j

def read_glb(p):
    b = p.read_bytes()
    jl = struct.unpack_from("<I", b, 12)[0]
    js = json.loads(b[20:20 + jl])
    rest = b[20 + jl:]
    return js, rest

def write_glb(p, js, rest):
    t = json.dumps(js, separators=(",", ":")).encode()
    t += b" " * ((4 - len(t) % 4) % 4)
    out = struct.pack("<III", 0x46546C67, 2, 12 + 8 + len(t) + len(rest)) + struct.pack("<II", len(t), 0x4E4F534A) + t + rest
    p.write_bytes(out)

changed = linked = 0
for p in sorted((d / "Models").glob("*.glb")):
    js, rest = read_glb(p)
    imgs, texs = js.setdefault("images", []), js.setdefault("textures", [])
    samp = js.setdefault("samplers", [])
    if not samp or samp[0].get("wrapS") != 10497:
        samp.insert(0, {"magFilter": 9729, "minFilter": 9987, "wrapS": 10497, "wrapT": 10497})
        for t in texs:
            if "sampler" in t: t["sampler"] += 1
    def tex(rel):
        uri = "../Textures/" + Path(rel).name
        for i, im in enumerate(imgs):
            if im.get("uri") == uri:
                for k, t in enumerate(texs):
                    if t.get("source") == i: return k
        imgs.append({"uri": uri, "mimeType": "image/png"})
        texs.append({"sampler": 0, "source": len(imgs) - 1})
        return len(texs) - 1
    hit = False
    for m in js.get("materials", []):
        j = mats.get(m.get("name"))
        if not j: continue
        pbr = m.setdefault("pbrMetallicRoughness", {})
        if "baseColorTexture" in pbr: continue          # props / movers already carry embedded maps
        t = j["textures"]
        if t.get("albedo"): pbr["baseColorTexture"] = {"index": tex(t["albedo"])}
        if t.get("normal"): m["normalTexture"] = {"index": tex(t["normal"]), "scale": j.get("normal_scale", 1.0)}
        mr = t.get("roughness") or t.get("metallic")
        if mr: pbr["metallicRoughnessTexture"] = {"index": tex(mr)}
        if t.get("ao"): m["occlusionTexture"] = {"index": tex(t["ao"]), "strength": j.get("ao_strength", 1.0)}
        pbr["baseColorFactor"] = j["albedo"]
        pbr["metallicFactor"], pbr["roughnessFactor"] = j["metallic"], j["roughness"]
        if j.get("alpha_mode") == "blend": m["alphaMode"] = "BLEND"
        elif j.get("alpha_mode") == "mask": m["alphaMode"], m["alphaCutoff"] = "MASK", j.get("alpha_cutoff", 0.5)
        hit = True; linked += 1
    if not imgs: js.pop("images"); js.pop("textures"); js.pop("samplers")
    if hit:
        write_glb(p, js, rest); changed += 1
print(f"{changed} GLBs updated, {linked} materials linked to textures")
