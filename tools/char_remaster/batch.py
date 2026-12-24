"""char_remaster batch: the companions (_n, _s and the hair data _h) of EVERY character skin, built
locally from the player's own files.

  python3 -m char_remaster batch --models extracted/models --pack <data>/texpack-v4 \\
      --pack-out <data>/char-maps-all [--size 2048] [--jobs 4] [--select HASH|MODEL,...] [--no-hair] [--masters DIR]

The skins come from tools/model_extract's skin index (<models>/skins/index.json: every character
model's .glb and the runtime hash of each skin it wears). One job per skin hash (a skin worn by
several models is built once, on the model that owns it), its albedo the first --pack folder with
<hash>.png (or .dds). The run is resumable: a skin whose _n, _s and _h are newer than its albedo,
its .glb and this tool's sources is skipped (--force rebuilds). Jobs run in --jobs worker processes.
Before building, the free disk space is checked against the estimated output; the run stops if it
would leave less than --keep-free-gb (30 GB). <pack-out>/hair-summary.json lists per skin its model,
hair share (scalp, beard, brows), has_hair, warnings and timing, rewritten as jobs finish.
The output folder gets the `specular-pbr` marker (runtime/src/normal_maps.h): its _s use the pbr
contract. Everything written is derived from the player's copy of the game: keep it to yourself.
"""
import argparse
import json
import multiprocessing
import os
import shutil
import sys
import time

PER_SKIN_BYTES = 24 << 20      # _n + _s + _h PNGs of a 2048 skin (measured ~ 6.8 + 1.5 + ~8 MB), rounded up
SUFFIXES = ("n", "s", "h")
SUMMARY = "hair-summary.json"


def _albedo(packs, name):
    base = name.rsplit(".", 1)[0]
    for d in packs:
        for ext in (".png", ".dds"):
            p = os.path.join(d, base + ext)
            if os.path.isfile(p):
                return p
    return None


def plan(models_dir, packs):
    """(jobs, missing): one job per skin runtime hash {hash, model, glb, albedo, group} (the owning
    model preferred, then the first with a .glb); missing: skins without a .glb or an albedo."""
    with open(os.path.join(models_dir, "skins", "index.json")) as f:
        index = json.load(f)
    cands = {}
    for m in index["models"]:
        glb = os.path.join(models_dir, m["glb"])
        for s in m["skins"]:
            cands.setdefault(s["runtime_hash"], []).append((m, s, glb if os.path.isfile(glb) else None))
    jobs, missing = [], []
    for h, lst in cands.items():
        usable = [c for c in lst if c[2]]
        usable.sort(key=lambda c: not c[1].get("own_skin"))
        albedo = _albedo(packs, lst[0][1].get("pack_name", h + ".png"))
        if not usable or not albedo:
            missing.append({"hash": h, "model": lst[0][0]["name"],
                            "reason": "no albedo in the packs" if usable else "no .glb"})
            continue
        m, s, glb = usable[0]
        g = s.get("group") or {}
        jobs.append({"hash": h, "model": m["name"], "glb": glb, "albedo": albedo,
                     "group": {"prefixes": g.get("prefixes") or [], "gang": g.get("gang_hint"),
                               "role": g.get("role_hint")}})
    jobs.sort(key=lambda j: j["hash"])
    return jobs, missing


def up_to_date(outputs, inputs):
    """True when every output exists and none is older than the newest input."""
    try:
        oldest = min(os.path.getmtime(o) for o in outputs)
    except OSError:
        return False
    newest = max((os.path.getmtime(i) for i in inputs if os.path.exists(i)), default=0)
    return oldest >= newest


