"""Command line: census (--list), static prop export and skinned character export to .glb.

  python3 tools/model_extract --wad extracted/wad --list
  python3 tools/model_extract --wad extracted/wad --out extracted/models
  python3 tools/model_extract --wad extracted/wad --out extracted/models --chars
  python3 tools/model_extract --wad extracted/wad --out extracted/models --chars --skins

Output (game-derived, keep it in the gitignored extracted/):
  <out>/props/<hash>.glb, <out>/props/index.json, <out>/textures/<hash>.png
  <out>/characters/<pack>_<hash>.glb (or <hash>.glb), <out>/characters/index.json
    (every alternative skin is a KHR_materials_variants material variant of the .glb)
  --skins: <out>/skins/index.html (browse page), index.json, regions/<tex>.json (head box),
    overlays/, thumbs/, renders/
"""
import argparse
import collections
import json
import os
import sys
import time

from . import bindings, container, gltf, mesh, skin, skins as skinmod, xtex


def _repo_root():
    here = os.path.dirname(os.path.abspath(__file__))
    return os.path.dirname(os.path.dirname(here))


CHECKED_KINDS = {"prop", "texture", "char", "multipart"}   # byte variants checked for these


def census(assets, stats):
    kinds = collections.Counter()
    copies = collections.Counter()
    variants = collections.Counter()
    for a in assets.values():
        kinds[a.kind] += 1
        copies[a.kind] += a.copies
        if a.variants > 1:
            variants[a.kind] += 1
    lines = ["files %(files)d: packs %(packs)d, bare items %(bare)d, other %(other)d" % stats,
             "%-14s %8s %10s %18s" % ("kind", "unique", "copies", "hash w/ >1 bytes")]
    for k, n in sorted(kinds.items(), key=lambda kv: -kv[1]):
        lines.append("%-14s %8d %10d %18s" % (k, n, copies[k], variants[k] if k in CHECKED_KINDS else "-"))
    return "\n".join(lines)


def _texture(cache, tex_assets, h, tex_dir):
    """Decode a texture once: dict(png, w, h, fmt, alpha) or dict(error)."""
    if h in cache:
        return cache[h]
    a = tex_assets.get(h)
    if a is None:
        r = {"error": "texture %08x not found in any pack" % h}
    else:
        try:
            w, hh, rgba, fmt = xtex.decode_texture_chunk(a.data)
            png = xtex.png_bytes(w, hh, rgba)
            path = os.path.join(tex_dir, "%08x.png" % h)
            with open(path, "wb") as f:
                f.write(png)
            r = {"png": png, "w": w, "h": hh, "format": xtex.format_name(xtex.fmt_code(fmt)),
                 "alpha": xtex.alpha_mode(rgba), "path": path, "source": a.source}
        except ValueError as e:
            r = {"error": "texture %08x: %s" % (h, e)}
    cache[h] = r
    return r


