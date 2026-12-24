# warriors-launcher

A small GUI (Dear ImGui on SDL2 + SDL_Renderer) that runs the port without typing the
command line, made for players: plain-language settings, presets and a first-run wizard. Each profile holds the game executable (`TheWarriors.exe` on Windows, `xbrun` on Linux), your own game copy (disc and hdd folders) and
a set of runtime options; Play builds the `xbrun <disc>/default.xbe <disc> [options]` command,
starts it and writes its output to a log file.

The launcher never contains or downloads game data. It reads the header of your
`default.xbe` to check that the disc folder holds The Warriors, and its boot splash or title image
for the background (see Background).

## Build

Both builds are 32-bit, like xbrun, and use zig (as `runtime/Makefile` does).

```sh
make -C launcher sdl2-devel   # once: SDL2 2.32.10 headers + import library into ~/.cache/launcher
make -C launcher              # build/warriors-launcher (Linux) and build/launcher_test
make -C launcher windows      # build/warriors-launcher.exe
./launcher/build/launcher_test
```

Linux needs the i386 SDL2 runtime (`sudo apt install libsdl2-2.0-0:i386`). On Windows, put
`warriors-launcher.exe` next to `TheWarriors.exe` (or in a `launcher\` folder next to it); it
uses the same 32-bit `SDL2.dll`. The font (Inter, `third_party/inter`, SIL Open Font License) is
embedded in the binary at build time (`tools/embed_files.py`, needs `python3`), so the launcher
is one file; ship `third_party/inter/LICENSE.txt` with it as `licenses/Inter-LICENSE.txt`
(see Third-party software).
If a profile's game program is set to the launcher itself (`warriors-launcher.exe`), the launcher
switches it to `TheWarriors.exe` in the same folder when there is one, and otherwise the Game page
says "Wrong game program"; started with a game's arguments, the launcher prints that instead of its
usage and exits with code 2.

The icon of `warriors-launcher.exe`, `TheWarriors.exe` and the launcher window is the port's own
spray-painted WR (no game artwork) on a steel tile: `assets/icon/wr-tile.ico` (16 to 256 px). The
game window and its taskbar button use the WR alone, `assets/icon/wr-bare.ico`. The vector letters
are `assets/icon/wr.svg`; `wr-tile-1024.png` and `wr-bare-1024.png` are the full-size renders.

## Run

```sh
warriors-launcher [--show-launcher] [profiles.ini] # --show-launcher: the window even with "Start the game directly"
warriors-launcher --smoke <ini>                # draw a few frames and exit 0 (SDL_VIDEODRIVER=dummy for CI)
warriors-launcher --print-argv <ini> [profile] # the argv Play starts, one argument per line
warriors-launcher --play <ini> [profile]       # Play without the window; exits with the game's code
                                               # (in-game settings merged, a restart relaunches)
warriors-launcher --report <ini> [profile]     # print the bug report of the last log (as "Copy report for a bug")
warriors-launcher --capture <page> <png> [ini] # draw one page off-screen into a PNG (never writes the ini)
warriors-launcher --extract-iso <iso> <dir>    # check and extract your disc image (exit 0 ok, 1 failed,
                                               # 3 not an Xbox image or not The Warriors)
warriors-launcher --prepare <dir> [--iso=<iso>] # windowless setup step of third-party launchers (below)
warriors-launcher --dump-coney <game dir> <dir> # write the Home's Coney Island art read from your game
                                               # (wheel/neon/sign.png, the Home scene's baked home-wheel.png and
                                               # home-neon0-3.png, coney.txt); exit 1 if a piece is missing
```

Start the game directly (#19): with Options, "Start the game directly" on (`start_directly`, off by
default), opening the launcher starts the selected profile right away, as PLAY does (the same argv,
save backup, mods preparation and in-game settings), without showing the window. The launcher then
waits in the background for the game's in-game settings and restart, or exits at once with "Close
the launcher on PLAY". The window opens instead when Shift is held while the launcher starts
(Windows), when it is started with `--show-launcher` (any system; on Linux this is the only way, as
there is no window to read Shift from), and whenever PLAY would not start or Home has something to
say first: the first-run setup, a game copy that fails its checks, the "game closed with mods on"
notice, a profiles file that failed to load or had warnings, a game a launcher started still
running, or a game that could not be started (the reason is shown). "Still running" is seen across
launcher processes: PLAY takes a lock the game inherits (Windows: the named mutex
`Local\WarriorsRebornGame`; Linux: `flock` on `game.lock` in the user data folder), so it holds
until the game exits even when the launcher closed.

In-game settings: PLAY passes the game, in its environment,
`WARRIORS_PROFILE_INI` (this profiles file), `WARRIORS_PROFILE`, `WARRIORS_SETTINGS_PENDING`
(`<ini>.pending`), `WARRIORS_UI_LANGUAGE` (en|es), `WARRIORS_PRESETS` (`<ini>.presets`, written at
each PLAY: every preset's keys) and `WARRIORS_RESTART` (1 when the launcher waits for the game).
The game never writes the profiles file: it writes the keys the player changed in the game to the
pending file, which the launcher merges with its own rules (only the in-game menu's keys with a
valid value; anything else is ignored, a damaged file is moved to `.pending.bad` and changes nothing)
when the game exits, when the window starts and in `--play`. Exit code 86 asks for a restart: the
same profile starts again with `--skip-intro` (at most 3 times in a row for runs under 30 s).

`--capture` pages: `home`, `display` (with every group and the HUD customize rows open), `game`, `mods`, `controls` (with
a made-up controller in the preview), `padmap` and `padmap-save` (its set-up at LT and at Save), `log` (Home with the log viewer of the profiles file's
`last_log`), `home-novulkan` and `home-renderer-none` (Home with the no-3D warning; captures
ignore the Vulkan probe's answer and assume a driver otherwise), `options` (with
the advanced options shown), `wizard1` to `wizard4`, and the disc image step with a made-up image
(no file is read): `wizard2-iso` (chosen), `wizard2-extract` (extracting), `setup-iso` (the Game
page's fold-out); `page:HEIGHT` (e.g. `display:1900`) draws a taller window to see a whole page,
a `-es` suffix (`controls-es:2200`) draws it in Spanish, `page:WxH` another window size and
`page@1.25` / `@1.5` the interface size (`options-es@1.5:1320x660`).
The launcher v2 names still work: `play` (Home), `graphics` and `hud` (Display), `gameplay` and
`setup` (Game), `advanced` (Options). It uses SDL's software renderer, so it needs no display.
A capture of a profile whose game copy is installed shows that game's title art: keep such
images to yourself.

### The window

A sidebar on the left lists the pages (Home, Display, Game, Controls, Options); at its bottom are the
profile, the game status in plain words and a big PLAY button, on every page (off while the first-run
wizard is open, on every step, until Finish or "Skip setup"). The pages are
cards of settings rows over the night: each row has a name and a one-line explanation on the left
and its control on the right, option plates for choices and switches for on/off settings; the
demanding values say "Heavy on laptops". See "The inner pages" below for how they look. Keyboard and gamepad
navigation work (arrows / D-pad, Enter / A, Esc / B). Changes are saved automatically.

The launcher speaks English or Spanish: Options, "Launcher language" (stored as `ui_language`
in the `[launcher]` section). Without that setting it follows the system: Spanish when the
Windows display language (`GetUserDefaultUILanguage`) or `LC_ALL` / `LC_MESSAGES` / `LANG` on
Linux is Spanish, else English. It is independent of the game's language (Game page,
`--language`). The texts live in `src/i18n_strings.h` (one `X(id, English, Spanish)` line each;
`launcher_test` checks that every id has both, that their `%s` / `%d` placeholders match, and that the
Spanish is neutral Spanish with tú: it fails on common voseo forms such as "querés", "elegí" or "mostrá").

2-player needs no setting: connect two controllers (before PLAY or while playing). The first one
and the keyboard play player 1, the second one player 2 (press Start on it in a story mission, or
choose Vs. in Quick Rumble). See "2-player" in `runtime/README.md`.

- **Home**: a window onto Coney Island at night (see "The Home scene") with "The Warriors Reborn"
  and the status over it ("Ready to play", or what is missing and a button to the page that fixes
  it), three summary cards as enamel subway signs (display mode and resolution, frame rate and
  V-Sync, game language) that open their page, the last game session with "View log", "Open last
  log" and "Close the launcher on PLAY". "View log" shows the last 2000 lines of the last game log
  in the launcher (followed while the game writes it), with a filter for warnings and errors and
  **Copy report for a bug** (see below).
  Home also warns, under the status, when the game's frames would be black: when the launcher's
  GPU probe (once per run, on a worker from the window's start; no warning until it is done) finds no 32-bit Vulkan driver ("Your
  graphics card has no compatible Vulkan driver. The menu and the game will look black. Update
  your graphics card driver from the NVIDIA, AMD or Intel website."), or when the profile's
  Renderer is None while the advanced options are hidden (with a **Use Vulkan** button). PLAY
  still works in both cases: without Vulkan the runtime shows the intro movies and plays the
  sound, but the menus and the game stay black.
- **Display**: a short block of essentials on top, the rest in five groups that open and close
  (closed when the launcher starts; remembered while it runs, not saved). Changing any setting a
  preset covers, in any group, shows the preset as **Custom**. Each row keeps its one-line
  description, and the costly choices say "Heavy on laptops". The page only arranges the rows:
  the saved keys and the game's command line are the same as before (pinned per preset by
  `tests/preset_outputs.golden`).
  - Essentials also hold "Probar rendimiento" / "Run benchmark" (`--bench`): the game plays a fixed
    60-second scene with the profile's settings (mission 7's street, the camera turning; the save is never
    written), writes `logs/bench-<profile>-<time>.txt` and exits; the launcher then shows the report (average
    and 1 % low fps, GPU time per frame and per pass, render size, GPU, settings) with a "Copy report" button,
    to send it and tune the presets for that PC.
  - Essentials: the presets **Performance**, **Integrated graphics**, **Balanced**, **Quality** and **Ultra** (and **Custom** once a
    covered setting differs), window mode, resolution, frame rate, V-Sync, "Game's original
    brightness" and, on a screen with a 120 Hz or faster mode, "Frame generation (120 Hz)"
    ("Generación de fotogramas (120 Hz)"; `--frame-gen`, off in every preset and left as it is by
    them: it depends on the screen).
  - **Image**: widescreen, anti-aliasing, supersampling, FSR 1 upscaling (`--fsr`, off in every preset), temporal upscaling (`--taa-upscale`, FSR 2 style: `quality` in Balanced, `ultra` in Quality, `balanced` in Integrated graphics, off in Performance and Ultra; one upscaler at a time: picking one turns the other off), dynamic resolution ("Resolución dinámica (mantener 60 fps)" / "Dynamic resolution (hold 60 fps)", `--dynres auto`, shown with temporal upscaling: on in every preset that upscales), TAA sharpness (`--taa-sharpness`, a slider shown while TAA or temporal upscaling is on; presets leave it to the runtime default: 0.5 up to `ultra`, more at lower render sizes, 0.85 at `performance`), variable rate shading ("Sombreado de tasa variable (VRS)" / "Variable rate shading (VRS)", `--vrs auto`; on in Quality and Ultra, off in Performance, Balanced and Integrated graphics, where it saved less than its rate pass costs), texture filtering, sharpness, draw
    distance, sharp faces, HD movies, frames in flight.
  - **Lighting**: lamp lights, fire light, fight details, neon glow, character lighting, per-pixel scene
    lighting, light shafts, volumetric fog.
  - **Shadows**: shadow quality, soft shadows, shadow range, contact shadows, ambient occlusion,
    shadows from street lamps.
  - **Effects**: better rain (and puddles), bloom, cinematic look, HD sky, soft particles,
    effects and particles.
  - **Interface**: the HUD's health bars, sharp text, the on-screen counter.

  What each setting does: window mode (Windowed, or Fullscreen = desktop fullscreen,
  `--fullscreen`; in fullscreen, "Match the screen's refresh rate to 60 fps", on by default, off =
  `--no-refresh-match`), resolution (720p to 4K, the monitor's own "Screen" when it is not one of them,
  or Original 640x480 with a render scale), widescreen, "Game's original brightness"
  (on by default: the game's own gamma ramp and in-game Brightness setting; off = `--no-gamma-ramp`);
  frame rate **30** or **60**
  (`--sim60`), smooth animation (`--anim-interp`), V-Sync (off = `--present immediate`), frames in flight; anti-aliasing
  (MSAA 2x/4x/8x), temporal anti-aliasing ("Antialiasing temporal (TAA)" in Spanish; `--taa`: the
  3D scene is blended with the last frames, which also smooths fences, wires and shimmering
  edges MSAA misses, so MSAA can be lowered), supersampling, texture filtering (`--aniso`), shadow quality, soft shadows,
  shadow range (`--shadow-range`: character shadows no longer fall on floors far below them),
  sharpness (Off, 25, 50, 75, 100: `--sharpen N`, contrast-adaptive sharpening), bloom
  (`--bloom`, with a strength slider while it is on: `--bloom-strength F`), better rain
  (`--rain-hd`: while it rains, fine streaks at several depths instead of the flat overlay),
  draw distance (Original = as shipped; Far, Farther, Maximum = `--draw-distance 1.5/2/3
  --prop-detail 2/4/8`: fog and scenery reach farther, small props stay visible farther),
  ambient occlusion (`--ssao`: soft contact shading in corners and under people and objects,
  with a strength slider while it is on: `--ssao-strength F`, and a method: Classic or GTAO,
  `--ssao-mode gtao`, Intel's XeGTAO with tighter contact lines and clean open walls, with its
  quality Low, Medium or High: `--gtao-quality`; GTAO High in Quality, Classic when turned on in
  the other presets), contact shadows (`--contact-shadows`:
  a short soft shadow on the ground right under people and objects), puddles (under better rain,
  shown while it is on: `--rain-hd-puddles`, puddles with drop ripples on the open wet street; on in Balanced and Quality; light reflections on wet streets, also under better rain: `--wet-light-streaks`, lamps and fires mirrored in the wet ground as long streaks; on in Quality; running and dripping rain water ("Agua de lluvia que corre y gotea" in Spanish), also under better rain: `--rain-water`, water running along the kerbs (with puddles) and drops falling from awnings and ledges that splash on the ground; wet footprints ("Huellas mojadas"), shown while puddles are on: `--wet-footprints`, characters who step in a puddle leave fading wet footprints; both on in Quality, Ultra and Integrated graphics; wet ground by material, also under better rain: `--materials`, each surface wet in its own way (asphalt glossy with puddles, dirt dark mud, grass barely wet), read from the game disc at each level load; on in Quality), damp streets (`--damp-streets`, shown with or without better rain: on dry nights asphalt gets a faint damp sheen that mirrors lamps, neon and fires, never indoors or while it rains, read from the game disc; on in Quality), neon reflections (`--neon-reflections`, shown while the neon glow is on: the glowing signs mirrored in their own colour on wet and damp streets, puddles included; on in Quality), lamp lights (`--lamp-lights`: street
  lamps, fire and neon light the world around them, with a strength slider while it is on:
  `--lamp-lights-strength F`), flickering lamps ("Faroles que parpadean" in Spanish; `--lamp-flicker`: about
  1 in 8 street lamps, always the same ones, flicker now and then, their light, shadows, fog and halo
  together; on in Quality, Ultra and Integrated), per-pixel scene lighting ("Iluminación del escenario por píxel" in
  Spanish; `--world-lighting`: the lamp lights fall on walls, floors and buildings per pixel, following
  their surfaces, on top of the original baked light; Quality only), fire light ("Luz del fuego (tachos)"
  in Spanish; `--fire-light`: burning barrels add a warm flickering light to the scene and character
  lighting; Quality only), fight details ("Detalles de pelea" in Spanish; `--fight-fx`: sparks where a blow lands,
  dust where someone falls and glossy HD blood that leaves small wet pools; on in Quality, Ultra and Integrated
  graphics, applied on the next start from the in-game menu), hit impact ("Impacto en golpes fuertes" in Spanish;
  `--hit-impact`: an instant of colour separation and a slight image jolt on combo finishers and heavy blows, the jolt
  following the camera shake setting; on in Quality, Ultra and Integrated graphics, applied on the next start), lens
  flares ("Destellos de lente" in Spanish, next to bloom; `--lens-flares`: long, slightly blue horizontal streaks from
  street lamps, neon and fires in view; on in Quality and Ultra graphics, applied on the next start), wet in the rain and sweat in fights ("Mojados por la
  lluvia" and "Sudor en las peleas" in Spanish, under character lighting; `--wet-chars`: clothes darker and hair and skin
  glistening in the rain, drying under cover; `--fight-sweat`: each fighter's skin shines more the longer the fight, needs
  realistic skin; Quality, Ultra and Integrated graphics, live in the in-game menu), fire smoke ("Humo del fuego" in Spanish; `--fire-smoke`: smoke rises from burning
  barrels and other fires, warm from the flames underneath and grey higher up, with a short burst where flames
  flare up; Quality, Ultra and Integrated graphics), fresh graffiti paint ("Pintura fresca en los graffitis" in Spanish;
  `--fresh-paint`: a tag you spray looks wet and glossy, catching the street lights, with a few drips, and dries over
  about a minute and a half; Quality, Ultra and Integrated graphics), broken glass on the street ("Vidrios rotos en la
  calle" in Spanish; `--broken-glass`: bottle shards on the sidewalks and along the walls twinkle under the street lamps
  as you move, and a bottle that breaks leaves its shards; Quality, Ultra and Integrated graphics), real level lights ("Luces reales del nivel" in Spanish; `--level-lights`: the lamp,
  character and scene lighting use every light the level places, with its own colour and reach, instead of the
  lamp glows, with a "low cost" toggle while it is on: `--level-lights-max 12`, the 12 nearest lights instead of
  32, for integrated GPUs; Quality turns it on without the low-cost toggle, Integrated graphics with it), shadows from street lamps ("Sombras de los faroles" in Spanish; `--lamp-shadows`:
  people near a lit lamp or burning barrel cast a ground shadow pointing away from it; Ultra only: the heaviest light feature, about 3 ms of an RTX 2060's frame in the hideout), world
  shadows ("Sombras del escenario" in Spanish; `--world-shadows`: buildings, train tracks, fences and cars
  cast shadows along the level's moonlight, the same direction as the people's shadows, with a "low cost"
  toggle while it is on: `--world-shadows-size 1024`, for integrated GPUs; Quality turns it on with the full map, Integrated graphics with the 1024 map), light
  soft shadow edges ("Bordes de sombra suaves" in Spanish; `--shadow-pcss`, shown while the lamp or world shadows are on: sharp at the contact, softer farther from the caster; off in every preset), light
  shafts ("Haces de luz" in Spanish; `--light-shafts`: street lamps hang a
  soft cone of light in the air, thicker in the rain, with a "low cost" toggle while it is on:
  `--light-shafts-cheap`, a coarser pass for integrated graphics; Quality only), volumetric fog ("Niebla volumétrica"; `--volfog`: the light of lamps, burning barrels and neon signs seen in the damp night air, stopped by walls, thicker in the rain; replaces the light shafts while on; with its quality Low / Medium / High while it is on: `--volfog-quality`; Quality turns it on at High, Integrated graphics at Low; and under it, smoky interiors ("Interiores con humo"; `--interior-smoke`: a thin cigarette haze hanging in bars and hideouts, thicker under the ceiling, that shows the lamps' beams; on in Quality, Ultra and Integrated graphics)), soft particles (`--soft-particles`: smoke, fire and dust fade where
  they meet the ground and walls; on only in Integrated graphics), the on-screen counter (in Interface, "Contador en pantalla" in Spanish: "Show counter" / "Mostrar contador"
  passes `--fps-overlay`, then any of "FPS", "Milliseconds per frame (16.6 ms)", "CPU usage (%)" and "GPU usage (%)"
  (`--fps-overlay-items`, FPS only when turned on here; CPU 100% = every logical core, GPU = the game's own GPU
  work per frame, not the whole card's utilization) and its corner (`--fps-overlay-corner`); off in every preset and
  not part of the preset match),
  cinematic look ("Look cinematográfico" in Spanish; `--filmic`: the 1979-film look of the 3D
  scene, warm lights with a red glow, teal shadows and deep blacks; the HUD and text unchanged);
  eye adaptation ("Adaptación de la vista" in Spanish; `--auto-exposure`: stepping from a dark
  alley into a lit street briefly dazzles, then settles, and the dark slowly opens up, within
  -0.4 to +0.5 stop so the night stays dark; on with the cinematic look in Balanced and
  Quality, where it costs about 0.02 ms; without the cinematic look it adds a small pass);
  cutscene depth of field ("Profundidad de campo en escenas" in Spanish; `--cutscene-dof`: in the
  story scenes with the letterbox bars the characters in the middle stay in focus while the
  background and anything close to the camera soften; gameplay, subtitles and the HUD stay sharp;
  on in Balanced and Quality: it runs only in cutscenes, about 0.3 ms on an RTX 2060 at
  1080p);
  enhanced sky (`--sky-hd`: a procedural night sky in each level's colours with stars, drifting
  clouds, a moon and lit windows on the distant skyline);
  3D city skyline ("Horizonte de la ciudad en 3D" in Spanish; `--skyline-3d`, only with the enhanced
  sky, its toggle greyed out without it: the flat skyline backdrop becomes rings of 3D buildings that
  shift as you move, with lit windows, landmark towers with red beacons and a bridge; on in the
  presets that turn on the enhanced sky);
  sharp text ("Texto nítido" in Spanish; on in every preset, `--no-sharp-fonts` when off: the
  menu, HUD, mission and subtitle letters rebuilt at 4x from the game's own font atlases, the
  button icons unchanged);
  neon glow ("Brillo de neones"; `--neon-glow`, with its strength: lit and neon signs glow at night
  and through fog and feed the bloom; on in Balanced and Quality; the `neon-masks` folder next to the
  game is passed as a mask-only `--texture-pack` after the texture pack while it is on);
  sharp faces ("Caras nítidas"; `--sharp-faces`: character skins upscaled 2x at runtime from the
  game's own textures; a texture pack's version wins);
  HUD: the health-bar style (Original, HD, HD Glass, Glass) and, for the HD styles, Customize
  (empty-part and fill opacity, frost, height). No higher frame rates and no frame
  interpolation: the runtime runs the game at 30 or 60 updates per second.
  motion blur ("Desenfoque de movimiento" in Spanish; `--motion-blur`, off in every preset and not part of the
  preset match: fast camera turns and moving scenery smear along their motion, and with temporal
  anti-aliasing the characters too; nothing blurs on a still picture; the HUD stays sharp; a typed
  `--motion-blur=F` strength stays in the extra arguments),
- **Game**: the game files (status, "Install from a disc image (.iso)", "Open folder", "Run the
  setup wizard"; the game program, your game folder with the `default.xbe` check and the save
  folder, each with Browse on Windows, or on Linux when `zenity` is installed; a typed path's
  "not found" waits until the field loses focus or 0.6 s pass without typing); the game
  language, the text fixes and the spray can duration; Sound: the dialogue, music and effects
  volumes (-40 to +12 dB, 0 = the original mix), "Headphones (binaural 3D sound)" (off: turn it on
  only with headphones), "Muffled sound behind walls", "Location-based reverb" (needs the Steam Audio
  library next to the game) and "Duller distant sounds" (all on); the
  optional texture pack, sound pack and
  extra arguments.
- **Controls**: Keyboard & mouse: every game action (movement, attacks, grab, pick up, the
  triggers and the Black/White buttons, stick clicks, the car-theft spin, the gym's "tap A fast"
  (mouse wheel and H by default), camera, Start/Back and the D-pad) with two key slots drawn as
  key caps or a small mouse with the bound button in red (grey bodies with a darker lower lip, no
  white border, as in game). Click a slot (or focus it and press
  Enter), then press a key or mouse button or turn the mouse wheel; Esc cancels,
  right-click clears a slot, Esc, F1 and F10 are refused (the game uses them; F10 is the in-game
  settings menu). A key that already had
  another action moves to the new one and the page says which action lost it; actions left
  without a key say "Not bound". "Reset to defaults" restores the built-in PC layout. Every
  change is saved at once to the key map file the game reads: the profile's key map file
  (`input_config`, relative to the game program's folder), else `warriors-input.cfg` next to the
  game program (the runtime's default, as the game runs in that folder). The file is written
  whole (every binding, `none` for default keys left unbound, the mouse, spin and mash settings), so
  older hand-written files load and keep working. **Controller buttons**: what each controller
  button does, for the 16 actions on buttons (face buttons, LB/RB = White/Black, the triggers,
  stick clicks, Start/Back, the D-pad; same names as the keyboard list) and a "Swap sticks"
  switch. Click an action's button, then press a button on the controller (it counts once
  everything was let go, so the press that opened the list is not taken) or pick one from the
  list; Esc or a click outside cancels. A button that already had an action swaps with it (A on
  "Light attack" puts X on "Heavy attack"), and the page says so; a changed button is drawn in
  red. "Reset to defaults" there resets only the controller buttons (the keyboard one only the
  keys). The choice goes into the same key map file as `pad.BUTTON = CONTROL` lines (only the
  changed buttons, plus `pad.swap_sticks = true`); the runtime applies it to every controller and
  the in-game controller icons show the button that now does each action (also with an icon
  pack). Controller: the first SDL game controller's
  name and a live drawing of its buttons, sticks and triggers, a vibration switch (off =
  `--no-rumble`) with a Test button. **Set up this controller** fixes a pad SDL maps wrongly (LT
  read as LB, A and B swapped...) or does not know at all: it asks for each Xbox input in turn (A,
  B, X, Y, LB, RB, LT, RT, Back, Start, Guide, L3, R3, the D-pad, then each stick right and up)
  with the part ringed on the drawing, and reads the raw SDL joystick (buttons, axes, hats), not
  the current mapping. Triggers are taken when let go, from where they rest (-32768, 0, or two on
  one axis); an axis counts only past a quarter of its range, so jitter is ignored; everything must be let go before the
  next step counts, and an input already used for another step is refused. Skip leaves an input
  out (Guide is often missing), Back redoes the previous one, Cancel or Esc stops. Save writes a
  standard SDL mapping line (`GUID,name,a:b0,...,lefttrigger:a2,...,platform:Windows,`) to
  `gamecontrollerdb.txt` next to the game program (replacing this controller's line for this
  platform, other lines and comments kept), and the launcher uses it at once; the runtime reads
  that file at start (see `runtime/README.md`). The controller then shows "Custom mapping" and
  **Reset to default**, which removes the line and goes back to SDL's own mapping. Save and Reset
  restart SDL's controller support (every controller handle closed, SDL's own mappings reloaded,
  the file's lines re-added), so the preview follows at once also on Windows, where adding a line
  to an open pad whose GUID carries the name's CRC does not change it. Gamepad navigation is off during the set-up. In-game button icons: Auto, Xbox, PlayStation black,
  PlayStation white, Keyboard & mouse, and the PlayStation button-icon pack folder. The folder may be picked as the
  one holding `ps-black`, `ps-color` and `ps-white`, one of those folders itself or a folder holding `glyph-packs`
  (a nested `glyph-packs/glyph-packs` too): Browse keeps the one holding the packs, and the launch resolves a typed
  path the same way. The folder is optional: without it, or when it lacks the chosen style, the game
  paints its own PlayStation icons from your game files (`--button-icons ps-*`), and a folder that holds
  the style wins. Picking a pack while the icons are Xbox switches them to PlayStation black; with Auto, a
  PlayStation controller (SDL's PS3, PS4 or PS5 type) connected at launch gets `--texture-pack <glyph_packs>/ps-black`
  before the texture pack when the folder holds it, else `--pad-icons ps-black`, and a note under the icons says so.
- **Options**: profiles (select, New, Duplicate, Rename, Delete); the launcher language, the
  interface size (see below), "Close the launcher on PLAY", "Start the game directly" (see Run) and "Show advanced options"; Save backups (see below); with the latter, renderer, present mode, typed resolution, render
  targets, audio and video backends, `--stats`, `--load-profile`, `--trace`, frame lock, rate fixes, spawn scale,
  warp, key map file and the command with Copy; and About.

### Interface size

Options, "Interface size": Auto (the default), 1x, 1.25x or 1.5x (`ui_scale` in `[launcher]`:
`1`, `1.25`, `1.5`; not written for Auto), applied at once. The pages are laid out in logical
pixels (the 1x layout) and drawn at the scale (`SDL_RenderSetScale`), with the fonts rasterized at
it (`ImFontConfig::RasterizerDensity`), so text stays sharp and every part grows together. Auto
takes the display's DPI (96 = 1x; on Linux, when the X server reports no screen size,
`GDK_SCALE` / `QT_SCALE_FACTOR`) in steps of 0.25 up to 2x, lowered until a 1000x680 logical
window fits the usable screen: a 1366x768 laptop stays at 1x, 150% on a 1440p screen gives 1.5x,
200% on a 4K screen 2x. The window opens at 1120x760 times the scale (inside the screen) and its
minimum is 880x440 times it, so 1.5x fits a 1366x768 screen (1320x660 at least): there the sidebar
tightens (smaller PLAY, no PROFILE caption, page entries sharing the height), the rows' label
column narrows and the profile buttons wrap. On Windows the launcher is per-monitor DPI aware
(`SDL_WINDOWS_DPI_AWARENESS=permonitorv2`): Windows no longer stretches it as a bitmap, Auto
scales it instead. `--capture page@1.5:WxH` draws a page at a scale and size.

### Bug reports

"Copy report for a bug" puts a plain-text report on the clipboard: the launcher's version (`git
describe` of the release tag at build time, else the release number; also in Options, About), the runtime's (`[start] xbrun <version>` in the
log), the OS, the GPU and driver (`[renderer] Vulkan on <device> (driver X.Y.Z)` in the log), a
`Renderer:` line (`Vulkan`, `Vulkan (readback)`, or `CPU only (...)` with the reason Vulkan did not
start, from the log; else the profile's renderer; `; the launcher found no 32-bit Vulkan driver`
added when its probe found none), the first `[vk-error]` line of the log as `Vulkan error:` when
there is one, the command Play starts and the last 200 log lines. Before it is copied, the profile's paths (game
copy, save folder, texture pack, sound pack, glyph packs, own icon atlas, key map file, the game program's folder, the
launcher's folder and logs) are replaced by `<game>`, `<save-folder>` and similar labels, the
home folder by `~`, and the user and computer names by `<user>` and `<host>` (paths match with
either slash and any case; names only as whole words, and only from 3 characters). Nothing is
sent anywhere: the player pastes it where they report the bug.

### Save backups

Before each PLAY the launcher copies the game's save, the title's folder on the emulated hard
disk (`<save folder>/partition1/UDATA/5454009b`, the save folder being the profile's `hdd`, else
`hdd` next to the game program), into
`$XDG_DATA_HOME/warriors-launcher/backups/save-<hash of that path>/<YYYYmmdd-HHMMSS>/` (default
`~/.local/share/...`; `%LOCALAPPDATA%\warriors-launcher\backups\...` on Windows): the copied
files under `save/` (with their modification times) and a `backup.txt` (kind, files, bytes, a
signature of the file names, sizes and times). A save whose signature equals the newest backup's
is not copied again, so PLAY costs a folder listing when nothing changed. The newest 5 are kept
(Options, "Backups to keep", 1 to 20; `backup_count`), and "Back up the save before PLAY"
(`backup_saves`) turns it off. A failed backup never keeps the game from starting; the log's
header says what happened (`# save backup: made ... | unchanged | no save yet | failed: ...`).

Options lists the backups (date, size, files) with **Restore**, after a confirmation: the current
save is backed up first (marked "Before a restore"; restoring that one undoes the restore), the
backup is copied next to the save folder and the two folders are swapped, so a failure leaves the
current save in place. "Open folder" opens the backup folder. Only the title's save folder is
read and replaced; other titles' folders and the rest of the hard disk are never touched, and
nothing is deleted outside the backup folder. A copy cut short by closing the launcher is left as
`<name>.partial` and removed at the next backup.

### The Home scene

The top of Home is a night view of Coney Island drawn by the launcher (`src/home_scene.h` and
`page_home` in `src/gui.cpp`): an almost black sky with a few faint stars, a dark skyline, a
magenta haze low on the horizon, the boardwalk's posts with dim lamps, light diagonal rain and a
sodium street lamp top right that flickers now and then. Once the profile's game copy checks out,
the game's own Wonder Wheel stands on the right, read at run time from YOUR game files (the
`coney.h` loader, on a worker: about 1.5 s the first time, later from the cached chunk list
`disc-chunks.bin` in the cache folder below): the wheel prop with its texture at 55% opacity, its
four neon rings mapped with the neon texture (three lit tube segments per bay) and a soft glow,
the "WONDER WHEEL" sign of level 100 on the hub, and the corner bulbs of the eight rim carts. The
wheel and the neons are rasterized once into images (`home_bake`) and turned as quads. They move
with the game's menu scene `wonderwheel_100.scn`: the scene loops every 20 s while the wheel
turns 45 degrees, and the launcher adds 45 degrees per loop so the wheel keeps turning; the
neons switch on and off with the scene's events (code 25 on, 24 off, assumed; `neon_d` has none
and stays lit). Without a game the scene has no wheel.

