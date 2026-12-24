# Ray-traced reflections (`--rt-reflections`)

The port's second ray-tracing feature, built on [`--rt-shadows`](RT_SHADOWS.md): puddles, wet
streets, glass, shop windows and car paint also reflect what their screen-space reflections cannot
see (things off screen, behind the camera or hidden behind something nearer), by Vulkan ray queries
against the characters and the buildings.

## What changes

`--reflections sssr` (stochastic screen-space reflections, `shaders/wet.frag`) sends one or two rays
per reduced texel of the wet ground (`--rain-hd`'s wet streets and puddles, `--damp-streets`) and of
glossy materials (`--reflections-glass`: glass, shop windows, chrome, car paint), sampled from the
surface's roughness, and marches each through the depth buffer. A ray that leaves the screen, points
towards the camera or ends behind something finds nothing: that part of the reflection is the fog
colour (with `--wet-light-streaks`) or nothing.

With `--rt-reflections`, the same ray (same origin, same sampled direction) goes on as a ray query
for the share of its weight the screen did not give it (`rt_shadows.h` `rt_refl_blend`: the screen's
hit where it is trusted, the ray's hit for the rest), against the top level `--rt-shadows` builds
every frame:

* the characters (mask 1): every character draw of the frame, skinned, so people appear in
  puddles and windows also when the camera does not see them;
* the world (mask 2): the static meshes kept per level as for `--rt-world-shadows`
  (buildings, walls, street furniture, parked cars), which `--rt-reflections` keeps on its own; the
  shadows test it only with `--rt-world-shadows on`.

What the hit looks like (the structures hold positions only, no texture coordinates):

* if the screen shows that very surface (the hit projects onto the frame and the depth there is the
  hit's, within 0.25 + 4 % of its distance), its colour is read from the frame: the exact texture
  and lighting, which covers most hits hidden from the screen-space march (behind a person, under a
  car) and the rays towards the camera that come back into view;
* otherwise (off screen, behind the camera, behind something) the hit is shaded as a grey (0.3 for
  the world, 0.12 for people: dark clothes) lit by the level's fog colour (a dim blue without fog)
  and the wet pass's lamps, fires and neon signs (the `--wet-light-streaks` / `--damp-streets` /
  glass light list, up to 32, each within three of its radii). Lit facades, signs and fires show in
  the water; dark ones stay dark, as the wet ground's own brightness test (`hit_bright`) wants.

The ray's weight fades over the last 40 % of its 60-unit reach and with the hit's distance times
the surface's roughness (`exp(-0.6 x roughness x distance)`): a mirror-like puddle shows far
buildings, rough wet asphalt only what is near. SSSR's own temporal accumulation (mode 3) and blur
(mode 1) then smooth the result, and `--taa` the rest, as for the screen-space rays.

## Where it runs

| Situation | Result |
| --- | --- |
| `--rt-reflections --rt-shadows --lamp-shadows --reflections sssr`, wet ground or glass, `--render-process helper`, GPU with ray queries | rays |
| in-process renderer (32-bit, `--render-process off`), Intel Iris Xe, GPUs without `VK_KHR_ray_query` | SSSR alone, exactly as without the option |
| without `--rt-shadows` (or it falls back to the march) | SSSR alone |
| `--reflections classic` | the classic reflections, unchanged |
| no wet ground pass (no `--rain-hd`, `--damp-streets` or `--reflections-glass`) | nothing reflects |
| `xbctl opt rt-reflections 0` | SSSR alone (live A/B), `1` back to rays |

The renderer logs it once at start (from the helper with `--render-process helper`):

```
[rt-reflections] on: ray-query reflections of the world and the characters in wet ground and glass on NVIDIA GeForce RTX 2060
[rt-reflections] off: no ray tracing: the in-process renderer is 32-bit and the i386 Vulkan drivers have no ray tracing: use --render-process helper; the screen-space reflections stay as they are
[rt-reflections] off: it needs --reflections sssr (the rays continue its screen-space rays); the screen-space reflections stay as they are
```

and once at the first traced frame how many instances were in the structure.

## Device side

* No new device features: it uses what `--rt-shadows` enabled (Vulkan 1.2, `VK_KHR_ray_query`,
  `VK_KHR_acceleration_structure`).
* The wet pass gets a second trace pipeline from wet.frag's `-DRT_REFL` build (GLSL 460, SPIR-V for
  Vulkan 1.2; plain, MSAA, rain-cover and both variants) with one more descriptor set (set 1, or 2
  after the rain cover's) holding the frame slot's top level; one set per frame slot, written once
  (the slot's top level never changes after it is made). It is used only in frames whose structure
  has an instance; every other frame uses the plain trace pipeline as before.
* The wet pass's uniform block gains `rt` (on, reach) and `rt_amb` (the ambient light), zero
  without the option.
* Each top-level instance carries its kind in its custom index (0 the characters, 1 the world) for
  the hit shading; the shadows ignore it.
* Game side: a frame with wet ground or glass sends `RRtFrame.refl` with the characters flagged as
  casters and the opaque world flagged as world, even without lamp-shadow lights or
  `--rt-world-shadows` (`rt_refl_frame`).

## Cost

The rays run inside the wet pass (`wet/damp ground` in `--stats`' `[gpu-passes]`), at the wet pass's
reduced size (half the output in each direction; the `--taa-upscale` render size's under it), only
for the rays SSSR did not fully resolve. The structure's builds are `rt build` and `rt world build`.

Measured once on the RTX 2060 of the dev machine through the helper (headless smoke, mission 10
checkpoint 2 in the rain, 1440x1080 output, the 720x540 trace, `--taa --rain-hd --rain-hd-puddles
--wet-light-streaks --materials --reflections sssr --lamp-shadows --rt-shadows --rt-reflections`,
`[gpu-passes]` over the level's 1738 frames): `wet/damp ground` (SSSR and its rays together) 0.89
ms, `rt build` 0.34 ms (the characters, built every frame, as for `--rt-shadows`), `rt world build`
0.02 ms (122 kept meshes, 3409 triangles). Light loads keep the 2060 at low clocks, so the absolute
numbers are inflated. The split between SSSR and the rays inside the wet pass is not measured yet
(`xbctl opt rt-reflections 0|1` on a frozen frame compares them). The target is the RTX 2050 laptop
at 1080p with upscaling (at most about 2 ms).

## Limits

* No textures in the structures: a hit the frame does not show is a lit grey, not its texture.
* The world is what the frame's draws showed (`--rt-world-shadows`' cache): scenery never drawn
  this level is not in it, and a moved object's old place stays while it is out of view.
* Characters and the world are opaque triangles; transparent glass does not refract or let rays
  through.
* One ray (or two with `--reflections-quality high`) per reduced texel, no denoiser beyond SSSR's
  accumulation and blur and `--taa`.