def export(wad, out, only=None, vertex_colors=False, log=print):
    t0 = time.time()
    assets, stats = container.walk(wad, kinds={"prop", "texture"})
    props = {a.hash: a for a in assets.values() if a.kind == "prop"}
    tex_assets = {a.hash: a for a in assets.values() if a.kind == "texture"}
    records, bind_src = bindings.load_bindings(wad)
    by_model = bindings.textures_by_model(records)
    log("walked %d files: %d unique props, %d unique textures, %d binding records from %s"
        % (stats["files"], len(props), len(tex_assets), len(records), ", ".join(bind_src) or "none"))

    prop_dir, tex_dir = os.path.join(out, "props"), os.path.join(out, "textures")
    os.makedirs(prop_dir, exist_ok=True)
    os.makedirs(tex_dir, exist_ok=True)
    cache, entries = {}, []
    counts = collections.Counter()
    for h in sorted(props):
        if only and h not in only:
            continue
        a = props[h]
        e = {"hash": "%08x" % h, "file": None, "source": a.source, "copies": a.copies,
             "byte_variants": a.variants}
        try:
            p = mesh.parse_static_prop(a.data)
            e.update(vertices=len(p.positions), triangles=len(p.indices) // 3, fvf="%#x" % p.fvf,
                     flag=p.flag, radius=round(p.radius, 4), uv_sets=(p.uv0 is not None) + (p.uv1 is not None))
            pairs = by_model.get(h, [])
            tex, status, reason = None, "untextured", None
            if not pairs:
                reason = "no binding record in the glr 0x46 table"
            elif not p.uv0:
                reason = "mesh has no UVs (FVF %#x)" % p.fvf
            elif not pairs[0][0]:
                reason = "binding record has no tex0"
            else:
                tex = _texture(cache, tex_assets, pairs[0][0], tex_dir)
                if "error" in tex:
                    reason, tex = tex["error"], None
                else:
                    status = "textured"
            e["textures"] = [{"hash": "%08x" % t0_, "secondary": "%08x" % t1 if t1 else None}
                             for t0_, t1 in pairs]
            if len(pairs) > 1:
                e["note"] = "several bindings; the first (table order) is applied, the rest are variants"
            if tex:
                e["base_color"] = {"hash": "%08x" % pairs[0][0], "png": os.path.relpath(tex["path"], out),
                                   "size": [tex["w"], tex["h"]], "format": tex["format"], "alpha_mode": tex["alpha"]}
            if reason:
                e["reason"] = reason
            yup = [mesh.zup_to_yup(v) for v in p.positions]
            nrm = [mesh.zup_to_yup(n) for n in p.normals] if p.normals else None
            glb = gltf.build_glb("prop_%08x" % h, yup, p.indices, normals=nrm, uv0=p.uv0, uv1=p.uv1,
                                 colors=p.colors if vertex_colors else None,
                                 texture_png=tex["png"] if tex else None,
                                 alpha_mode=tex["alpha"] if tex else "OPAQUE",
                                 texture_name="tex_%08x" % pairs[0][0] if tex else None,
                                 extras={"hash": "%08x" % h, "source": a.source})
            gltf.check_glb(glb)
            path = os.path.join(prop_dir, "%08x.glb" % h)
            with open(path, "wb") as f:
                f.write(glb)
            e["file"] = os.path.relpath(path, out)
            e["status"] = status
        except ValueError as ex:
            e["status"], e["reason"] = "failed", str(ex)
        counts[e["status"]] += 1
        entries.append(e)

    summary = {"total": len(entries), "textured": counts["textured"], "untextured": counts["untextured"],
               "failed": counts["failed"], "textures_written": sum(1 for t in cache.values() if "png" in t),
               "texture_errors": sorted({t["error"] for t in cache.values() if "error" in t}),
               "binding_sources": bind_src, "seconds": round(time.time() - t0, 1)}
    untextured = collections.Counter(e.get("reason") for e in entries if e["status"] == "untextured")
    summary["untextured_reasons"] = dict(untextured)
    with open(os.path.join(prop_dir, "index.json"), "w") as f:
        json.dump({"summary": summary, "props": entries}, f, indent=1)
    return summary, entries


def character_name(a):
    """<pack>_<hash> from the first .pak that ships the character, else <hash>."""
    for src in sorted(a.sources):
        if src.endswith(".pak"):
            return "%s_%08x" % (os.path.splitext(os.path.basename(src))[0], a.hash), src
    return "%08x" % a.hash, a.source


def _mesh_pack_extras(payload, joints_used, tex_assets, base_tex):
    """glTF node extras that let an edited copy go back into the game (tools/mesh_pack/warriors_blender.py,
    `mesh_pack from-gltf`): wmesh_hash, the --mesh-pack content hash of the original draw (the
    replacement's file name); wmesh_slots, the palette slots the original uses (a replacement may only
    use those: the others hold no matrix for this draw); texture_pack_hash, the --texture-pack hash of
    the default skin's texture (companion maps such as <hash>_n.png are named after it)."""
    out = {"wmesh_hash": "%016x" % skin.mesh_hash(payload),
           "wmesh_slots": sorted(j - skin.SLOT_TO_JOINT for j in joints_used)}
    t = tex_assets.get(base_tex) if base_tex is not None else None
    if t is not None:
        try:
            out["texture_pack_hash"] = "%016x" % xtex.runtime_hash(t.data)
        except ValueError:
            pass
    return out


