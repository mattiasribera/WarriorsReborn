"""Alternative character skins: grouping hints, texture region maps, previews and a browse page.

The glr 0x44 skin table gives each skin record a `group`: the hash of a bare item in Main.wad0
whose class-0x02 chunks name animations (".anm.b") and class-0x00 chunks name sound events
(footstep, grunt...), i.e. the moveset the skin plays with. Its animation-name prefixes hint at
the gang or role ("hurr_..." Hurricanes, "cop_..." police); the 0x44 `unknown` word is that
item's size. Level packs come from the `.pak` files that ship the skin's texture.

Outputs (game-derived; under the gitignored extracted/models/):
  skins/index.html                      browse page: every model with all its skins
  skins/index.json                      the same as data
  skins/regions/<tex>.json              region map record (head box in texels, pack name)
  skins/overlays/<tex>.png              texture tinted by region, head box, legend
  skins/thumbs/<tex>.png                128-px texture thumbnail
  skins/renders/<model>_<tex>.png       front view of the model wearing that skin
"""
import collections
import html
import json
import os
import re
import struct

from . import regions, render, xtex
from .container import parse_bare

GANGS = {"warr": "Warriors", "hurr": "Hurricanes", "hiha": "Hi-Hats", "bopp": "Boppers", "rogu": "Rogues",
         "turn": "Turnbull ACs", "dest": "Destroyers", "samo": "Satan's Mothers", "orph": "Orphans",
         "lizz": "Lizzies", "punk": "Punks", "fury": "Baseball Furies", "elec": "Electric Eliminators",
         "riff": "Riffs"}
ROLES = {"player": "uses player moves", "cop": "police", "baton": "police", "bum": "civilian",
         "bum2": "civilian", "drunk": "civilian", "loser": "civilian", "hooker": "civilian", "female": "civilian",
         "wheelchair": "civilian", "fat": "civilian"}
GENERIC = re.compile(r"^(gen|combo\d*[a-z]?|missing|pull|taunt|steal|neutral|knife|fire|fidget|face|combat|cmd|"
                     r"carhit|bottle|barrel|arrest|arrested|en|tackle|grab|baton|pb|weapon|jimmy)$")
ANIM_NAME = re.compile(rb"[a-z][a-z0-9_]{3,}")
THUMB = 128
RENDER_W, RENDER_H = 128, 160


def group_label(anim_names):
    """Grouping hint from a moveset's animation names: distinctive prefixes (most used first),
    the first one that names a gang (or the police), and the animation count."""
    c = collections.Counter(n.split("_")[0] for n in anim_names)
    prefixes = [p for p, _ in sorted(c.items(), key=lambda kv: (-kv[1], kv[0])) if not GENERIC.match(p)][:4]
    gang = next((GANGS[p] for p in prefixes if p in GANGS), None)
    role = next((ROLES[p] for p in prefixes if p in ROLES), None)
    return {"prefixes": prefixes, "gang_hint": gang, "role_hint": role, "animations": len(anim_names)}


def level_packs(sources):
    """Sorted unique `.pak` base names among source paths."""
    return sorted({os.path.splitext(os.path.basename(s))[0] for s in sources if s.endswith(".pak")})


def load_group_labels(root, group_hashes):
    """group hash -> group_label() of the bare item with that hash (first found), plus its file."""
    want, out = set(group_hashes), {}
    for dp, dn, fn in os.walk(root):
        dn.sort()
        for f in sorted(fn):
            path = os.path.join(dp, f)
            with open(path, "rb") as fh:
                head = fh.read(16)
            if len(head) < 16:
                continue
            h = struct.unpack_from("<I", head, 12)[0]
            if h not in want or h in out:
                continue
            with open(path, "rb") as fh:
                buf = fh.read()
            item = parse_bare(buf)
            if not item:
                continue
            names = []
            for ch in item.chunks:
                if ch.cls == 0x02:
                    m = ANIM_NAME.search(buf[ch.offset:ch.offset + ch.size])
                    if m:
                        names.append(m.group().decode())
            lab = group_label(names)
            lab["file"] = os.path.relpath(path, root)
            out[h] = lab
    return out


def unique_skins(records):
    """[(tex hash, [records])] in table order, one entry per distinct texture."""
    out = collections.OrderedDict()
    for r in records:
        out.setdefault(r.tex, []).append(r)
    return list(out.items())