The sidebar is the side of a subway car: brushed steel with seams and rivets, the WR mark
(`assets/icon/wr-bare.ico`, embedded) with WARRIORS / REBORN, the selected page on a strip of
torn gaffer tape, and PLAY as a slab of red spray paint whose drips slowly grow. Every 16 s the
window lights of a passing train sweep across it. A faint film grain covers the window.

### The inner pages

Display, Game, Controls, Mods and Options share the Home's night (the dark sky gradient and the
sodium street lamp top right) and a small component kit (`src/kit.h`, its layout rules in
`src/kit_layout.h`, pinned by `build/kit_layout_test`):

- the page title is a subway station's name band: the name in capitals on a black band with a
  cream line, framed by brown tiles, the subtitle on its right (under it in a narrow window);
- each card is a riveted steel panel;
- choices are option plates, one steel plate per choice, the chosen one sprayed red. Plates never
  wrap onto a second line: up to three sit beside the setting's name when they fit, more than three
  (or ones too wide for the column) take their own full-width line under the name, and a line too
  short for them gets less padding, then smaller text;
- on/off switches light up as a sodium indicator lamp when on;
- text and path fields are recessed, buttons are flat steel, the main action is a red spray button;
- key bindings are keycaps in recessed slots, with the key groups in brass.

