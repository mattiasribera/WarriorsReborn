# Ray-traced lamp shadows (`--rt-shadows`)

The port's first ray-tracing feature: the character shadows that street lamps and fires cast
(`--lamp-shadows`) are traced with Vulkan ray queries against the people's real shape, instead of
being marched through the game's own top-down shadow map.

## What changes

With `--lamp-shadows` alone, each lit ground pixel walks a line towards each lamp in reach through
the game's character shadow map (a picture of the characters seen from one light above), treating it
as a height field. That map has no idea of a character's shape from the side, so a shadow is a
stretched copy of the top-down outline.

With `--rt-shadows`, every frame:

1. The characters' triangles (every draw the game flags as a character, the GPU skinning's output
   included, so every pose and limb) are taken from the frame's clip space back to the world with
   the frame's camera (`renderer_rt_frame`: the inverse of the world program's c69-c72 rows), by a
   small compute pass (`shaders/rt_verts.comp`).
2. They are built into one bottom-level acceleration structure (rebuilt from scratch every frame,
   "prefer fast build") under a one-instance top level.
3. Each lamp-shadow receiver pixel sends one ray per light in reach (at most 8 lights) from its world
   position (its own rasterized position: the pixel's clip position through the same camera rows,
   exact where the march's inverse of the game's shadow-map projection is only approximate) to a
   point of the light: the frame's point of an R2 sequence on a disk of
   `RT_LIGHT_SIZE` (0.35 world units) around the light, turned per pixel. The 2 x 2 quad mean and
   `--taa` average the frames into a soft edge (a penumbra that widens away from the feet).

Everything around the march stays as it was: the lights' weights and radii, one lamp per character
(the share is rated where the ray meets the character), the fade of a long shadow away from the
character, the low-light fade, surfaces turned away from a light, the walls and doors of
`--lamp-shadows-walls`, and how the shadow combines with the game's own shadow.

## Where it runs

| Situation | Result |
| --- | --- |
| `--rt-shadows --lamp-shadows --render-process helper`, GPU with Vulkan 1.2, `VK_KHR_ray_query`, `VK_KHR_acceleration_structure` | rays |
| in-process renderer (32-bit, the default `--render-process off`) | march: the i386 Vulkan drivers expose no ray tracing |
| GPU or driver without the extensions, Vulkan loader or device older than 1.2 | march |
| without `--lamp-shadows` | nothing (there are no lamp shadows to trace) |
| `xbctl opt rt-shadows 0` | march (live A/B), `1` back to rays |

The log says which, once at start (from the renderer, so from the helper with `--render-process helper`):

```
[rt-shadows] on: ray-query lamp character shadows on NVIDIA GeForce RTX 2060 (driver 580.95.5)
[rt-shadows] off: the in-process renderer is 32-bit and the i386 Vulkan drivers have no ray tracing: use --render-process helper; the height-field march stays
```

and once at the first traced frame how many character draws, triangles and vertices went in.

Without `--rt-shadows` nothing of this exists: the Vulkan instance and device stay at 1.0 with the
same extensions, the descriptor layouts, pipelines and shaders are the same as before.

## Device side

* The instance asks for Vulkan 1.2 only when the option is on, the renderer is 64-bit, the loader has
  1.2 and some device offers both extensions (probed through a 1.0 instance first).
* The device then enables `VK_KHR_acceleration_structure`, `VK_KHR_ray_query`,
  `VK_KHR_deferred_host_operations` and Vulkan 1.2's `bufferDeviceAddress`.