def export_characters(wad, out, only=None, log=print, variants=True, skins=False):
    """Skinned characters to .glb. variants: every decodable alternative skin becomes a
    KHR_materials_variants variant of the .glb (the first is the default material). skins: also
    write the region maps, previews and browse page under <out>/skins (see skins.py)."""
    t0 = time.time()
    assets, stats = container.walk(wad, kinds={"char", "texture"})
    chars = {a.hash: a for a in assets.values() if a.kind == "char"}
    tex_assets = {a.hash: a for a in assets.values() if a.kind == "texture"}
    records, bind_src = bindings.load_skin_bindings(wad)
    log("walked %d files: %d unique characters, %d unique textures, %d skin records from %s"
        % (stats["files"], len(chars), len(tex_assets), len(records), ", ".join(bind_src) or "none"))

    char_dir, tex_dir = os.path.join(out, "characters"), os.path.join(out, "textures")
    os.makedirs(char_dir, exist_ok=True)
    os.makedirs(tex_dir, exist_ok=True)
    cache, entries, browse = {}, [], []
    counts, binding = collections.Counter(), collections.Counter()
    totals = collections.Counter()
    worst = {"bind_error": 0.0, "world_error": 0.0, "rest_residual": 0.0}
    for h in sorted(chars):
        if only and h not in only:
            continue
        a = chars[h]
        name, src = character_name(a)
        e = {"name": name, "hash": "%08x" % h, "item": "%08x" % a.item, "file": None, "source": src,
             "copies": a.copies, "byte_variants": a.variants, "skeleton": "real (default.xbe parent table)"}
        try:
            c = skin.parse_character(a.data)
            used = set()
            dropped = 0
            for slots, ws in zip(c.slots, c.weights):
                for sl, w in zip(slots, ws):
                    if w > 0:
                        if 0 <= sl < skin.PALETTE:
                            used.add(sl + skin.SLOT_TO_JOINT)
                        else:
                            dropped += 1
            e.update(vertices=len(c.positions), triangles=len(c.indices) // 3,
                     joints_used=[skin.JOINT_NAMES[j] for j in sorted(used)])
            if dropped and not used:
                e["note"] = ("all %d influences reference palette slot(s) >= %d, which have no matrix in the "
                             "file (a rigid draw?); bound to the pelvis" % (dropped, skin.PALETTE))
            elif dropped:
                e["note"] = ("%d influences reference palette slot(s) >= %d, which have no matrix; "
                             "dropped and the weights renormalized" % (dropped, skin.PALETTE))
            rig = skin.bind_skeleton(c.inverse_bind)
            pose = skin.parse_pose(a.siblings.get(container.CLASS_POSE, b""))
            resid = skin.rest_pose_residual(rig["local"], pose)
            e["bind_world_error"] = round(rig["max_world_error"], 7)
            e["rest_pose_bone_length_residual"] = None if resid is None else round(resid, 5)
            worst["world_error"] = max(worst["world_error"], rig["max_world_error"])
            if resid is not None:
                worst["rest_residual"] = max(worst["rest_residual"], resid)

            recs_all = bindings.skins_for(records, h, a.item)
            binding["by chunk id" if recs_all and recs_all[0].id == h else ("by model item" if recs_all else "none")] += 1
            e["skins"] = ["%08x" % r.tex for r in recs_all]
            tex, status, reason = None, "untextured", None
            uniq = skinmod.unique_skins(recs_all)
            good, missing = [], []
            for t_hash, recs in uniq:
                t = _texture(cache, tex_assets, t_hash, tex_dir)
                if "error" in t:
                    missing.append(t_hash)
                    if tex is None:
                        reason = t["error"]
                    continue
                good.append((t_hash, recs))
                if tex is None:
                    tex = (next(r for r in recs_all if r.tex == t_hash), t)
            if not recs_all:
                reason = "no skin record in the glr 0x44 table"
            if tex:
                r, t = tex
                status, reason = "textured", None
                e["base_color"] = {"hash": "%08x" % r.tex, "png": os.path.relpath(t["path"], out),
                                   "size": [t["w"], t["h"]], "format": t["format"], "alpha_mode": t["alpha"],
                                   "binding": "chunk id" if r.id == h else "model item (first skin in table order)"}
            if reason:
                e["reason"] = reason
            var = None
            if variants and tex:
                var = [{"name": "skin%02d_%08x" % (k, t_hash), "png": cache[t_hash]["png"],
                        "alpha_mode": cache[t_hash]["alpha"], "texture_name": "tex_%08x" % t_hash}
                       for k, (t_hash, _) in enumerate(good)]
                e["skin_variants"] = [{"variant": v["name"], "texture": "%08x" % t_hash,
                                       "record_ids": ["%08x" % r.id for r in recs],
                                       "groups": sorted({"%08x" % r.group for r in recs})}
                                      for v, (t_hash, recs) in zip(var, good)]
                totals["variants"] += len(var)
            if missing:
                e["missing_textures"] = ["%08x" % t_hash for t_hash in missing]
            extras = {"hash": "%08x" % h, "source": src}
            extras.update(_mesh_pack_extras(a.data, used, tex_assets, tex[0].tex if tex else None))
            e.update((k, v) for k, v in extras.items() if k != "hash" and k != "source")
            glb = skin.build_character_glb(name, c, texture_png=tex[1]["png"] if tex else None,
                                           alpha_mode=tex[1]["alpha"] if tex else "OPAQUE",
                                           texture_name="tex_%08x" % tex[0].tex if tex else None,
                                           extras=extras, variants=var)
            info = gltf.check_glb(glb)
            e["bind_error"] = info["bind_error"]
            worst["bind_error"] = max(worst["bind_error"], info["bind_error"])
            path = os.path.join(char_dir, name + ".glb")
            with open(path, "wb") as f:
                f.write(glb)
            e["file"] = os.path.relpath(path, out)
            e["bytes"] = len(glb)
            e["status"] = status
            totals["vertices"] += e["vertices"]
            totals["triangles"] += e["triangles"]
            totals["bytes"] += len(glb)
            if skins and good:
                browse.append({"name": name, "hash": "%08x" % h, "char": c, "skins": good, "missing": missing})
        except ValueError as ex:
            e["status"], e["reason"] = "failed", str(ex)
        counts[e["status"]] += 1
        entries.append(e)

    src_kind = collections.Counter("pack" if e["source"].endswith(".pak") else
                                   ("sector" if "/sectors/" in e["source"] else "bare item") for e in entries)
    summary = {"total": len(entries), "textured": counts["textured"], "untextured": counts["untextured"],
               "failed": counts["failed"], "binding": dict(binding), "sources": dict(src_kind),
               "distinct_payloads": len({hash(chars[int(e["hash"], 16)].data) for e in entries}),
               "vertices": totals["vertices"], "triangles": totals["triangles"], "glb_bytes": totals["bytes"],
               "skin_records": len(records), "binding_sources": bind_src, "variants": totals["variants"],
               "textures_written": sum(1 for t in cache.values() if "png" in t),
               "max_bind_error": worst["bind_error"], "max_bind_world_error": worst["world_error"],
               "max_rest_pose_bone_length_residual": round(worst["rest_residual"], 5),
               "texture_errors": sorted({t["error"] for t in cache.values() if "error" in t}),
               "skeleton": {"joints": len(skin.JOINT_NAMES), "names": list(skin.JOINT_NAMES),
                            "parents": list(skin.JOINT_PARENTS),
                            "provenance": "default.xbe: names at VA 0x40fd9c (pointer array 0x44c2f0), parents "
                                          "from FUN_00011e30 (AnimationSystem, read by FUN_00012e50); palette "
                                          "slot k = joint k + 2"},
               "seconds": round(time.time() - t0, 1)}
    if skins:
        labels = skinmod.load_group_labels(wad, {r.group for r in records})
        summary["skins"], _ = skinmod.export_browse(out, browse, cache, tex_assets, labels, log)
        summary["seconds"] = round(time.time() - t0, 1)
    with open(os.path.join(char_dir, "index.json"), "w") as f:
        json.dump({"summary": summary, "characters": entries}, f, indent=1)
    return summary, entries


