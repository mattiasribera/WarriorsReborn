"""char_remaster: next-gen material maps for one character skin, built locally from the player's
own files (nothing game-derived ships: the inputs are the player's extracted model and texture pack,
the output goes to the player's data folder).

  python3 -m char_remaster --glb extracted/models/characters/<model>.glb \\
      --albedo <pack>/<hash>.png --out <data>/char-maps \\
      [--masters DIR] [--contract pbr|legacy] [--strength 0.6] [--legs denim|cotton|leather] [--dds --encoder PATH]

(run from tools/, or with tools/ on PYTHONPATH; needs numpy.)

Inputs: --glb, the character's .glb from tools/model_extract (`--chars`): its skinning tells
the body regions (tools/model_extract/regions.py), its UVs the islands; --albedo, the skin's colour
texture at the size the maps should have (best: the 2048 texture pack, .png, or a BC1/BC3/BC7 .dds
decoded through ImageMagick's `magick`). The runtime hash defaults to the albedo's file name.

Outputs, into --out (a texture pack of companions only, runtime/src/normal_maps.h):
  <hash>_n.png  detail normal map (OpenGL tangent space, alpha 255);
  <hash>_s.png  surface map, channels per --contract (packing.py: pbr = R roughness, G F0 scale,
                B material id x 16, A hair anisotropy; legacy = today's R intensity, G gloss);
  <hash>_h.png  hair data (packing.pack_hair: RG strand flow, B hair length, A strand id; hair.py),
                unless --no-hair;
  specular-pbr  empty marker (runtime/src/normal_maps.h) with --contract pbr;
  <hash>_n.dds, <hash>_s.dds (and _h.dds) with --dds (BC7, bc7enc via --encoder or $TEXPACK_BC_ENCODER).
and, with --masters DIR, the masters and previews: <hash>_materials.png (material ids), _overlay.png
(albedo tinted per material), _normal.png, _roughness.png, _f0.png, _height.png, _hairmask.png (scalp
yellow, beard orange, brows cyan), _flow.png (strand direction as hue).
--size 2048 enlarges a smaller albedo first. Every skin at once: `python3 -m char_remaster batch`
(batch.py).
Pass --out to the game as a --texture-pack before any other pack holding the same hash's _n / _s
(the first pack that has a map wins), with --normal-maps.
"""
import argparse
import os
import shutil
import subprocess
import sys
import time

import numpy as np

import texture_compress as tc  # noqa: F401  (find_encoder)
import texture_upscale as tu  # (read_png, write_png, PNGRAW)
import normal_from_albedo as nfa  # (write_dds)

from . import hair, imageops, maps, materials, packing

MARKER = "specular-pbr"   # runtime/src/normal_maps.h NORMAL_MAPS_PBR_MARKER: this pack's _s use the pbr contract


def read_image(path, pngraw=None):
    """H x W x 4 uint8 RGBA of a .png (pngraw helper, else magick) or anything magick decodes (.dds)."""
    exe = pngraw or tu.PNGRAW
    if path.lower().endswith(".png") and os.path.isfile(exe):
        tu.PNGRAW = exe
        return tu.read_png(path)
    magick = shutil.which("magick")
    if not magick:
        raise SystemExit("cannot decode %s: needs ImageMagick's magick (or runtime/build/pngraw for a .png)" % path)
    size = subprocess.run([magick, "identify", "-format", "%w %h\n", path], capture_output=True, check=True, text=True)
    w, h = map(int, size.stdout.split()[:2])
    raw = subprocess.run([magick, path + "[0]", "-depth", "8", "rgba:-"], capture_output=True, check=True).stdout
    return np.frombuffer(raw, dtype=np.uint8)[:w * h * 4].reshape(h, w, 4).copy()