* The geometry descriptor set gets binding 9 (the frame slot's top level), and every geometry
  fragment variant is loaded from its `-DRT_SHADOWS` build (GLSL 460, SPIR-V for Vulkan 1.2); the
  ray path runs only where the lamp-shadow receiver code runs and only in frames that built a
  structure (`LampShadows.rt.x`), otherwise the same shader marches.
* Per frame slot: the casters' world positions (device-local), their rebased indices and draw ranges
  (host-visible), the bottom level and scratch (grown by half again when a frame needs more, never
  shrunk), and the top level. Caps per frame: 1024 draws, 1M vertices, 1M triangles; a draw past
  them is left out whole (the log line counts the triangles left out).

## Cost

`--stats` adds `rt build` to `[gpu-passes]` (the compute pass and both builds); the rays themselves
run inside the scene's draws, so they are part of `scene draws`. The A/B of one frozen frame
(photo mode, `xbctl opt rt-shadows 0|1`) compares the two.

Measured on the RTX 2060 of the dev machine through the helper (1920x1080, MSAA 2 + TAA, the
hideout, the same frozen frame in photo mode, GPU ms per frame from `[gpu-passes]`; light loads run
the 2060 at low clocks, so the absolute numbers are inflated, the differences hold):

| | scene draws | rt build | total |
| --- | --- | --- | --- |
| without `--lamp-shadows` (another session, same place) | 1.28 | - | 5.45 |
| `--lamp-shadows`, march | 3.63 | - | 7.43 |
| `--lamp-shadows --rt-shadows`, rays | 2.98 | 0.27 | 7.03 |

So the march costs about 2.35 ms there and the rays about 1.7 ms plus 0.27 ms of building (the
characters there, about 3.6k triangles). In a street of mission 8 with the Warriors group and no lamp
shadow in view: rays 2.01 + 0.34, march 2.06 (the build is the extra).

## World geometry (`--rt-world-shadows on`, phase 2)

With `--rt-world-shadows on` (default off, only with `--rt-shadows`) buildings and static scenery
are in the rays too:

* Lamp shadows: each lamp-shadow ray that a character does not fully block is traced again against
  the world; a building or wall between the ground and the lamp shadows it at the full lamp-shadow
  strength. The
  ray stops `RT_LAMP_CLEAR` (0.5 world units) short of the light, whose own fixture would block it.
* Sun and moon (`--world-shadows` on): where the world shadow is looked up, one ray goes towards a
  point of the sun's disk (`RT_SUN_CONE`, 0.012 radians, moved per frame like the lamps' points)
  instead of the map lookup; everything else of `--world-shadows` (its fades, the lamps' share, the
  indoor gate, the faces turned from the light) stays. The ray's length is the map's depth range.
  The map is still drawn (the indoor gate reads it).

How the world gets there (`src/rt_shadows.h` `RtWorldCache`): the game flags the frame's opaque
world draws (the world shadows' set: after the last depth clear, characters excepted)
`RENDERER_RT_WORLD` and sends its level generation and camera in `RRtFrame`. The renderer takes each
draw's first and last indexed vertex back to the world and keys the mesh by its indices; a mesh seen
at the same place in 8 frames joins (taken to the world on the CPU once), and the world's bottom
level ("prefer fast trace") is built from the kept meshes when they change, at most every 20 frames.
It is the second instance of the one top level (mask 2; the characters are mask 1). A kept mesh
whose bounds are wholly in view but which is not drawn for 30 frames leaves (an opened door, a car
that drove off); one out of view stays, since it still casts into the view. A new level frees
everything; a replaced structure is freed once the frames in flight are done with it.

Budget: 1M kept triangles per level (about 24 MiB on the host, the structure on the device); a mesh
past it is left out (the build log line counts them). If the structure cannot be made, the log
says so and that level traces the characters only, as phase 1. Startup and build lines:

```
[rt-shadows] world: on: buildings and scenery cast ray-traced sun and lamp shadows
[rt-shadows] world: level 2: 1824 triangles of 40 kept meshes in the structure (0 refused by the budget of 1048576)
```

(the build line once per level, at its first build). `--stats` adds `rt world build` to
`[gpu-passes]` (the world's builds; most frames build nothing). The extra rays run inside the scene's
draws (`scene draws`); compare them with `xbctl opt rt-world-shadows 0|1` on a frozen frame.

| Situation | Result |
| --- | --- |
| `--rt-world-shadows on` and `--rt-shadows` on (rays) | world rays |
| `--rt-shadows` falls back to the march (see above) | as without `--rt-world-shadows` |
| `--rt-world-shadows off` (default), `xbctl opt rt-world-shadows 0` | phase 1 |
| no `--world-shadows` | lamp rays only (there is no sun lookup to replace) |

Cost: not measured yet on a lit street. In a headless smoke (RTX 2060, hideout, the first 600 frames
of the level) the world builds averaged 0.05-0.09 ms per frame.

## Reflections (`--rt-reflections`, phase 3)

The same top level also serves the wet ground's and the glass's reflections: see
[RT_REFLECTIONS.md](RT_REFLECTIONS.md). With it the characters are in the structure in every frame
with wet ground or glass (not only with lamp-shadow lights) and the world is kept even without
`--rt-world-shadows` (the shadows then still ignore it).

## Limits

* Characters are in the structure in frames with lamp-shadow lights; the world only with
  `--rt-world-shadows on`.
* World meshes are found from the frame's draws: scenery never drawn this level is not in it, and a
  moved object's old place stays while it is out of view.
* Characters and the world are opaque triangles: alpha-tested cut-outs (if any) shadow as their whole triangle.
* Only the frame target's character draws count (not offscreen passes), and their positions are
  their clip positions taken back with the frame's camera: a character drawn with another
  projection would be misplaced (none known).
* No denoiser: one ray per pixel and light, smoothed by the quad mean and TAA. Without `--taa` the
  soft edge shows its per-pixel noise.