The first-run wizard keeps the game's splash behind it. Its steps are a subway line under the
"Welcome" station band: one station per step (passed ones filled cream, the current one lit red,
the next ones hollow) and an end station, "Ready to play", that shows the Wonder Wheel from your
game (a drawn wheel without it). Station names get smaller, then wrap, so they never collide on a
small window. Its choices (disc image or folder, the presets) are steel plates with an indicator
lamp that lights red when chosen; the presets sit side by side when each gets enough room, else one
per line. Next is the red spray button; while the step is not done it is plain steel with a
readable label, and the line under it, in sodium light, says what is missing.

While Home is shown the window redraws about 30 times a second (any input still wakes it at
once). `--capture` draws one still: the scene's first frame with every neon lit.

### Background

The background is art from YOUR installed game, read from the profile's game folder when the game
copy checks out, decoded by `src/titleimage.cpp`, blurred and darkened:

1. The boot splash (the gang over Coney Island, with the autosave notice): the `Main.wad1`
   entry with name hash `0xFDF31D9F` in `XBoxWad.idx`, a 512x512 DXT3 texture whose top 512x384
   is the picture. Scaled to 768x576 with a light blur, so the figures and colours stay
   recognizable and the notice text is not readable.
2. Otherwise the title image in the `$$XTIMAGE` section of `default.xbe` (a 128x128 DXT1
   texture in an XPR0 bundle), scaled to 384 pixels with a heavy blur.