def export_browse(out, models, textures, tex_assets, group_labels, log=print):
    """Region maps, overlays, thumbnails, renders, skins/index.json and skins/index.html.

    models: [{name, hash, char (skin.Character), skins: [(tex, [records])], missing: [tex]}]
    textures: tex hash -> decoded texture dict (cli._texture: png, w, h, format, path, source)."""
    d = os.path.join(out, "skins")
    for sub in ("regions", "overlays", "thumbs", "renders"):
        os.makedirs(os.path.join(d, sub), exist_ok=True)
    users = collections.defaultdict(list)
    for m in models:
        for tex, _ in m["skins"]:
            users[tex].append(m["name"])
    rasters, features, written = {}, {}, {}
    tri_regions = {}
    counts = collections.Counter()
    index = []
    for m in models:
        c = m["char"]
        fwd = regions.estimate_forward(c)
        tri_regions[m["name"]] = regions.triangle_regions(c, fwd)
        view = render.front_view(c, RENDER_W, RENDER_H, fwd)
        entry = {"name": m["name"], "hash": m["hash"], "vertices": len(c.positions),
                 "triangles": len(c.indices) // 3, "glb": "characters/%s.glb" % m["name"], "skins": [],
                 "missing_textures": ["%08x" % t for t in m["missing"]]}
        for k, (tex, recs) in enumerate(m["skins"]):
            t = textures[tex]
            w, h = t["w"], t["h"]
            tw, th, rgba = regions.png_rgba(t["png"])
            key = (m["name"], w, h)
            if key not in rasters:
                rasters[key] = regions.rasterize(c.uv0, c.indices, tri_regions[m["name"]], w, h)
                ft = regions.facial_triangles(c)
                features[key] = (regions.rasterize(c.uv0, [c.indices[3 * t + k] for t in ft for k in range(3)],
                                                   ["face"] * len(ft), w, h) if ft else None)
            rm = rasters[key]
            tname = "%08x" % tex
            if tex not in written:
                rh = xtex.runtime_hash(tex_assets[tex].data)
                rec = regions.texture_record(tex, w, h, rm, users[tex], runtime_hash=rh, features=features[key])
                rec["format"] = t["format"]
                rec["layout_from"] = m["name"]
                rec["level_packs"] = level_packs(tex_assets[tex].sources)
                with open(os.path.join(d, "regions", tname + ".json"), "w") as f:
                    json.dump(rec, f, indent=1)
                with open(os.path.join(d, "overlays", tname + ".png"), "wb") as f:
                    f.write(regions.overlay_png(rgba, rm, rec["head"]))
                with open(os.path.join(d, "thumbs", tname + ".png"), "wb") as f:
                    f.write(render.thumbnail(rgba, w, h, THUMB))
                written[tex] = rec
                counts["region_maps"] += 1
                counts["head_small"] += rec["head"]["small"]
                counts["head_shared_with_body"] += rec["head"]["shared_with_body"]
                counts["shared_between_models"] += len(set(users[tex])) > 1
            rec = written[tex]
            rpath = "skins/renders/%s_%s.png" % (m["name"], tname)
            with open(os.path.join(out, rpath), "wb") as f:
                f.write(render.shade(view, rgba, w, h))
            counts["renders"] += 1
            groups = []
            for r in recs:
                g = "%08x" % r.group
                if g not in [x["hash"] for x in groups]:
                    lab = dict(group_labels.get(r.group, {"prefixes": [], "gang_hint": None, "role_hint": None,
                                                          "animations": 0}))
                    lab["hash"] = g
                    groups.append(lab)
            head = rec["head"]
            entry["skins"].append({
                "variant": "skin%02d_%s" % (k, tname), "texture": tname, "size": [w, h], "format": t["format"],
                "runtime_hash": rec["runtime_hash"], "pack_name": rec["pack_name"],
                "record_ids": ["%08x" % r.id for r in recs], "own_skin": any(r.id == int(m["hash"], 16) for r in recs),
                "group": groups[0], "other_groups": groups[1:], "level_packs": rec["level_packs"],
                "used_by": sorted(set(users[tex])), "head_bbox": head["bbox"], "face_bbox": head["face_bbox"],
                "features_bbox": head["features_bbox"],
                "head_fraction": round(head["fraction"], 4), "head_small": head["small"],
                "head_shared_with_body": head["shared_with_body"],
                "png": os.path.relpath(t["path"], out), "thumbnail": "skins/thumbs/%s.png" % tname,
                "overlay": "skins/overlays/%s.png" % tname, "regions": "skins/regions/%s.json" % tname,
                "render": rpath})
        index.append(entry)
    fr = [r["head"]["fraction"] for r in written.values()]
    summary = dict(counts, models=len(index), skins=sum(len(e["skins"]) for e in index),
                   textures=len(written),
                   head_fraction_median=round(sorted(fr)[len(fr) // 2], 4) if fr else None,
                   head_fraction_range=[round(min(fr), 4), round(max(fr), 4)] if fr else None,
                   thresholds={"small_side": regions.SMALL_SIDE, "small_fraction": regions.SMALL_FRACTION,
                               "shared_fraction": regions.SHARED_FRACTION, "face_facing": regions.FACE_FACING})
    with open(os.path.join(d, "index.json"), "w") as f:
        json.dump({"summary": summary, "models": index}, f, indent=1)
    with open(os.path.join(d, "index.html"), "w") as f:
        f.write(browse_html(index, summary))
    log("skins: %d models, %d skins, %d region maps" % (summary["models"], summary["skins"], summary["textures"]))
    return summary, index


def _group_text(g):
    bits = [h for h in (g.get("gang_hint"), g.get("role_hint")) if h]
    if g.get("prefixes"):
        bits.append("anims: " + ", ".join(g["prefixes"]))
    return "moveset %s%s" % (g["hash"], " (" + "; ".join(bits) + ")" if bits else "")


def browse_html(index, summary):
    """A self-contained local page (relative image links into extracted/models/)."""
    e = html.escape
    css = ("body{font:13px sans-serif;background:#1d1d22;color:#ddd;margin:16px}"
           "h2{margin:24px 0 6px;font-size:16px}.m{border-top:1px solid #444;padding-top:8px}"
           ".row{display:flex;flex-wrap:wrap;gap:10px}.s{background:#2a2a31;padding:6px;width:236px}"
           ".s img{image-rendering:pixelated;vertical-align:top}.k{color:#999}.flag{color:#f96}"
           "code{color:#9cf}a{color:#9cf}input{width:300px}")
    js = ("function f(q){q=q.toLowerCase();for(const m of document.querySelectorAll('.m'))"
          "m.style.display=m.textContent.toLowerCase().includes(q)?'':'none'}")
    out = ["<!DOCTYPE html><html><head><meta charset='utf-8'><title>Warriors character skins</title>",
           "<style>%s</style><script>%s</script></head><body>" % (css, js),
           "<h1>Character skins</h1><p>%d models, %d skins, %d textures with region maps. Local, game-derived: "
           "do not publish. Region colours: <b style='color:#f22'>face</b>, <b style='color:#fc0'>hair / back of "
           "head</b>, <b style='color:#28f'>torso</b>, <b style='color:#2c3'>arms</b>, <b style='color:#c3f'>"
           "hands</b>, <b style='color:#0dd'>legs</b>; white box = head, black box = eyes/nose/mouth (facial "
           "joints). A replacement texture goes into a "
           "<code>--texture-pack DIR</code> as <code>DIR/&lt;pack name&gt;</code>.</p>"
           % (summary["models"], summary["skins"], summary["textures"]),
           "<p>Filter: <input oninput='f(this.value)' placeholder='name, hash, gang, pack'></p>"]
    for m in index:
        out.append("<div class='m' id='%s'><h2>%s <span class='k'>%s, %d verts, %d skins</span> "
                   "<a href='../%s'>.glb</a></h2>"
                   % (e(m["name"]), e(m["name"]), m["hash"], m["vertices"], len(m["skins"]), e(m["glb"])))
        if m["missing_textures"]:
            out.append("<p class='flag'>textures not found: %s</p>" % ", ".join(m["missing_textures"]))
        out.append("<div class='row'>")
        for s in m["skins"]:
            flags = [f for f, on in (("small head", s["head_small"]), ("head shares texels with body",
                                                                       s["head_shared_with_body"]),
                                     ("own pack skin", s["own_skin"])) if on]
            out.append(
                "<div class='s'><a href='../%s'><img src='../%s' width=128 height=160 title='front view'></a> "
                "<a href='../%s'><img src='../%s' width=128 title='texture'></a><br>"
                "<b>%s</b><br>tex <code>%s</code> %dx%d %s<br>pack name <code>%s</code><br>"
                "head box <code>%s</code> (%.1f%%)<br>features box <code>%s</code><br><span class='k'>%s</span><br>"
                "<span class='k'>packs: %s</span><br><span class='k'>used by: %s</span>%s<br>"
                "<a href='../%s'>overlay</a> · <a href='../%s'>regions json</a> · <a href='../%s'>png</a></div>"
                % (e(s["overlay"]), e(s["render"]), e(s["png"]), e(s["thumbnail"]), e(s["variant"]), s["texture"],
                   s["size"][0], s["size"][1], s["format"], s["pack_name"], s["head_bbox"],
                   100 * s["head_fraction"], s["features_bbox"], e(_group_text(s["group"])), e(", ".join(s["level_packs"]) or "-"),
                   e(", ".join(s["used_by"])), "<br><span class='flag'>%s</span>" % e(", ".join(flags)) if flags else "",
                   e(s["overlay"]), e(s["regions"]), e(s["png"])))
        out.append("</div></div>")
    out.append("</body></html>")
    return "\n".join(out)