def main(argv=None):
    root = _repo_root()
    ap = argparse.ArgumentParser(prog="model_extract", description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--wad", default=os.path.join(root, "extracted", "wad"), help="extracted WAD tree")
    ap.add_argument("--out", default=os.path.join(root, "extracted", "models"), help="output root")
    ap.add_argument("--list", action="store_true", help="print the asset census and exit")
    ap.add_argument("--only", nargs="*", help="export only these prop (or character) hashes (hex)")
    ap.add_argument("--chars", action="store_true", help="export skinned characters instead of props")
    ap.add_argument("--skins", action="store_true",
                    help="with --chars: region maps, previews and the browse page under <out>/skins")
    ap.add_argument("--no-variants", action="store_true",
                    help="with --chars: only the default skin in each .glb (no KHR_materials_variants)")
    ap.add_argument("--vertex-colors", action="store_true",
                    help="also export COLOR_0 (mostly black in this game; viewers multiply it in)")
    args = ap.parse_args(argv)
    if not os.path.isdir(args.wad):
        ap.error("no WAD tree at %s" % args.wad)
    if args.list:
        assets, stats = container.walk(args.wad, kinds=CHECKED_KINDS)
        print(census(assets, stats))
        return 0
    only = {int(x, 16) for x in args.only} if args.only else None
    if args.chars:
        summary, _ = export_characters(args.wad, args.out, only, variants=not args.no_variants, skins=args.skins)
        summary = {k: v for k, v in summary.items() if k != "skeleton"}
    else:
        summary, _ = export(args.wad, args.out, only, args.vertex_colors)
    print(json.dumps(summary, indent=1))
    return 0 if summary["failed"] == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