3. Otherwise flat dark grey (Options, About says why).

The result is cached as `bg-<look>-<hash>.png` in `$XDG_CACHE_HOME/warriors-launcher` (default
`~/.cache/warriors-launcher`) or `%LOCALAPPDATA%\warriors-launcher` on Windows; nothing is written
next to the game or the launcher. No game image is part of the launcher or this repository.

The first run (no profiles file, or `setup_done = 0`) opens a four-step wizard instead: find the
game program (looked up automatically), your own copy of the game (your disc image, or a folder
you already extracted), the save folder (default `<install>/hdd`, created on Next), and a preset. A profiles file from an older launcher has no `setup_done`; it only
opens the wizard when its profile cannot play. The preset step also asks "Do you want to see an FPS counter on screen?" ("¿Quieres ver un
contador de FPS en pantalla?"): Yes shows the four counter choices with FPS picked, No leaves it off. A profiles file
that was there before the counter existed gets the question once as a card on top of the Display page ("New: on-screen
performance counter", "Set up" / "No, thanks"); either answer, or finishing the wizard's last step, saves
`perf_overlay_asked = true` and the card is not shown again (nor while the counter is on).

The presets set resolution 1920x1080, fullscreen, widescreen, texture filtering 4x (16x in Quality and Ultra), 60 FPS mode
and the HD Glass HUD, plus `texpack-v3` next to the game as the texture pack when that folder
exists and none is chosen. **Performance** adds `--frames-in-flight 2` and nothing heavy, and
puts draw distance and effect pools back to as shipped; **Balanced** adds temporal anti-aliasing (TAA, no MSAA) with temporal upscaling (`--taa-upscale quality`), soft shadows
(shadow quality Normal), bloom, better rain, and the first step of a farther draw distance
(`--draw-distance 1.5 --prop-detail 2`), more effects (`--fx-scale 2`), the cinematic look, the enhanced sky, sharp faces and puddles,
character lighting with realistic lighting and hair definition, without ambient occlusion or lamp lights; **Quality** adds MSAA 2x with TAA and temporal upscaling (`--taa-upscale ultra`: the scene at
1477x831 for 1080p), texture filtering 16x, shadow quality High, soft shadows, shadow range, bloom,
better rain with puddles, ambient occlusion (GTAO High), contact shadows, lamp lights, real level lights, per-pixel scene lighting,
relief, the character materials, realistic lighting and hair definition, world shadows, volumetric fog, the cinematic look, the enhanced sky, sharp faces, fight details, wet characters and fight sweat; **Ultra** is
Quality at full resolution (no upscaling) with the street lamps' character shadows (`--lamp-shadows`); **Integrated graphics**
(shown between Performance and Balanced) is the profile tuned by hand on an Intel Iris Xe laptop (driver 101.6913, from about
20-25 fps to 55-60): `--resolution 1600x900` (fullscreen keeps the display's mode and scales the game's 1600x900 into it),
TAA with `--taa-upscale balanced` (941x529 for 900p) and `--dynres auto`, texture filtering 16x, soft shadows at shadow
quality Normal with shadow range, Quality's lighting and materials (GTAO Medium, lamp lights, character, world and fire light,
fight details, hair, skin, eyes and cloth, wet characters and fight sweat, relief and parallax, real level lights with the 12-light cap, world shadows on the 1024 map, wet
light streaks and materials), volumetric fog at Low instead of the light shafts, soft particles, Balanced's draw distance and
effects, the cinematic look and the enhanced sky, without MSAA, FSR 1, contact shadows, damp streets, neon reflections or
lamp shadows. Measured on an RTX 2060
with `--stats` (sharpness.md): Quality about 6.5 ms of GPU per frame in the hideout (about 12 ms on
an RTX 2050 laptop; `quality` upscaling was 5.9 ms but measured blurrier: 0.69 of native 1080p's fine detail as first shipped, 1.05
now with `ultra`, 16x filtering and the new TAA sharpening), Ultra about 13 ms in the hideout. Balanced, Quality and Integrated graphics add dynamic resolution (`--dynres auto`): the render size drops
only in frames that would miss 60 fps (on the RTX 2060 it never moves in Quality); the mission 7 benchmark measured Quality
5.7 ms, Balanced 2.0 ms, Performance 1.05 ms and Ultra 10.1 ms of GPU per frame on the RTX 2060 (with the
per-pass cost table). Performance stays at native resolution without upscaling: its scene is cheap, so temporal upscaling there
costs more (the resolve at the output size) than the pixels it saves. Sharp text is on in every preset (it is
cheap: one upscale on a worker thread when the fonts first show). Supersampling stays off in every preset, and soft
particles in every preset but Integrated graphics (opt in on the Display page).

A new profile (first run, or New) takes its preset from the graphics card (`src/gpu.cpp`).
The launcher lists the adapters through Vulkan, the game's own API (`vulkan-1.dll` on Windows,
`libvulkan.so.1` on Linux), with DXGI (Windows) or the PCI IDs and amdgpu memory in
`/sys/class/drm` (Linux) as fallbacks. For each it reads the name, the vendor and device ID, the
driver version (decoded as the vendor shows it, e.g. NVIDIA `566.36`), the device-local memory
and its budget (`VK_EXT_memory_budget`, else the heap size) and BC texture support. It keeps the
card the game will use (a discrete card before an integrated one, then the most memory) and
gives it a tier from the tier table `data/gpu_tiers.txt` (embedded at build time; its format is
described in the file):

