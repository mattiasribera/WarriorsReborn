# Building your own texture pack

A texture pack is a folder of replacement images the game loads instead of its own textures.
You make it from **your own copy** of the game: the runtime dumps the textures it draws, you
edit or upscale them, and the runtime loads the result.

> **Personal use only.** A pack is derived from the game's own textures. Keep it on your own
> PC and never share it publicly or upload it anywhere (forums, mod sites, cloud links, this
> repository or its releases).

Contents:

1. [Dump the textures](#1-dump-the-textures)
2. [Edit by hand](#2-edit-by-hand)
3. [AI upscaling](#3-ai-upscaling)
4. [Compress to BC1/BC7 .dds](#4-compress-to-bc1bc7-dds)
   - [Smaller on disk: KTX2 (Basis Universal)](#smaller-on-disk-ktx2-basis-universal)
5. [Load the pack](#5-load-the-pack)
6. [Troubleshooting](#6-troubleshooting)
7. [Emission masks (neon glow)](#7-emission-masks-neon-glow)
8. [Character material maps (experimental)](#8-character-material-maps-experimental)

## 1. Dump the textures

In the launcher, type in **Extra arguments** (put a path with spaces in quotes):

```text
--dump-textures C:\Warriors\texture_dump
```

and play. Every unique texture the game draws is written once as `<hash>.png`, and
`manifest.csv` lists them (hash, format, size, mip levels, alpha, draw count, first frame).
Later runs into the same folder only add new textures, so dump over several sessions. Remove
the argument when you are done.

- Only textures that are actually **drawn** are dumped. Play through the game, or load later
  saves and visit every area, to collect them all. The whole game has about 2,900 unique
  textures.
- The file name is a hash of the Xbox texture content (format, size and texels). Packs made
  for other versions of the game or for emulators use different names and never match.

## 2. Edit by hand

Any image editor works:

- Copy the PNGs you want to change into a new folder, e.g. `C:\Warriors\packs\my-edits`, and
  edit them there. **Keep the file name** (`0123456789abcdef.png`); that is what links the image
  to the game's texture.
- Any size works (bigger is sharper; power-of-two sides are not required). The runtime builds
  the mip chain when it loads the file.
- **Keep the alpha channel.** Transparent parts of the original (fences, foliage, decals, fx)
  must stay transparent, or they turn into solid blocks.
- Textures you do not include stay as in the game.

### Sharp redraw of flat art and lettering

AI upscalers blur flat map and menu art and turn small lettering into made-up glyphs.
`tools/ui_redraw.py` redraws such a texture from its own pixels only: it splits the art into flat
colour classes, redraws their edges as smooth anti-aliased shapes at 4x, keeps the fine dark
linework and the paper grain, leaves the area outside the given regions (borders, transparent
markers) as a plain upscale with the same alpha, and typesets the labels you name again with a
TrueType font, in the old ink colour and at the old lettering's exact place and size. It needs
numpy and Pillow; the spec format is in the script's header.

```sh
$V tools/ui_redraw.py --spec map.json texture_dump/<hash>.png my-edits/<hash>.png
```

Use a font whose license allows it (for example an OFL font from Google Fonts) and, like the
dumps, keep the spec (it names texels of a game texture) and the result on your own PC. Compress
the result with `texture_compress.py` (step 4) and put that folder first in the pack order.

## 3. AI upscaling

The tools are Python scripts in this repository's `tools/` folder. They decode PNGs with the
small `pngraw` helper: `pngraw.exe` on Windows, `pngraw` on Linux. The tools look for it next to
the scripts (`tools\pngraw.exe`) and then in `runtime\build\`; `--pngraw PATH` points them
anywhere else. They run natively on Windows; WSL 2 is an optional alternative (below).

### Set up on Windows (once)

You need a checkout of this repository that matches your game build, Python 3.12 and an NVIDIA
GPU with its normal Windows driver. In PowerShell, from the repository folder:

```powershell
winget install zig.zig                     # zig builds pngraw.exe
winget install astral-sh.uv                # uv installs Python and its packages
# open a new PowerShell so both are on PATH, then build the PNG helper:
mkdir -Force runtime\build
zig cc -target x86-windows-gnu -O1 -o runtime\build\pngraw.exe runtime\tools\pngraw.c runtime\src\texpack.c runtime\src\texpack_stb.c runtime\src\xtex.c
uv venv --python 3.12 $HOME\tools\upscale-venv
$V = "$HOME\tools\upscale-venv\Scripts\python.exe"
uv pip install --python $V torch torchvision --index-url https://download.pytorch.org/whl/cu128
uv pip install --python $V spandrel numpy
& $V -c "import torch; print(torch.__version__, torch.cuda.is_available())"   # must print True
```

If you build on Linux instead, `make -C runtime build/pngraw.exe` cross-compiles the same file; copy it into
`runtime\build\` or `tools\` of the Windows checkout. `pngraw.exe` needs nothing beyond
Windows 10 or later.

Run the tools with the venv's Python: `& $V tools\texture_upscale.py ...`. The commands below are
written for a Linux shell; on Windows use `& $V` for `$V`, `\` in paths, a backtick instead of
`\` at the end of a continued line, and Windows folders such as `C:\Warriors\texture_dump`
instead of `/mnt/c/Warriors/texture_dump`. `--python` defaults to the venv above
(`Scripts\python.exe` on Windows, `bin/python` on Linux).

### Optional: set up in WSL 2 or on Linux

The tools also run in [WSL 2](https://learn.microsoft.com/windows/wsl/install) (Ubuntu). Your
Windows folders are under `/mnt/c/` there, and an NVIDIA GPU works in WSL with the normal Windows
driver (do not install a Linux GPU driver inside WSL). In the Ubuntu terminal, from a checkout
of this repository that matches your game build:

```sh
sudo apt install build-essential cmake git
make -C runtime build/pngraw CC=cc         # the PNG helper the tools use
curl -LsSf https://astral.sh/uv/install.sh | sh   # uv, a Python installer
uv venv --python 3.12 ~/tools/upscale-venv
V=~/tools/upscale-venv/bin/python
uv pip install --python $V torch torchvision --index-url https://download.pytorch.org/whl/cu128
uv pip install --python $V spandrel numpy
$V -c "import torch; print(torch.__version__, torch.cuda.is_available())"   # must print True
```

Choose the CUDA index (`cu128` above) that [pytorch.org](https://pytorch.org/get-started/locally/)
lists for your GPU. **Check `torch.cuda.is_available()` after installing spandrel:** installing
spandrel from PyPI can replace the CUDA build of torch with the CPU-only wheel (it does on
native Windows). If it prints `False` or the version has no `+cu`, reinstall torch from the CUDA
index:

```sh
uv pip install --python $V --reinstall torch torchvision --index-url https://download.pytorch.org/whl/cu128
```

A 6 GB GPU is enough; lower `--tile` if it runs out of memory.

### Choose models

Download the model files yourself from [OpenModelDB](https://openmodeldb.info/) (search by name)
into `~/tools/upscale-models/` (`%USERPROFILE%\tools\upscale-models\` on Windows). Nothing is bundled with this project; each model has its own
licence. The file name must match the name you use in `--chain` (case, `-` and `_` are
ignored); `.safetensors` or `.pth`. The files are only loaded as weights.

| Model | Use | Licence |
|---|---|---|
| 4x-PBRify_UpscalerV4 | surfaces, props, characters, fx (trained on compressed 2000s game textures) | CC0-1.0 |
| 2xAoMR_mosr | optional second step for 8x on small surfaces | CC-BY-4.0 |
| 1x-DXTDecompressor-Source-V3 | removes DXT blocks before a text model | WTFPL |
| 4xTextureDAT2_otf | text-preserving: UI, signs, lettering | CC-BY-4.0 |

The game's textures are DXT-compressed. Prefer models trained on compressed game textures:
clean-photo models (often named `hq`) treat the DXT 4x4 blocks as detail and harden them into
flat patches. Lost detail cannot come back; a good model invents plausible texture instead of
blocks.

### Simple pack: one model for everything

```sh
$V tools/texture_upscale.py --backend spandrel --chain 4x-PBRify_UpscalerV4 \
    --dump /mnt/c/Warriors/texture_dump --out /mnt/c/Warriors/packs
#   -> /mnt/c/Warriors/packs/4x-PBRify_UpscalerV4/<hash>.png
```

By default it skips textures under 16 px (`--min-size`), linear (`LIN_*`) textures and
UI/font-like textures (`--include-ui` to upscale them too), wrap-pads tiling textures so they
stay seamless, upscales alpha separately and limits results to 2048 px (`--max-size`). It only
does textures not yet in the pack (`--force` redoes them), so you can add new dumps later.
`--name` sets the pack folder name, `--gpu N` the CUDA device.

Long runs: add `--keep-work ~/texwork` to keep the intermediate files; if the run stops,
the same command resumes and does not redo finished images. A texture that failed is listed as
`failed:no-output` in the pack's `selection.csv` and the command exits with 2.

### Keep some textures original

Tiny textures, flat single-colour fills and masks gain nothing from AI and can get worse.
Leave them to the game with either file (hashes from your dump):

```sh
--skip-list skip.txt                # one hash per line, # comments
--keep-original keep-original.json  # {"hashes": ["0123456789abcdef", ...]}
```

Textures not in the pack simply use the game's own texture.

### Compare and reject

`$V tools/texture_review.py --dump /mnt/c/Warriors/texture_dump --pack /mnt/c/Warriors/packs/my-pack`
writes a local page that shows original and upscaled side by side. Mark bad results as
rejected, download `review.json` and rerun the build command with `--reject review.json`: those
textures leave the pack and stay skipped.

### Signs on a dark panel

Some signs are opaque textures: glowing letters painted on a dark panel. In the game the panel
is lost in the night, but with a raised Brightness it shows as a dark rectangle hiding what is
behind the sign (the WONDER WHEEL sign over the wheel's hub, texture `223bffaba9711e10`).
`tools/texture_unblend.py` turns such a panel transparent: alpha from how far each texel rises
above the panel colour, the colour unblended so the sign over its panel looks the same.

```sh
$V tools/texture_unblend.py --pack /mnt/c/Warriors/packs/my-pack \
    --out /mnt/c/Warriors/packs/sign-fix 223bffaba9711e10
```

Then compress `sign-fix` (next section; with alpha it becomes BC7) and load it before your pack
(`--texture-pack .../sign-fix-bc --texture-pack .../my-pack-bc`), or copy its `.dds` over the
pack's own. `--background RRGGBB` sets the panel colour (default: the median of the texture's
border), `--floor` how faint a texel may be before it is fully transparent (default 0.04).

## 4. Compress to BC1/BC7 .dds

A PNG pack works, but every PNG is decoded and its mips built when it loads, and it sits in
video memory as uncompressed RGBA (4 bytes per texel). A `.dds` pack is uploaded as is: it loads
faster and takes 1/8 (BC1) or 1/4 (BC7) of the memory.

`tools/texture_compress.py` needs `bc7enc` from
[bc7enc_rdo](https://github.com/richgel999/bc7enc_rdo) (MIT or public domain), built yourself:

```sh
git clone https://github.com/richgel999/bc7enc_rdo ~/bc7enc_rdo
cmake -S ~/bc7enc_rdo -B ~/bc7enc_rdo/build -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DCMAKE_CXX_FLAGS="-include cstdint"
cmake --build ~/bc7enc_rdo/build

$V tools/texture_compress.py --pack /mnt/c/Warriors/packs/my-pack \
    --out /mnt/c/Warriors/packs/my-pack-bc --encoder ~/bc7enc_rdo/build/bc7enc -j 4
```

Opaque textures become BC1 (`--opaque bc7` for higher quality), textures with alpha BC7.
UI/font textures are copied as PNG by default (`--no-ui-heuristic` compresses them too).
`--with-png` also copies every PNG as a fallback for GPUs without BC support. Up-to-date
outputs are skipped, so rerunning after changes only redoes changed textures.

### Smaller on disk: KTX2 (Basis Universal)

A `.dds` file stores BC blocks as the GPU reads them. A `<hash>.ktx2` file
([Basis Universal](https://github.com/BinomialLLC/basis_universal)) stores them supercompressed:
the game turns it back into BC1/BC3/BC7 on its loader threads when the texture is first needed. In
memory it costs exactly what the `.dds` costs (the same BC format); what shrinks is the pack on
disk and what is read from it. `tools/texture_basis.py` converts a pack, `.dds` or PNG, and relief
`_n` / `_s` maps:

- textures with alpha, and relief maps: XUBC7, which the game turns back into BC7. Converted from a
  BC7 `.dds` it gives back nearly the same blocks (about 60 dB from the original `.dds`), at about
  40% (alpha textures) and 75% (relief maps) of the size;
- opaque textures: their BC1 `.dds` is kept as is (`--opaque keep`, the default). `--opaque etc1s`
  makes them a third of the size, but ETC1S is visibly softer (about 3.5 dB less than BC1);
- UI and font PNGs stay PNG, as with `texture_compress.py`; other files (`.emit` masks, CSVs) are
  copied, so the output is a complete pack. With both a `.png` and a `.dds` of a texture, the newer
  one is converted (`--source`).

It needs `basisu` from Basis Universal v2.50 (Apache-2.0), built yourself:

```sh
git clone --branch v2_50 https://github.com/BinomialLLC/basis_universal ~/basis_universal
cmake -S ~/basis_universal -B ~/basis_universal/build -DCMAKE_BUILD_TYPE=Release -DCMAKE_POLICY_VERSION_MINIMUM=3.5
cmake --build ~/basis_universal/build --target basisu -j 3

$V tools/texture_basis.py --pack /mnt/c/Warriors/packs/my-pack-bc \
    --out /mnt/c/Warriors/packs/my-pack-ktx2 --basisu ~/basis_universal/bin/basisu -j 3
```

Up-to-date outputs are skipped, so an interrupted run resumes. Load the result like any pack
(instead of the original, not on top of it). Within one pack a `.dds` wins over a `.ktx2` of the
same texture, and a `.ktx2` over a `.png`; a `.ktx2` that cannot be read is skipped like a bad
`.dds` (the `.png` is used when there is one). `--stats` prints how many `.ktx2` files were
transcoded and how long that took (`[texpack] N .ktx2 files transcoded ...`). `--like DDS_PACK`
converts the PNG originals of a `.dds` pack instead, matching its textures, BC1/BC7 choice and
sizes (only when the PNGs are what the `.dds` files were made from).

## 5. Load the pack

- **Launcher:** Add-ons, **Texture pack**, choose the pack folder (the one with the
  `<hash>.png` / `<hash>.dds` / `<hash>.ktx2` files).
- **Command line or Extra arguments:** `--texture-pack C:\Warriors\packs\my-pack-bc`.

Layering: `--texture-pack` can be given up to 8 times; for each texture the first pack that
has it wins. The launcher's packs come first, then the ones in Extra arguments. To put hand
edits over an AI pack, choose `my-edits` in the launcher and add
`--texture-pack C:\Warriors\packs\my-pack-bc` in Extra arguments. The launcher's button-icon
pack, when chosen, also takes one slot.

When a pack has both `<hash>.dds` and `<hash>.png`, the `.dds` wins (if the GPU samples BC
formats); the `.png` is the fallback when the `.dds` cannot be used.

Memory: with a pack the renderer's texture budget is 1 GiB, or 4 GiB when the 64-bit render
helper draws (`--render-process helper`, "64-bit renderer" in the launcher): the helper holds the
renderer in its own 64-bit process, so full-size 2048 px textures (menu and loading screens
included) do not need to be downscaled to 1024 to fit. What counts is the set of
textures the game has loaded at one time (the current area), not the size of the pack on disk:
a 3 GB pack can fit easily. PNG textures cost 4 to 8 times more than `.dds`, so large PNG packs
are the usual reason to run out.

When the driver reports how much video memory the game may use (the `VK_EXT_memory_budget`
extension: current NVIDIA, AMD and Intel drivers), the budget adapts: every 2 seconds it is set to
what is left after everything else the game holds (render targets, effects, buffers), keeping a
quarter of that (at least 128 MiB) free, never above the maximum (1 GiB, or 4 GiB with the helper)
and never below 128 MiB. On an
integrated GPU sharing system memory, or a 4 GB card running other programs, the cache then stays
smaller instead of pushing the driver into swapping. It shrinks at once under pressure (the cache is
emptied and refilled, a short burst of reloads), grows back only after 6 seconds of room, and does
not shrink again within 10 seconds of emptying the cache unless the driver is over its budget, so
it never thrashes. `--texpack-budget MB` lowers (or raises, up to 4096) the maximum. Without the
extension the budget is the fixed maximum (1 GiB, 4 GiB with the helper, or `--texpack-budget`). `--stats` prints the cap chosen
(`[texpack] cache cap ...`) and the driver's usage and budget (`[vram] driver ...`).

Loading: pack files are read and decoded on two low-priority loader threads, never on the thread
that draws, so a texture seen for the first time does not stall the frame. Until its replacement is
ready the game's own texture is drawn, then the replacement takes its place (usually within a few
frames; longer while the disk is busy). At most about 16 MB (or 3 ms) of replacements are sent to
the GPU per frame, so a burst of new textures is spread over a few frames instead of one long
one. Neon emission masks (`<hash>.emit.dds`) load the same way and only glow once their texture's
replacement is shown. When a level loads, the textures it registers are read ahead (prefetched,
up to 160 MB waiting in memory), so most replacements are ready before they are first drawn.
`--texpack-sync` restores loading on the drawing thread (debugging), `--no-texpack-prefetch`
turns the read-ahead off. The exit log line `[texpack] loader queue: ...` counts prefetches,
deferred uploads and dropped images.

With `--level-prefetch on` (the default) the read-ahead goes further: four loader threads read
three files at once, images read ahead are uploaded before their first draw (up to about 48 MB or
10 ms per frame while a level or area loads), replacements are cached by content and kept on the
GPU across levels (the least recently used are freed at the cap), and each level's textures are
listed in `<hdd>/cache/levels/<level>.txt` so its next visit starts reading them at the level
request. `[level-prefetch]` lines count, per level, the textures that were already on the GPU at
their first draw, uploaded when drawn, or drawn with the original first. `--level-prefetch off`
keeps the behaviour described above.

## 6. Troubleshooting

Open the log with **View log** on the launcher's Home page and look for `[texpack]` lines.

| Symptom | Check |
|---|---|
| Nothing changes | `[texpack] N replacement textures in DIR` should show N > 0. If 0, the folder holds subfolders instead of the files, or the names are not `<16 hex digits>.png`/`.dds`. Packs from other versions or emulators never match. |
| `cannot read the texture pack` | Wrong path; in Extra arguments put a path with spaces in quotes. |
| Some textures stay old | They are in no pack (not dumped, skipped, kept original or rejected), or an earlier layered pack has its own version. |
| A hand edit does not show | An older `.dds` with the same hash wins over your `.png`: rerun `texture_compress.py` or delete that `.dds`. |
| `skipping <file>: <reason>` | That `.dds` is malformed (partial mip chain, sRGB, wrong size), or that `.ktx2` is damaged or of a kind the game does not read (no full mip chain, HDR, array); the `.png` is used if present. Recreate it with `texture_compress.py` / `texture_basis.py`. |
| Black or solid blocks where there was transparency | The edit lost its alpha channel; re-export with alpha. |
| A sign shows a dark rectangle around its letters (more with a high Brightness) | The original texture is opaque, its letters on a dark panel: see Signs on a dark panel (`texture_unblend.py`). |
| Seams on repeating walls or floors | Hand edits must tile; the upscaler pads tiling textures for you. |
| Stutter or `texture cache drops` above 0 on exit | The textures one frame draws exceed the budget (least recently used ones are freed first; the whole cache is dropped only when none can go): use a `.dds` pack, turn on the 64-bit renderer (4 GiB cache), or rebuild with a lower `--max-size` (e.g. 1024). A `cannot create a ... texture` line names why an upload failed. |
| `torch.cuda.is_available()` is False, or upscaling is very slow | torch is the CPU build: reinstall it from the PyTorch CUDA index (see Set up). |
| CUDA out of memory | Lower `--tile` (e.g. 256), close other GPU programs. |
| `missing ...\pngraw.exe` (Windows) | Build it with the `zig cc` line in Set up on Windows, put it next to the tools, or pass `--pngraw PATH`. |
| `missing .../pngraw` (Linux, WSL) | Run `make -C runtime build/pngraw CC=cc` in the repository. |
| DXT blocks turned into flat patches | The model is a clean-photo model; use one trained on compressed game textures. |

## 7. Emission masks (neon glow)

`--neon-glow` (launcher: Display, **Neon glow** / "Brillo de neones") makes lit and neon signs
glow at night: the lit tubes, bulbs and panels keep their own colour through fog and darkness and
feed the bloom. Which texels are lit comes from an emission mask per texture, in any pack folder:

| File | Format |
|---|---|
| `<hash>.emit.png` | 8-bit grey PNG (the red channel is read): 0 = not lit, 255 = fully lit, soft edges welcome |
| `<hash>.emit.dds` | BC4 UNORM (DXGI 80, or the legacy FourCC `ATI1` / `BC4U`); level 0 is read, mips are rebuilt |

`<hash>` is the colour texture's hash (the same name as its `<hash>.png` / `<hash>.dds`). The
mask may have any size: it is sampled with the texture's own coordinates, so a 256x256 mask works
over the original 128x128 texture and over a 4x upscaled one. Masks can sit next to a pack's
colour textures or in a mask-only folder over the original textures; for each texture the first
pack that has a mask wins, and within one pack the `.emit.dds` wins. The colour packs ignore these
files. The launcher passes `neon-masks` (next to the game) as a mask-only pack while neon glow is on.

Make the masks yourself in any image editor: open the colour texture, paint the lit tubes,
bulbs and panels white (soft edges welcome) and everything else black, and save it as
`<hash>.emit.png` in 8-bit grey. A dumped or upscaled texture works as the starting point. Masks,
like the textures, are derived from your copy of the game: keep them to yourself.

## 8. Character material maps (experimental)

Realistic character lighting (`--char-pbr`, the launcher's "Realistic lighting") and hair
definition (`--char-hair`) read per-character material maps from a texture pack, keyed by the
skin's hash like any other pack texture. The launcher loads a `char-maps` (or `char-maps-all`)
folder next to the game for them and greys both options out without one. The maps are made from
your own copy of the game, so none ship with the port: you build them once with the tools below.

`tools/char_remaster` builds next-gen material maps for one character skin from your own files:
the character's `.glb` (`tools/model_extract --chars`) and its colour texture (best: the 2048
texture pack). From the mesh's skinning and UV islands plus the texture's colours it labels every
texel as skin, hair, eyes, lips (teeth and mouth included), leather, denim, cotton or metal, then
writes two companions per skin (`runtime/src/normal_maps.h`):

| File | Content |
|---|---|
| `<hash>_n.png` | detail normal map, OpenGL tangent space: pores, leather grain, denim twill, fabric weave, hair strands and the texture's own fine detail; no large bulges, flat at UV island borders |
| `<hash>_s.png` | surface map. `--contract pbr` (default, for the character PBR shader): R roughness, G specular (F0 = 0.08 x G), B material id x 16, A hair anisotropy. `--contract legacy`: today's R intensity, G gloss |
| `<hash>_h.png` | hair data (below); not written with `--no-hair` |

```
cd tools
python3 -m char_remaster --glb ../extracted/models/characters/<model>.glb \
    --albedo C:/Warriors/packs/texpack-v4/<hash>.png --out C:/Warriors/char-maps \
    --masters C:/Warriors/char-maps-preview
```

Needs Python 3 with numpy (`pip install numpy`) and the PNG helper `runtime/build/pngraw` (built
by `make -C runtime`; `--pngraw PATH`), or ImageMagick's `magick` (also for a `.dds` albedo). `--dds` adds BC7 `.dds` maps
(bc7enc). `--masters` keeps the masters and previews (material overlay, normal, roughness).
Load the output folder with `--normal-maps` as a `--texture-pack` before any other pack that has
the same hash's `_n` / `_s` (the relief pack): the first pack with a map wins. With `--contract pbr`
the output folder gets an empty `specular-pbr` marker file: its `_s` maps use the pbr layout. The
maps are derived from your copy of the game: keep them to yourself.

### Hair data (`_h`)

The tool also finds each skin's hair precisely: scalp hair, beard or stubble and eyebrows, from the
head's mesh (bind-pose position and normal of every texel; the eye lids' and lips' joints place the
eyebrow band, the beard zone and the scalp) and the texture's colours (not skin, darker or of
another tint; never a vivid colour, so caps, bandanas and helmets are not hair; small loose specks
such as nostrils or a cheek smudge are dropped; flat unstranded paint is headwear). A bald head gets
no scalp hair. The hair texels get material id 2 (hair) in `_s`, strand-aligned micro-normals in
`_n`, anisotropy in `_s` A, and a fourth companion:

| `_h` channel | Content |
|---|---|
| R, G | strand flow: the root-to-tip direction of the hair, in the same tangent space as `_n` (R = +X along the image's right, G = +Y up the image, OpenGL), `rg = f * 0.5 + 0.5`, a unit vector on hair; (128, 128) = no hair. From the mesh (scalp: away from the crown and drooping; beard: down and outwards; brows: outwards from the nose) bent towards the painted strands (the texture's structure tensor) where both agree |
| B | hair length (shell height), 0..255: 0 no hair, 255 the longest scalp hair; tapers to 0 at every hairline (never at a UV island border); brows ~0.15, beards ~0.4, stubble lower. The shader scales its own world-space maximum by it |
| A | strand id: per-strand noise, uniform 0..255, constant along a strand and changing every strand width across it. Cut shells or cards with it (a texel of a shell at height fraction t is opaque when A / 255 >= t^k) or seed per-strand tint |

Texels without hair are (128, 128, 0, 0) and the gutter around the UV islands copies the nearest
island texel, like the other companions.

### Every character at once

First get the character models out of your own disc image (once; `model_extract` takes about
10-20 minutes and writes about 1 GB; everything stays on your machine, see `tools/README.md`):

```
python3 tools/xdvdfs_extract.py game.iso extract default.xbe extracted/default.xbe
python3 tools/wad_extract.py game.iso extracted/default.xbe extracted/wad
python3 tools/model_extract --chars --skins   # extracted/wad -> extracted/models
```

then build every skin's maps into the `char-maps-all` folder next to the game:

```
cd tools
python3 -m char_remaster batch --models ../extracted/models --pack C:/Warriors/packs/texpack-v4 \
    --pack-out C:/Warriors/char-maps-all [--size 2048] [--jobs 4] [--select HASH,MODEL,...]
```

builds `_n`, `_s` and `_h` for every character skin listed in `extracted/models/skins/index.json`
(`tools/model_extract --chars --skins`; a skin worn by several models is built once, on its owner)
whose albedo `<hash>.png` (or `.dds`) is in a `--pack` folder: the 2048 pack of section 3, or the
texture dump of section 1 (it only holds the skins the game drew while dumping; `--pack` may repeat,
the first folder with the hash wins). Smaller albedos are enlarged to `--size` (2048) first, so every
skin gets 2048 maps. It is resumable: skins whose three maps are newer than their albedo, `.glb` and
the tool are skipped (`--force` rebuilds). It checks the free disk space first (about 24 MB per
skin, about 12 GB for all of them) and stops if the run would leave less than `--keep-free-gb`
(30 GB); `--dry-run` only plans. `hair-summary.json` in the output folder lists per skin its model,
hair share of the head (scalp, beard, brows, stubble), `has_hair` and warnings. `--masters DIR`
keeps per-skin previews (hair mask, flow, materials). A full run over the ~500 skins takes several
hours (about 3.5 h with 4 jobs on a 16-thread desktop); `--select` builds only the characters you
name (a model name or a skin hash), a few minutes each. `--no-hair` skips the hair data (`_h`, only
`--char-hair` reads it) and builds just the lighting maps `_n` and `_s`: much faster and smaller,
and all the "Realistic lighting" option needs. Every character, men and women, gang members, cops
and civilians, gets maps this way; a character without a map (a skin the folder lacks) keeps the
renderer's own colour-based skin / leather / cloth values under `--char-pbr`, so it is shaded
like the others, only without its own map detail. Bare legs (skirts, shorts) are labelled skin and the trousers denim (the single-skin tool's `--legs` picks
another material); the `char-maps` folder wins over `char-maps-all` when both exist.

## Legal

Dumps and packs come from your own copy of the game and are for your personal use only. Never
share them publicly or upload them, in whole or in part. This project contains and distributes
no game textures, and model files are downloaded by you under their own licences.