def build_parser():
    p = argparse.ArgumentParser(prog="char_remaster", description=__doc__.split("\n\n")[0],
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--glb", required=True, help="the character's .glb (tools/model_extract --chars)")
    p.add_argument("--albedo", required=True, help="the skin's colour texture (.png or .dds), e.g. the 2048 texture pack's")
    p.add_argument("--hash", help="runtime texture hash (16 hex digits; default: the albedo's file name)")
    p.add_argument("--out", required=True, help="output pack directory (companions only)")
    p.add_argument("--masters", help="directory for the masters and debug previews")
    p.add_argument("--contract", choices=packing.CONTRACTS, default="pbr", help="_s channel layout (default pbr)")
    p.add_argument("--strength", type=float, default=0.6, help="detail normal strength (default 0.6)")
    p.add_argument("--legs", choices=("denim", "cotton", "leather"), default="denim", help="trousers material (default denim); bare legs stay skin")
    p.add_argument("--seed", type=int, default=0, help="procedural relief seed")
    p.add_argument("--dds", action="store_true", help="also write BC7 .dds maps (needs bc7enc)")
    p.add_argument("--encoder", help="bc7enc path (default $TEXPACK_BC_ENCODER or bc7enc on PATH)")
    p.add_argument("--pngraw", help="pngraw helper path (default runtime/build/pngraw)")
    p.add_argument("--size", type=int, default=0,
                   help="minimum map size: a smaller albedo is enlarged (Lanczos) first (e.g. 2048)")
    p.add_argument("--no-hair", action="store_true", help="skip the hair data (_h) and keep T2b's hair labels")
    return p


def upscale(rgba, size):
    """rgba enlarged (Lanczos, through ImageMagick's magick) so its longer side is at least `size`."""
    hgt, wid = rgba.shape[:2]
    if not size or max(hgt, wid) >= size:
        return rgba
    f = size / float(max(hgt, wid))
    nw, nh = int(round(wid * f)), int(round(hgt * f))
    magick = shutil.which("magick")
    if not magick:
        raise SystemExit("--size needs ImageMagick's magick to enlarge a %dx%d albedo" % (wid, hgt))
    raw = subprocess.run([magick, "-size", "%dx%d" % (wid, hgt), "-depth", "8", "rgba:-", "-filter", "Lanczos",
                          "-resize", "%dx%d!" % (nw, nh), "-depth", "8", "rgba:-"],
                         input=np.ascontiguousarray(rgba).tobytes(), capture_output=True, check=True).stdout
    return np.frombuffer(raw, dtype=np.uint8)[:nw * nh * 4].reshape(nh, nw, 4).copy()


def build_skin(glb, albedo_path, h, out_dir, masters=None, contract="pbr", strength=0.6, legs="denim", seed=0,
               size=0, pngraw=None, encoder=None, with_hair=True):
    """Build one skin's companions (_n, _s and, with_hair, _h) into out_dir; returns its stats dict."""
    t0 = time.time()
    rgba = upscale(read_image(albedo_path, pngraw), size)
    hgt, wid = rgba.shape[:2]
    albedo = rgba[..., :3].astype(np.float32) / 255.0
    char = materials.load_character(glb)
    layout = materials.Layout(char, wid, hgt)
    mat = materials.classify(layout, albedo, legs=legs)
    hb = None
    if with_hair:
        hb = hair.build(layout, albedo, mat, seed=seed)
        mat = hb["material"]
        on = hb["class"] > 0
        layout.strand_angle = np.where(on, hb["angle"], layout.strand_angle)
    out = maps.build(layout, mat, albedo, strength=strength, seed=seed,
                     hair_anisotropy=hb["anisotropy"] if hb else None)
    n_img = packing.pack_normal(out["normal"])
    s_img = packing.pack_spec(out["roughness"], out["f0"], out["material"], out["anisotropy"], contract)
    images = [("n", n_img), ("s", s_img)]
    if hb is not None:
        reach = max(4, int(round(16 * max(hgt, wid) / 2048.0)))
        # hair values are already 0 on the islands' other texels: the gutter copies its nearest island texel
        flow, length, strand = (imageops.dilate_islands(a, layout.isl, reach, fill=0)
                                for a in (hb["flow"], hb["length"], hb["strand"]))
        images.append(("h", packing.pack_hair(flow, length, strand)))
    os.makedirs(out_dir, exist_ok=True)
    for suffix, img in images:
        path = os.path.join(out_dir, "%s_%s.png" % (h, suffix))
        tu.write_png(path + ".tmp", img)
        os.replace(path + ".tmp", path)
        if encoder:
            nfa.write_dds(os.path.join(out_dir, "%s_%s.dds" % (h, suffix)), img, encoder)
    if masters:
        os.makedirs(masters, exist_ok=True)
        gray = lambda a: np.repeat(np.clip(np.round(a * 255), 0, 255).astype(np.uint8)[..., None], 3, axis=-1)  # noqa: E731
        hh = out["height"]
        hn = (hh - hh.min()) / max(float(hh.max() - hh.min()), 1e-6)
        previews = [("materials", gray(out["material"] / 16.0)), ("overlay", materials.overlay(rgba, mat)),
                    ("normal", n_img[..., :3]), ("roughness", gray(out["roughness"])),
                    ("f0", gray(out["f0"])), ("height", gray(hn)), ("s", s_img)]
        if hb is not None:
            previews += [("hairmask", hair_overlay(rgba, hb["class"], hb["coverage"])),
                         ("flow", hair.flow_preview(hb["flow"], rgba, hb["class"] > 0))]
        for name, img in previews:
            tu.write_png(os.path.join(masters, "%s_%s.png" % (h, name)), img)
    counts = np.bincount(mat.ravel(), minlength=len(packing.MATERIALS))
    stats = {"hash": h, "size": [wid, hgt], "islands": int(layout.isl.max()) + 1,
             "materials": {n: round(100.0 * c / mat.size, 2) for n, c in zip(packing.MATERIALS, counts) if c and n != "none"}}
    if hb is not None:
        stats["hair"] = hb["stats"]
        stats["warnings"] = hb["warnings"]
    stats["seconds"] = round(time.time() - t0, 1)
    return stats


def hair_overlay(rgba, cls, coverage):
    """H x W x 3 uint8: the albedo with scalp hair tinted yellow, beard / stubble orange, brows cyan."""
    col = np.asarray([(0, 0, 0), (255, 220, 0), (255, 90, 0), (0, 220, 255)], dtype=np.float32)[cls]
    a = rgba[..., :3].astype(np.float32)
    t = (0.6 * coverage)[..., None]
    out = np.where((cls > 0)[..., None], a * (1 - t) + col * t, a * 0.6)
    return np.clip(out, 0, 255).astype(np.uint8)


def main(argv=None):
    argv = sys.argv[1:] if argv is None else list(argv)
    if argv[:1] == ["batch"]:
        from . import batch
        return batch.main(argv[1:])
    args = build_parser().parse_args(argv)
    h = (args.hash or os.path.basename(args.albedo).split(".")[0].split("_")[0]).lower()
    if len(h) != 16 or any(c not in "0123456789abcdef" for c in h):
        raise SystemExit("not a runtime texture hash: %r (pass --hash)" % h)
    encoder = None
    if args.dds:
        encoder = tc.find_encoder(args.encoder)
        if not encoder:
            raise SystemExit("--dds needs bc7enc (--encoder or $%s)" % tc.ENCODER_ENV)
    st = build_skin(args.glb, args.albedo, h, args.out, masters=args.masters, contract=args.contract,
                    strength=args.strength, legs=args.legs, seed=args.seed, size=args.size, pngraw=args.pngraw,
                    encoder=encoder, with_hair=not args.no_hair)
    if args.contract == "pbr":
        open(os.path.join(args.out, MARKER), "a").close()
    share = ", ".join("%s %.1f%%" % kv for kv in st["materials"].items())
    hs = st.get("hair")
    extra = ("; hair %.1f%% of the head (scalp %.1f, beard %.1f, brows %.1f)" % (
        hs["hair_percent"], hs["scalp"], hs["beard"], hs["brows"])) if hs and "hair_percent" in hs else ""
    print("%s: %dx%d, %d islands, %s%s; %.1f s" % (h, st["size"][0], st["size"][1], st["islands"], share, extra,
                                                  st["seconds"]))
    for w in st.get("warnings", []):
        print("  warning: %s" % w)
    return 0


if __name__ == "__main__":
    sys.exit(main())