| Tier | Cards (roughly) | Preset |
|---|---|---|
| T0 | the stronger integrated graphics: Iris Xe / Iris Plus, Intel Arc Graphics (Meteor / Arrow / Lunar Lake), Radeon 680M / 780M / 880M / 890M and newer RDNA APUs | **Integrated graphics** |
| T0 | other integrated graphics (Intel UHD / HD, Vega APUs, unrecognised names), GeForce MX / GT, any card without BC textures | **Performance** |
| T1 | GTX 1050-1650, RX 400/500, RX 5500/6400/6500, Arc A380/A580 | **Balanced** |
| T2 | RTX 2060 class: GTX 1660/1070/1080, RTX 2060-2080, 3050, 3060, 4060, RX 5600-5700, 6600, 7600, Arc A750/A770, B580 | **Quality** |
| T3 | RTX 3070 and up, RTX 4060 Ti and up, RX 6700 and up, RX 7700 and up, RX 9060 XT, RX 9070 | **Ultra** |

Rules match the card's name (or, for a card reported without a name, its PCI device ID); laptop
parts (`Laptop GPU`, `Max-Q`, RX `M`/`S`) go one tier down, not below T1. A card in no rule gets
the memory rule (under 4 GB T1, 4-8 GB T2, 8 GB and up T3); a card with under 3.5 GB is at most
T1; an unidentified card gets **Balanced**. The detection is kept in the profiles file (`gpu_*`
keys, see below) and worked out again only when the card, its driver or the table's `version`
changes, so a launcher update with the same table never moves the recommendation. The wizard's
graphics step and the Display page's preset row say what was found and what it recommends
("Detectamos: NVIDIA GeForce RTX 2060 (6 GB) — recomendado: Calidad"); any preset can still be
picked. Home says which preset a new profile got and why (for example "We picked Balanced for
your NVIDIA GeForce GTX 1050 (2 GB).", or for integrated graphics "Detectamos gráficos integrados (Intel Iris Xe
Graphics): elegimos el ajuste recomendado."). Table version 4 recomputes the stored recommendation of integrated graphics
that older launchers saved as `laptop`. "Run benchmark" (above) measures the chosen settings on the player's PC; the reports are what the tier
table is tuned from. Saved profiles are never changed. The new
profile also gets English, `--stats` and the
`ps-black` button icons when `glyph-packs/ps-black` is next to the game. On the first run the
game executable is looked up next to the launcher, then one folder up: `TheWarriors.exe` first,
then the `xbrun.exe` of earlier releases (Linux: `xbrun`).

Below the preset card, the **Video memory** meter compares what the chosen settings need with the
card's memory (the device-local heap from the same Vulkan probe, or its `VK_EXT_memory_budget`
budget when the driver reports one): green, yellow above 80%, red with a warning above 100%. It
updates as options change; the tooltip splits the estimate into resolution and effects, shadows,
HD textures, HD characters and other (driver) memory. The estimate (`src/vram.cpp`, pure, tested
in `launcher_test`) follows the runtime's allocations: the frame targets at the internal size
(resolution, supersampling, MSAA), each post effect's targets, the title's offscreen surfaces
(shadow maps) scaled by the render scale and the shadow scale, the swapchain, and the texture cache:
the selected packs measured from their files (`.dds` payloads, `.png` sizes from their headers),
of which a game loads about a third (the v4 pack's in-game union), up to the runtime's 1 GiB
cache budget. Integrated graphics are marked as shared memory; when the
probe finds no card the meter still shows the estimate. The GPU probe (started with the window)
and the pack scans run on worker threads (`src/async.h`), so the window keeps responding: the
meter says "Detecting your graphics card..." or "Measuring the texture packs..." until they finish
(a first run probes before the window opens, for its recommended profile). The constants were calibrated against
`xbrun --stats`, whose exit summary prints a `[vram]` line with the renderer's device-local memory
per category.

### Disc images

Most players have their game as an Xbox disc image (`.iso`). Wizard step 2 (and the Game page,
"Install from a disc image (.iso)") takes the image directly: the launcher reads it with its own XDVDFS
reader (`src/iso.cpp`, no other tool), checks that its `default.xbe` is The Warriors, shows the
size and the free space on the destination drive (default `<install>/game`, next to the game
program), and extracts every file on a worker thread with a progress bar and Cancel. When it
finishes, the profile's game copy is that folder. The image is opened read-only and never
changed; no game files come with the port.

- Trimmed images (xiso) and full images are both read: the game partition is looked for at
  `0x0`, `0x18300000`, `0x2080000` and `0xFD90000` ("MICROSOFT\*XBOX\*MEDIA" at the start and at
  `0x7EC` of its sector 32).
- Extraction resumes: a file already in the destination with the same size is skipped, and a
  file cut short by Cancel or an error is removed. Closing the launcher cancels it.
- Names with path separators, drive colons or control characters, `.`/`..`, folder tables with
  loops or entries outside the table, folders nested more than 32 deep and data past the end
  of the image are refused with a plain error, before anything is written.

`--prepare <dir> [--iso=<iso>]` is the same extraction as a windowless setup step for third-party
launchers (RecompLauncher's `prepare` in the release's `recomplauncher.json`). Nothing changes
unless it is given. It prints `progress <0..1> <text>` lines while it works (the number never goes
down), then `progress 1 Your disc is set up`, and exits 0. It never asks anything. When `<dir>` was
already extracted completely (a run that finished leaves `<dir>/.warriors-prepared`, and
`default.xbe` must still be The Warriors) it prints `progress 1 Already built` and exits 0 without
reading the image, so `--iso` may be left out (or point at a file that is gone). A folder without
the marker is a half-run (cancelled setup, killed process): the marker is removed first and the
missing or cut-off files are extracted again, as `--extract-iso` resumes. Not The Warriors, or not
a disc image: `wrong-input game <reason>` on stdout (the line RecompLauncher shows next to the disc
picker), the reason on stderr, exit 3; any other failure (no space, write error) prints the
reason on stderr and exits 1. `--extract-iso` and its output are unchanged.

The game runs in its own folder. Relative paths in a profile are relative to that folder, and a
relative game executable path is relative to the launcher's folder.

Portable folders: every path the profile stores (game program, game copy, save folder, texture,
sound and glyph packs, neon masks, mods folder, key map) is saved relative when it lies inside
that folder (the AppImage's `WARRIORS_DATA_DIR` for everything but the game program), so a copy
moved to another drive, user or PC, or a Steam Deck, keeps working. Paths elsewhere stay
absolute and keep working as before. A profiles file saved with absolute paths still loads; its
paths inside the folder are shown and saved relative from then on. Windows paths match without
case and with either separator (`C:\Games\W`, `c:/games/w`, `\\server\share`); a path with
`..` is kept as typed. Each Play writes
`logs/<profile>-<YYYYmmdd-HHMMSS>.log` next to the launcher; its first line is the command.

## Mods page

Lists the Lua mods in the profile's mods folder (`mods/` next to the game program, or the folder chosen
on the page) with name, version, author and description (the Spanish ones in Spanish when the mod has
them), each with an on/off switch stored in the profile's `mods` key; all are off until switched on.
Mods that change save data are marked. "Open folder" opens the mods folder; folders with an invalid
`mod.ini` are listed as skipped. The page reads each `mod.ini` with the runtime's own parser
(`runtime/src/modini.c`). Under each mod, in warning colour: "Changes save data", and the mod's safety
check (`runtime/src/modcheck.c`): leftovers from an older version in its folder, missing files, or a
`min_runtime` newer than this game's mods version (it will not run).

Choosing a folder does not switch any mod on. When the chosen folder is a single mod's own folder
(it has a `mod.ini` and no mods inside), the page uses the folder that holds it instead and says so
in the folder card (GitHub issue #10). When no mod will load, the page says why, under the
list: mods found but none switched on (in warning colour once a folder was chosen); the mods one
folder deeper (`Mods/mods/10-extra-hats`), with **Use that folder** to switch to the right one;
`.zip` / `.7z` / `.rar` archives not extracted yet; folders
without a `mod.ini` directly inside. Switched-on ids that are not in the folder are listed too
(they do not run).

"Save backups for mods" lists the backups the game makes in `<hdd>/mods-backups` before a game with a
save-changing mod (newest 5 kept): the latest one, a picker, and "Restore save backup" ("Restaurar copia
de la partida") with an in-page confirmation, disabled while the game runs. The restore copies the
current save into `mods-backups` first, so it can be undone (`backup.h` `restore_backup`).

After a crash with mods on (the last log's crash dump has a `[crash-context] mods: ...` line), Home
shows "The game closed with mods on: <names>" with "Play once without mods" (that start only adds
`--no-mods`) and "Dismiss"; either answer stores the log in `[launcher] crash_seen` so the notice is
shown once. Writing mods and the safety rules: [docs/MODDING.md](../docs/MODDING.md).

## Profiles file

`warriors-launcher.ini` next to the launcher (or the path given on the command line):

```ini
[launcher]
selected = stable
setup_done = 1
close_on_start = false
show_advanced = false
last_page = play
last_log = C:\Warriors\launcher\logs\stable-20261026-210000.log

[profile stable]
xbrun = C:\Warriors\TheWarriors.exe
disc = C:\Warriors\disc
hdd = C:\Warriors\hdd
texture_pack = C:\warriors-v2\texpack-c
resolution = 1920x1080
widescreen = true
aniso = 16
language = es

[profile test]
; an older install: profiles that point at xbrun.exe keep working
xbrun = C:\Warriors\xbrun.exe
disc = C:\Warriors\disc
hdd = C:\Warriors\hdd
frame_lock = false
```

| Key | Option | Default (left out of the command) |
| --- | --- | --- |
| `xbrun`, `disc`, `hdd` | game executable, `<disc>/default.xbe <disc>`, `--hdd` | `hdd`: empty (the game's `./hdd`) |
| `resolution` / `render_scale` | `--resolution WxH` / `--render-scale N` | empty / `1` |
| `msaa`, `aniso` | `--msaa N`, `--aniso N` | `0` (off) |
| `taa` | `--taa` | `false` |
| `taa_sharpness` | `--taa-sharpness F` (0-1, RCAS; passed only with `taa` or `taa_upscale`; a preset clears it) | `-1` (left out: runtime default 0.5) |
| `fsr` | `--fsr off\|ultra\|quality\|balanced\|performance` | `off` |
| `dynres` | `--dynres auto` (dynamic resolution: the temporal upscaling's render size drops in the frames that would miss 60 fps; passed only with `taa_upscale`; on in the presets that upscale) | `false` |
| `vrs` | `--vrs auto` (variable rate shading: flat, dark, fogged or blurred parts of the world shaded at a coarser rate; characters, HUD, text, neon and fences keep full detail; off on GPUs without VK_KHR_fragment_shading_rate and on Intel; on in Quality and Ultra, off in Performance and Balanced, where it saved less than its rate pass costs) | `false` |
| `saturation` | `--saturation F` (0.5-2, the final grade; passed when not 1; presets keep it) | `1` |
| `hdr` | `--hdr auto\|on` (HDR10 output when the display offers it; presets keep it) | `off` |
| `hdr_peak` | `--hdr-peak N` (400-10000 nits; passed with `hdr` when not 1000) | `1000` |
| `hdr_paper_white` | `--hdr-paper-white N` (80-500 nits; passed with `hdr` when not 200) | `200` |
| `taa_upscale` | `--taa-upscale off\|ultra\|quality\|balanced\|performance` (temporal upscaling; implies `--taa`, replaces `--fsr`; `quality` in the Balanced preset, `ultra` in Quality, `balanced` in Integrated graphics) | `off` |
| `upscaler` | `--upscaler fsr3` (Display > Temporal upscaler: Warriors (TAA) or AMD FSR 3.1, always shown; picking one with `taa_upscale` off sets it to `quality` and `fsr` off; passed only as `fsr3` and only with `taa_upscale`; `taa` in every preset, so `fsr3` makes the profile Custom) | `taa` |
| `widescreen`, `fullscreen` | `--widescreen`, `--fullscreen` | `false` |
| `refresh_match` | `false`: `--no-refresh-match` | `true` |
| `frame_gen` | `--frame-gen` (a generated frame between every two: 120 fps on a 120 Hz screen in fullscreen; the row shows only when the screen has a 120 Hz or faster mode) | `false` |
| `gamma_ramp` | `false`: `--no-gamma-ramp` | `true` |
| `present` | `--present` | `auto` |
| `texture_pack` | `--texture-pack DIR` | empty |
| `sound_pack` | `--sound-pack DIR` | empty |
| `mods` | `--mod ID,ID` | empty (no mod runs) |
| `mods_dir` | `--mods DIR` (only with a mod enabled) | empty = `mods/` next to the game program |
| `button_icons`, `glyph_packs` | `ps-color` / `ps-black` / `ps-white`: `--texture-pack <glyph_packs>/ps-color` (or `ps-black`, `ps-white`) before `texture_pack`, or `--button-icons ps-color` (...) without a glyph packs folder (at launch also when the folder lacks that style); `kbm` / `auto`: `--button-icons kbm` / `auto`, and with `auto` `--texture-pack <glyph_packs>/ps-black` (or `--pad-icons ps-black` without that pack) at launch when a PlayStation controller is connected | `xbox` (no option), empty |
| `icon_pack` | `--texture-pack DIR` first, before the glyph pack and `texture_pack` | empty |
| `rumble` | `--no-rumble` when `false` | `true` |
| `language` | `--language en\|es\|fr\|de\|it` | `en` |
| `spawn_scale` | `--spawn-scale N` | `1` |
| `rate_fixes`, `frame_lock` | `--no-rate-fixes`, `--no-frame-lock` when `false` | `true` |
| `input_config` | `--input-config FILE` | empty |
| `audio`, `video`, `renderer` | `--audio`, `--video`, `--renderer` | `sdl`, `sdl`, `vulkan` |
| `render_targets` | `--no-render-targets` when `false` | `true` |
| `render64` | `--render-process helper` when `true` ("64-bit renderer (experimental)", advanced options) | `false` |
| `stats`, `load_profile`, `trace` | `--stats`, `--load-profile`, `--trace` | `false` |
| `sim60` | `--sim60` (60 FPS mode) | `false` |
| `anim_interp` | `--anim-interp` ("Animaciones suaves" / "Smooth animation": in the 30 FPS mode the scene is shown between the game's updates, so it moves on every frame, one frame later; the 60 FPS mode already updates every frame) | `false` |
| `hud_style` | `hd`: `--hud-hd`, `hd-glass`: `--hud-hd-glass`, `glass`: `--hud-glass` | `original` (no option) |
| `hud_track_opacity`, `hud_fill_opacity`, `hud_frost`, `hud_height` | `--hud-hd-track-opacity`, `--hud-hd-fill-opacity`, `--hud-hd-frost`, `--hud-hd-height` after the style (hd styles only) | `-1` (left out) |
| `supersample` | `--supersample 2\|4` | `1` |
| `shadow_scale`, `shadow_soft` | `--shadow-scale N` (1 Normal, 2 High, 4 Ultra), `--shadow-soft` | `1`, `false` |
| `fx_scale` | `--fx-scale N` (Display > Effects and particles: 1 Normal, 2 More, 4 Maximum) | `1` (left out) |
| `shadow_range` | `--shadow-range` (`--shadow-range-dist F` stays in Extra arguments) | `false` |
| `frames_in_flight` | `--frames-in-flight 1-3` | `0` (left out: the runtime's 2) |
| `sharpen` | `--sharpen 1-100` (contrast-adaptive sharpening) | `0` (off) |
| `bloom`, `bloom_strength` | `--bloom`, then `--bloom-strength 0.1-3` when the strength is set | `false`, `-1` (left out: the runtime's 0.6) |
| `rain_hd` | `--rain-hd` | `false` |
| `rain_puddles` | `--rain-hd-puddles` (only with `--rain-hd`) | `false` |
| `wet_light_streaks` | `--wet-light-streaks` (only with `--rain-hd`; `--wet-light-streaks-strength F` and `--wet-light-streaks-cap N` stay in Extra arguments) | `false` (a profile saved as Quality without the key loads with it on) |
| `rain_water` | `--rain-water` (only with `--rain-hd`; Display > Effects, under Better rain; on in Quality, Ultra and Integrated graphics) | `false` (a profile saved as Quality, Ultra or Integrated graphics without the key loads with it on) |
| `wet_footprints` | `--wet-footprints` (only with `--rain-hd` and `--rain-hd-puddles`; Display > Effects, under Better rain; on in Quality, Ultra and Integrated graphics) | `false` (a profile saved as Quality, Ultra or Integrated graphics without the key loads with it on) |
| `materials` | `--materials` (only with `--rain-hd`; `--materials-strength F` stays in Extra arguments) | `false` (a profile saved as Quality without the key loads with it on) |
| `damp_streets` | `--damp-streets` (Display > Effects, Damp streets; with or without `--rain-hd`; `--damp-streets-strength F` stays in Extra arguments) | `false` (a profile saved as Quality without the key loads with it on) |
| `neon_reflections` | `--neon-reflections` (Display > Effects, Neon reflections; passed only with `neon_glow`; `--neon-reflections-strength F` stays in Extra arguments) | `false` (a profile saved as Quality without the key loads with it on) |
| `reflections` | `--reflections classic\|sssr` (Display > Effects, Reflections: Classic / SSSR; shown and passed with `rain_hd` or `damp_streets`, only as `sssr`; `--reflections-quality` stays in Extra arguments) | `classic` (every preset) |
| `contact_shadows` | `--contact-shadows` (`--contact-shadows-strength F` stays in Extra arguments) | `false` |
| `ssao`, `ssao_strength` | `--ssao`, then `--ssao-strength 0.1-2` when the strength is set (`--ssao-radius F` stays in Extra arguments) | `false`, `-1` (left out: the runtime's 0.8) |
| `ssao_mode`, `gtao_quality` | with `ssao`: `--ssao-mode gtao` (`classic` is left out), then `--gtao-quality low\|medium` with GTAO (`high` is left out) | `classic`, `high` |
| `ssgi`, `ssgi_quality`, `ssgi_strength` | `--ssgi low\|medium\|high` (Display > Lighting, Bounce lighting (SSGI)) only with `ssao` in GTAO mode (otherwise left out and the row says it needs GTAO), then `--ssgi-strength 0.1-3` when the strength is set | `false`, `medium`, `-1` (left out: the runtime's 1); off in every preset |
| `lamp_lights`, `lamp_lights_strength` | `--lamp-lights`, then `--lamp-lights-strength 0.1-3` when the strength is set | `false`, `-1` (left out: the runtime's 1) |
| `lamp_flicker` | `--lamp-flicker` (Display > Lighting, Flickering lamps; passed on its own, right after the lamp lights; it shows with any of the lamp lighting effects; changes live from the in-game menu) | `false`; on in Quality, Ultra and Integrated (a profile saved as one of them without the key loads with it on) |
| `world_lighting` | `--world-lighting` (`--world-lighting-strength F` stays in Extra arguments) | `false` (a profile saved as Quality without the key loads with it on) |
| `normal_maps` | `--normal-maps` (Display > Lighting, Relief; on in Quality only), plus `--texture-pack <install>/relief-pack` as the last texture pack when that folder exists next to the game and is not listed yet; without the folder neither is passed and the toggle says so (`--normal-strength F`, `--specular-strength F` and `--normal-baked F` stay in Extra arguments) | `false` (a profile saved as Quality without the key loads with it on) |
| `dry_highlights` | `--dry-highlights` (Display > Lighting, Metal and glass highlights, shown under Relief while it is on; on in Quality only): cars, shop windows, metal shutters, fences and signs catch the lights with bright, tight highlights, from the material that `tools/material_shine.py` writes into the relief pack (a pack without it draws as before; `--dry-highlights-strength F` stays in Extra arguments) | `false` (a profile saved as Quality without the key loads with it on) |
| `hair` | `--hair` (Display > Lighting, Better hair, shown under Character lighting while it is on and passed only with it; on in Quality only): each character's hair catches the lamps, fire and level lights in soft highlights that run across the strands, with darker lower layers (the hair is found in each skin on your computer; `--hair-strength F` stays in Extra arguments) | `false` (a profile saved as Quality without the key loads with it on) |
| `skin` | `--skin` (Display > Lighting, Realistic skin, shown under Character lighting next to Better hair while it is on and passed only with it; on in Quality only): the characters' skin lets the lamps, fire and level lights through the ears and edges with the light behind them (red), gets a warm shadow edge, a light sweat sheen (more on the face) and deeper creases (the skin is found in each character's texture on your computer; `--skin-strength F` stays in Extra arguments) | `false` (a profile saved as Quality without the key loads with it on) |
| `eyes` | `--eyes` (Display > Lighting, Realistic eyes, shown under Character lighting after Realistic skin while it is on and passed only with it; on in Quality only): the characters' eyes catch a small, sharp, wet glint of the lamps, fire and level lights over an eyeball, a faint catchlight as bright as the scene's own light, and slightly darker lid edges (the eyes are found in each character's texture on your computer; `--eyes-strength F` stays in Extra arguments) | `false` (a profile saved as Quality without the key loads with it on) |
| `cloth` | `--cloth` (Display > Lighting, Clothing materials, shown under Character lighting after Realistic eyes while it is on and passed only with it; on in Quality only): the characters' clothes react to the lights by material: leather (the vests) with a glossy highlight broken by its creases, denim with a low sheen and a fine weave, cotton matte (the clothes are classified in each character's texture on your computer; `--cloth-strength F` stays in Extra arguments) | `false` (a profile saved as Quality without the key loads with it on) |
| `wet_chars` | `--wet-chars` (Display > Lighting, Wet in the rain / "Mojados por la lluvia", shown under Character lighting after Clothing materials while it is on and passed only with it; on in Quality, Ultra and Integrated graphics; live in the in-game menu): in the rain the characters soak in over a few seconds, their clothes darker and their hair and skin glistening, and dry slowly under cover or indoors | `false` (a profile saved as Quality, Ultra or Integrated graphics without the key loads with it on) |
| `fight_sweat` | `--fight-sweat` (Display > Lighting, Sweat in fights / "Sudor en las peleas", after Wet in the rain, disabled without Realistic skin and passed only with Character lighting and Realistic skin; on in Quality, Ultra and Integrated graphics; live in the in-game menu): each fighter's skin gains a sweaty sheen the longer the fight goes on and dries after it | `false` (a profile saved as Quality, Ultra or Integrated graphics without the key loads with it on) |
| `char_pbr` | `--char-pbr` (Display > Lighting, Realistic lighting, shown under Character lighting after Clothing materials while it is on and passed only with it; on in Quality, Ultra and Balanced): key, fill and rim lights shape the characters, also away from lamps, with materials from the character maps; at launch the `char-maps` folder next to the game (else `char-maps-all`) is added as a `--texture-pack` before the relief pack (the first pack holding a map wins), with `--normal-maps` when the command line has none. Without the folder the toggle is shown off and disabled ("Needs the character maps folder (char-maps).") and neither `--char-pbr` nor Hair definition is passed; when the runtime's 8 texture packs are already listed the folder is left out the same way (logged once on stderr). A typed `--char-pbr` moves here; `--char-pbr-strength F` stays in Extra arguments | `false` (a profile saved as Quality, Ultra or Balanced without the key loads with it on) |
| `char_hair` | `--char-hair --char-hair-shells 0` (Display > Lighting, Hair definition, under Realistic lighting and passed only with it, disabled without it; on in Quality, Ultra and Balanced): each character keeps its original painted hair, shaded along its strands, with no extra hair layers. A typed `--char-hair` stays in Extra arguments (alone it means the runtime's hair layers) | `false` (a profile saved as Quality, Ultra or Balanced without the key loads with it on) |
| `parallax` | `--parallax` (Display > Lighting, Parallax relief, shown under Relief while it is on; on in Quality only): brick, cobbles, stone and wooden planks sink in and shift in 3D as the camera moves, from the height that `tools/parallax_height.py` writes into the relief pack's normal maps (a pack without it draws as before; `--parallax-depth F` stays in Extra arguments) | `false` (a profile saved as Quality without the key loads with it on) |
| `fire_light` | `--fire-light` (`--fire-light-strength F` stays in Extra arguments) | `false` (a profile saved as Quality without the key loads with it on) |
| `fight_fx` | `--fight-fx` | `false` (a profile saved as Quality, Ultra or Integrated graphics without the key loads with it on) |
| `hit_impact` | `--hit-impact` | `false` (a profile saved as Quality, Ultra or Integrated graphics without the key loads with it on) |
| `lens_flares` | `--lens-flares` | `false` (a profile saved as Quality or Ultra graphics without the key loads with it on) |
| `fresh_paint` | `--fresh-paint` (Display > Lighting, Fresh graffiti paint; on in Quality, Ultra and Integrated graphics; `--fresh-paint-dry SEC` stays in Extra arguments) | `false` (a profile saved as Quality, Ultra or Integrated graphics without the key loads with it on) |
| `broken_glass` | `--broken-glass` (Display > Lighting, Broken glass on the street; on in Quality, Ultra and Integrated graphics) | `false` (a profile saved as Quality, Ultra or Integrated graphics without the key loads with it on) |
| `fire_smoke` | `--fire-smoke` (Display > Lighting, Fire smoke; on in Quality, Ultra and Integrated graphics; `--fire-smoke-density F` stays in Extra arguments) | `false` (a profile saved as Quality, Ultra or Integrated graphics without the key loads with it on) |
| `level_lights`, `level_lights_cheap` | `--level-lights`, then `--level-lights-max 12` when cheap is set (another `--level-lights-max N` stays in Extra arguments) | `false` (a profile saved as Quality without the key loads with it on), `false` |
| `lamp_shadows` | `--lamp-shadows` (`--lamp-shadows-strength F` stays in Extra arguments) | `false` (a profile saved as Ultra without the key loads with it on) |
| `rt_shadows`, `rt_world_shadows`, `rt_reflections` | `--rt-shadows` (Display > Shadows, Ray-traced shadows (RTX), under the lamp shadows; passed only with `lamp_shadows` and the 64-bit renderer), `--rt-world-shadows on` (shown under it; passed only with `rt_shadows`), `--rt-reflections` (Ray-traced reflections (RTX), shown under it; enabled and passed only with `rt_shadows`, `reflections` = `sssr` and `rain_hd` or `damp_streets`, otherwise the row says what it needs; [docs/RT_REFLECTIONS.md](../docs/RT_REFLECTIONS.md)) | `false` (every preset; not part of the preset match) |
| `world_shadows`, `world_shadows_low` | `--world-shadows`, then `--world-shadows-size 1024` when low (`--world-shadows-strength F` and `--world-shadows-range M` stay in Extra arguments) | `false` (a profile saved as Quality without the key loads with it on), `false` |
| `shadow_pcss` | `--shadow-pcss`, only with `lamp_shadows` or `world_shadows` on (`--shadow-pcss-size F` stays in Extra arguments) | `false` |
| `light_shafts`, `light_shafts_cheap` | `--light-shafts`, then `--light-shafts-cheap` when set (`--light-shafts-strength F` stays in Extra arguments) | `false` (a profile saved as Quality without the key loads with it on), `false` (no preset sets it; not part of the preset match) |
| `volfog`, `volfog_quality` | `--volfog --volfog-quality Q` (Display: "Volumetric fog" / "Niebla volumétrica" with its quality Low / Medium / High; Q is `high` when the key is empty; `--volfog-strength F` stays in Extra arguments; the runtime skips `--light-shafts` while it runs) | `false` (on in Quality; a profile saved as Quality without the key loads with it on), empty = high (not part of the preset match) |
| `interior_smoke` | `--interior-smoke` (only with `volfog`; Display > Effects, under Volumetric fog: "Smoky interiors" / "Interiores con humo"; on in Quality, Ultra and Integrated graphics) | `false` (a profile saved as Quality, Ultra or Integrated graphics without the key loads with it on) |
| `neon_glow`, `neon_glow_strength` | `--neon-glow`, then `--neon-glow-strength 0.1-3` when the strength is set | `false`, `-1` (left out: the runtime's 1.25) |
| `neon_masks` | `--texture-pack DIR` after the texture pack, only with `neon_glow` (presets set `<install>/neon-masks` when it exists) | empty |
| `soft_particles_opt_in` | `--soft-particles` (`--soft-particles-distance F` stays in Extra arguments) | `false` |
| `fps_overlay` | `--fps-overlay` | `false` |
| `fps_overlay_items` | `--fps-overlay-items LIST` (`fps,ms,cpu,gpu` subset in that order; passed only when not `fps,ms`; empty = an older profile: FPS and ms) | empty |
| `fps_overlay_corner` | `--fps-overlay-corner C` (`tl`, `tr`, `bl`, `br`; passed only when not `tl`) | empty (`tl`) |
| `sky_hd` | `--sky-hd` | `false` |
| `skyline_3d` | `--skyline-3d`, passed only with `sky_hd` (Display, 3D city skyline; on in Quality, Ultra, Balanced and Integrated graphics) | `false` (a profile saved as Quality, Ultra, Balanced or Integrated before the key existed loads with it on and keeps its preset) |
| `sharp_fonts` | `--no-sharp-fonts` when `false` (the runtime's default is on) | `true` (a profile saved without the key loads with it on) |
| `sharp_faces` | `--sharp-faces` | `false` |
| `spray_time` | `--spray-time 100-200` | `110` |
| `dialogue_volume`, `music_volume`, `sfx_volume` | `--dialogue-volume`, `--music-volume`, `--sfx-volume` with the value in dB (-40 to 12; left out at 0) | `0` |
| `audio_hrtf`, `audio_occlusion`, `audio_air`, `audio_reverb_geo`, `audio_pathing` | `--audio-hrtf` when `true`; `--no-audio-occlusion`, `--no-audio-air`, `--no-audio-reverb-geo`, `--no-audio-pathing` when `false` (the runtime's defaults are on; the location-based reverb and the sound around corners need the Steam Audio library next to the game). Not part of any preset | `false`, `true`, `true`, `true`, `true` (a profile saved without the keys loads with these) |
| `text_fixes` | `--no-text-fixes` when `false` | `true` |
| `script_fixes` | `--no-script-fixes` when `false` | `true` |
| `smart_allies` | `--smart-allies` (Game page, Gameplay: "Smarter allies"; off in every preset, not part of the preset match) | `false` |
| `enemy_tactics` | `--enemy-tactics` (Game page, Gameplay: "Smarter enemies"; off in every preset, not part of the preset match) | `false` |
| `gpu_vertex_programs` | `auto`: nothing, so the runtime default (on) holds on every card, integrated graphics included (an Intel Iris Xe without an upscaler spent a median 40 ms of CPU per frame on the world's vertex programs, 91 ms at worst, while its GPU worked 6.8 ms); `on`: `--gpu-vertex-programs`; `off`: `--no-gpu-vertex-programs`. No control in the window: set the key, or type either flag in Extra arguments (it wins) | `auto` |
| `preset` | written by the launcher: `laptop`, `integrated`, `balanced`, `gaming`, `ultra` or `custom` (the preset the settings match; an unknown key loads as `custom` with its values intact) | |
| `extra_args` | appended as typed (`"..."` groups, backslashes are literal) | empty |

"In-game button icons" (Controls) picks the prompts. **Keyboard & mouse** (`--button-icons kbm`)
has the runtime draw a key cap (with the key's name, shortened when the icon is small: SHF,
SPC) or a small mouse with the bound button in Warriors red (dark grey bodies with a darker lower
lip or button seams, no white border) into each button cell of the game's
font/icon atlas, from the key map it loaded, so a remap shows in game the next time it starts.
Nothing is shipped: the cell positions are read from your own `paks\global.pak` when the game
starts, and the icons are painted over your own atlas (or your texture pack's). **Auto**
(`--button-icons auto`) shows those icons while you play with keyboard and mouse and the
controller's (Xbox) icons once you press a button or move a stick on a controller, switching in
game without a restart (both atlases stay cached; the switch costs nothing). The keyboard/mouse icons also cover the D-pad: the arrows, and the pulsing D-pad of the Revive
prompt and the HUD (the four bound D-pad keys, the pressed one in red). The PlayStation
choices need nothing else: the game paints its own PlayStation-style icons into the font atlases
at start-up, from your own game files (`--button-icons ps-*`). A glyph pack (the font atlas and the
big font atlas) generated with `tools/glyphs/make_ps_glyphs.py` (see its `--help` and runtime/README.md) into
`<glyph packs folder>/ps-color`, `ps-black` and `ps-white` still works and wins: the launcher passes it as
the first `--texture-pack`, so it wins over the texture pack for the font atlases and every other texture
still comes from the texture pack. The **Own icon atlas** (optional, the `icon_pack` key) is a
folder with your own edited copy of the font/icon atlas (make one with
`tools/glyphs/make_button_icons.py`); the launcher passes it as the very first `--texture-pack`, with
any button-icon style.

These options come after the older ones and before `extra_args`, so a typed option still has
the last word. Loading a profile moves the options a control now covers (`--sim60`,
`--no-sim60`, `--hud-hd-glass`, `--supersample N`, `--shadow-scale N`, `--shadow-soft`,
`--shadow-range`, `--no-shadow-range`,
`--frames-in-flight N`, `--sharpen N`, `--bloom`, `--no-bloom`, `--bloom-strength F`, `--rain-hd`, `--no-rain-hd`, `--ssao`, `--no-ssao`, `--ssao-strength F`, `--ssao-mode M`, `--gtao-quality Q`,
`--taa`, `--no-taa`, `--frame-gen`, `--no-frame-gen`, `--anim-interp`, `--no-anim-interp`, `--soft-particles`, `--no-soft-particles`, `--fps-overlay`, `--no-fps-overlay`, `--fps-overlay-items LIST`, `--fps-overlay-corner C`, `--sky-hd`, `--no-sky-hd`, `--skyline-3d`, `--no-skyline-3d`, `--sharp-fonts`, `--no-sharp-fonts`, `--sharp-faces`, `--no-sharp-faces`, `--audio-hrtf`, `--no-audio-hrtf`, `--audio-air`, `--no-audio-air`, `--audio-occlusion`, `--no-audio-occlusion`, `--audio-reverb-geo`, `--no-audio-reverb-geo`, `--neon-glow`, `--no-neon-glow`, `--neon-glow-strength F`, `--fx-scale N`, `--spray-time N`, `--dialogue-volume DB`, `--music-volume DB`, `--sfx-volume DB`, `--text-fixes`, `--no-text-fixes`, `--script-fixes`, `--no-script-fixes`) out of
`extra_args` into their keys, and the command line stays the same (tested with the validated
Windows command). The `soft_particles` key saved before v0.1.4 (when the Quality preset turned
soft particles on) is ignored and not written back, so such a profile loads with soft particles off
and keeps its preset; the opt-in is saved as `soft_particles_opt_in`. A value the runtime would reject stays typed, and so does `--hud-hd-glass`
after another `--hud` option, whose order matters.

`[launcher]` keeps `selected` (the profile), `setup_done` (`0` opens the wizard), the Play
page's `close_on_start`, `show_advanced`, the `last_page` shown, the `last_log` written, `crash_seen`
(the crashed-with-mods log whose Home notice was answered, written when set), and
`backup_saves` (`true`), `backup_count` (`5`, 1-20), `ui_scale` (`auto`), `perf_overlay_asked` (`false`) and `start_directly`
(`false`, "Start the game directly"), written only when
changed. Once a graphics card was detected it also keeps the detection: `gpu_id`
(`vendor:device:driver`, e.g. `10de:1f08:566.36`), `gpu_name`, `gpu_driver`, `gpu_tier` (`t0`-`t3`
or `unknown`), `gpu_recommended` (a preset key), `gpu_vram_mb`, `gpu_budget_mb`, `gpu_bc` (`1`, `0`,
`-1` unknown) and `gpu_table` (the tier table version). Delete them to have the card detected
again.

Booleans accept `true/false`, `yes/no`, `on/off`, `1/0`. Unknown keys stay with their profile and
unknown sections are kept when the launcher saves; comments are not kept.

## Third-party software

No game files are included with the launcher or the port: each player supplies their own copy
of the game. What `warriors-launcher.exe` ships or compiles in:

| Component | Where | License | License text |
| --- | --- | --- | --- |
| SDL 2.32.10 | `SDL2.dll`, shared with the game (imported) | zlib | `LICENSE.txt` of the SDL2 2.32.10 development package (`make sdl2-devel`), shipped as `licenses/SDL2-LICENSE.txt` |
| Dear ImGui v1.91.5 | compiled in, vendored unmodified in `third_party/imgui` | MIT | `third_party/imgui/LICENSE.txt` (`licenses/imgui-LICENSE.txt`) |
| Inter 4.1 (Regular, SemiBold) | embedded font, vendored unmodified in `third_party/inter` | SIL Open Font License 1.1 | `third_party/inter/LICENSE.txt` (`licenses/Inter-LICENSE.txt`) |
| LLVM libc++, libc++abi, libunwind (zig 0.17.0) | linked statically | Apache-2.0 with LLVM exception | zig `lib/libcxx`, `lib/libcxxabi`, `lib/libunwind` `LICENSE.TXT` |
| mingw-w64 runtime support code (zig 0.17.0) | startup and support code | ZPL 2.1 (some parts public domain or BSD) | zig `lib/libc/mingw/COPYING` |

The disc image reader (`src/iso.cpp`) and the PNG writer are the launcher's own code. Not
shipped: the Universal C Runtime (`api-ms-win-crt-*`) comes with Windows 10/11; the Linux build
uses the system's i386 SDL2. The game's own components are listed in `runtime/README.md`
(Third-party software).