def disk_check(free, jobs, per_skin, keep):
    """None when building `jobs` skins of ~per_skin bytes leaves at least `keep` bytes free, else why not."""
    need = jobs * per_skin
    left = free - need
    if left < keep:
        return ("building %d skins needs ~%.1f GB and would leave %.1f GB free (< %d GB): stopping"
                % (jobs, need / 2 ** 30, left / 2 ** 30, keep // 2 ** 30))
    return None


def _sources():
    here = os.path.dirname(os.path.abspath(__file__))
    return [os.path.join(here, f) for f in os.listdir(here) if f.endswith(".py")]


def _work(args):
    job, opts = args
    os.environ.setdefault("OMP_NUM_THREADS", "1")
    from . import cli
    t0 = time.time()
    rec = {"hash": job["hash"], "model": job["model"], "group": job["group"], "albedo": os.path.basename(job["albedo"])}
    try:
        masters = os.path.join(opts["masters"], job["hash"]) if opts["masters"] else None
        st = cli.build_skin(job["glb"], job["albedo"], job["hash"], opts["out"], masters=masters,
                            contract="pbr", size=opts["size"], pngraw=opts["pngraw"], seed=opts["seed"],
                            with_hair=opts["hair"])
        hs = st.get("hair", {})
        rec.update(status="built", size=st["size"], hair_percent=hs.get("hair_percent", 0.0),
                   has_hair=hs.get("has_hair", False), scalp=hs.get("scalp", 0.0), beard=hs.get("beard", 0.0),
                   brows=hs.get("brows", 0.0), stubble=hs.get("stubble", 0.0), warnings=st.get("warnings", []),
                   materials=st["materials"], seconds=st["seconds"])
    except Exception as e:   # one bad skin never stops the batch
        rec.update(status="error", error="%s: %s" % (type(e).__name__, e), seconds=round(time.time() - t0, 1))
    return rec


def _write_summary(path, records, missing):
    built = [r for r in records.values() if r.get("status") in ("built", "skipped")]
    doc = {"skins": len(records), "with_hair": sum(1 for r in built if r.get("has_hair")),
           "errors": sum(1 for r in records.values() if r.get("status") == "error"),
           "missing": missing, "records": [records[k] for k in sorted(records)]}
    with open(path + ".tmp", "w") as f:
        json.dump(doc, f, indent=1)
    os.replace(path + ".tmp", path)


def build_parser():
    p = argparse.ArgumentParser(prog="char_remaster batch", description=__doc__.split("\n\n")[0],
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--models", required=True, help="tools/model_extract's output (holds skins/index.json, characters/)")
    p.add_argument("--pack", action="append", required=True, help="albedo pack folder (<hash>.png); may repeat")
    p.add_argument("--pack-out", required=True, help="output pack folder (_n, _s, _h + specular-pbr)")
    p.add_argument("--masters", help="folder for per-skin previews (hair mask, flow, materials)")
    p.add_argument("--summary", help="summary JSON (default <pack-out>/%s)" % SUMMARY)
    p.add_argument("--size", type=int, default=2048, help="minimum map size (default 2048: smaller albedos are enlarged)")
    p.add_argument("--jobs", type=int, default=max(1, min(4, (os.cpu_count() or 2) // 4)),
                   help="worker processes (default min(4, cpus / 4))")
    p.add_argument("--select", help="comma-separated skin hashes or model names to build (default all)")
    p.add_argument("--force", action="store_true", help="rebuild up-to-date skins")
    p.add_argument("--keep-free-gb", type=int, default=30, help="stop if the output would leave less free (default 30)")
    p.add_argument("--dry-run", action="store_true", help="plan and check disk space only")
    p.add_argument("--no-hair", action="store_true",
                   help="skip the hair data (_h): the lighting maps (_n, _s) only, about twice as fast, ~40%% smaller")
    p.add_argument("--seed", type=int, default=0)
    p.add_argument("--pngraw", help="pngraw helper path (default runtime/build/pngraw)")
    return p


def main(argv=None):
    args = build_parser().parse_args(argv)
    jobs, missing = plan(args.models, args.pack)
    if args.select:
        want = {w.strip().lower() for w in args.select.split(",") if w.strip()}
        jobs = [j for j in jobs if j["hash"] in want or j["model"].lower() in want]
    os.makedirs(args.pack_out, exist_ok=True)
    summary = args.summary or os.path.join(args.pack_out, SUMMARY)
    records = {}
    if os.path.isfile(summary):
        try:
            with open(summary) as f:
                records = {r["hash"]: r for r in json.load(f).get("records", [])}
        except (OSError, ValueError, KeyError):
            records = {}
    src = _sources()
    todo = []
    for j in jobs:
        outs = [os.path.join(args.pack_out, "%s_%s.png" % (j["hash"], s)) for s in SUFFIXES[:2 if args.no_hair else 3]]
        if not args.force and up_to_date(outs, [j["albedo"], j["glb"]] + src):
            records.setdefault(j["hash"], {"hash": j["hash"], "model": j["model"]})["status"] = "skipped"
            continue
        todo.append(j)
    free = shutil.disk_usage(args.pack_out).free
    msg = disk_check(free, len(todo), PER_SKIN_BYTES, args.keep_free_gb << 30)
    print("%d skins (%d up to date, %d to build, %d without inputs); ~%.1f GB needed, %.1f GB free"
          % (len(jobs), len(jobs) - len(todo), len(todo), len(missing), len(todo) * PER_SKIN_BYTES / 2 ** 30,
             free / 2 ** 30), flush=True)
    if msg:
        print(msg, file=sys.stderr)
        return 2
    if args.dry_run:
        return 0
    open(os.path.join(args.pack_out, "specular-pbr"), "a").close()
    opts = {"out": args.pack_out, "masters": args.masters, "size": args.size, "pngraw": args.pngraw, "seed": args.seed,
            "hair": not args.no_hair}
    t0 = time.time()
    done = 0
    ctx = multiprocessing.get_context("spawn")
    with ctx.Pool(max(1, args.jobs), maxtasksperchild=8) as pool:
        for rec in pool.imap_unordered(_work, [(j, opts) for j in todo]):
            records[rec["hash"]] = rec
            done += 1
            _write_summary(summary, records, missing)
            eta = (time.time() - t0) / done * (len(todo) - done)
            print("[%d/%d] %s %s %s%s (%.0f s, eta %.0f min)" % (
                done, len(todo), rec["hash"], rec["model"], rec["status"],
                (" hair %.1f%%%s" % (rec["hair_percent"], "" if rec["has_hair"] else " (no scalp hair)"))
                if rec["status"] == "built" else ": " + rec.get("error", ""), rec["seconds"], eta / 60), flush=True)
    _write_summary(summary, records, missing)
    errors = sum(1 for r in records.values() if r.get("status") == "error")
    print("done: %d built, %d errors, %.1f min; summary %s" % (done - errors, errors, (time.time() - t0) / 60, summary))
    return 1 if errors else 0
