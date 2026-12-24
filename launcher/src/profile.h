/* Launcher profiles: one xbrun binary + the user's game copy (disc and hdd folders) + the
 * runtime options (runtime/src/main.c). Profiles live in a plain-text file next to the launcher:
 *
 *   [launcher]
 *   selected = stable
 *   [profile stable]
 *   xbrun = C:\Warriors\TheWarriors.exe   (key kept for older profiles; any game executable)
 *   disc = C:\Warriors\disc
 *   ...
 *
 * Keys the launcher does not know are kept with their profile, and sections it does not know
 * are kept verbatim, so a newer launcher's file survives a round trip. Comments are dropped. */
#ifndef LAUNCHER_PROFILE_H
#define LAUNCHER_PROFILE_H
#include <string>
#include <utility>
#include <vector>

namespace launcher {

constexpr int SPRAY_TIME_DEFAULT = 110; /* runtime/src/hle_ratefix.h RATEFIX_SPRAY_DEFAULT */
constexpr int SPRAY_TIME_MIN = 100, SPRAY_TIME_MAX = 200;
/* --dialogue-volume / --music-volume / --sfx-volume DB (runtime/src/hle_audio.h HLE_AUDIO_SFX3D_*). */
constexpr int AUDIO_VOLUME_MIN_DB = -40, AUDIO_VOLUME_MAX_DB = 12;
/* --level-lights-max for level_lights_cheap (runtime/src/level_lights.h: 1-32, default 32). */
constexpr const char *LEVEL_LIGHTS_CHEAP_MAX = "12";
/* --char-hair-shells for char_hair (runtime/src/char_hair.h: 0 = no shells, the strand shading only). */
constexpr const char *CHAR_HAIR_SHELLS = "0";

/* Every value at its default makes the runtime run as with no option at all. */
struct Profile {
    std::string name = "default";
    /* Game copy */
    std::string xbrun, disc, hdd;
    /* Graphics */
    std::string resolution;          /* "WxH", empty = 640x480 (or render_scale) */
    int render_scale = 1;            /* 1-8, used when resolution is empty */
    int msaa = 0;                    /* 0 = off, 2, 4, 8 */
    bool taa = false;                /* --taa (temporal anti-aliasing of the 3D scene) */
    bool frame_gen = false;          /* --frame-gen (a generated frame between every two: 120 fps on a 120 Hz screen) */
    int aniso = 0;                   /* 0 = off, 2, 4, 8, 16 */
    bool widescreen = false, fullscreen = false;
    bool refresh_match = true;       /* false: --no-refresh-match (fullscreen keeps a 144 Hz screen at 144) */
    bool movie_hd = true;            /* false: --no-movie-hd (the 640x480 movies) */
    bool gamma_ramp = true;          /* false: --no-gamma-ramp (the title's gamma ramp and Brightness setting ignored) */
    std::string present = "auto";    /* auto|mailbox|fifo|immediate|readback */
    std::string texture_pack;
    std::string sound_pack;          /* --sound-pack DIR: <cue name>.wav replacements (src/sndpack.h) */
    /* Button icons: xbox (the game's own), ps-color, ps-black or ps-white = the glyph pack
     * <glyph_packs>/ps-color|ps-black|ps-white (tools/glyphs/) layered before texture_pack when the
     * folder holds it, else the runtime's own PlayStation icons (--button-icons ps-*), kbm = key
     * caps and mouse drawings for the key map (--button-icons kbm), auto = kbm or the
     * controller's (Xbox) icons by the last used device (--button-icons auto). */
    std::string button_icons = "xbox";
    std::string glyph_packs;
    /* icon_pack: an optional folder with the user's own button-icon atlas (tools/glyphs/
     * make_button_icons.py), layered as the very first --texture-pack with any button_icons style.
     * Kept from v0.1.8 profiles; it has no row of its own in the window. */
    std::string icon_pack;
    /* Emission masks for neon_glow (<hash>.emit.png / .emit.dds, made by the user from their own
     * copy): a mask-only pack layered after texture_pack while neon_glow is on; presets set
     * install_dir/neon-masks when that folder exists. */
    std::string neon_masks;
    /* Language */
    std::string language = "en";     /* en|es|fr|de|it */
    /* Gameplay */
    int spawn_scale = 1;             /* 1-8 */
    bool rate_fixes = true, frame_lock = true;
    std::string input_config;
    bool rumble = true;              /* false: --no-rumble */
    std::string warp;                /* --warp MISSION[:CHECKPOINT] or levelNN[:CHECKPOINT], empty = off */
    /* Lua mods (docs/MODDING.md): the enabled mod ids, comma separated (--mod; empty = no mod runs),
     * and the mods folder (--mods; empty = mods/ next to the game executable). */
    std::string mods, mods_dir;
    /* Advanced */
    std::string audio = "sdl";       /* sdl|null */
    std::string video = "sdl";       /* sdl|x11|null */
    std::string renderer = "vulkan"; /* vulkan|none */
    bool render_targets = true, stats = false, trace = false;
    bool render64 = false;           /* --render-process helper: the 64-bit render helper (x64\WarriorsRender64.exe on Windows,
                                        xbrun-render64 on Linux), experimental */
    bool load_profile = false;       /* --load-profile: one [load] line per level entered */
    /* Launcher v2 controls (formerly typed in extra_args) */
    int supersample = 1;             /* --supersample 1|2|4 */
    std::string fsr = "off";         /* --fsr off|ultra|quality|balanced|performance (FSR 1 upscaling) */
    std::string taa_upscale = "off"; /* --taa-upscale off|native|ultra|quality|balanced|performance (temporal upscaling; native: AA only) */
    std::string upscaler = "taa";    /* --upscaler taa|fsr3 under temporal upscaling (taa is left out) */
    int shadow_scale = 1;            /* --shadow-scale 1-4 */
    int fx_scale = 1;                /* --fx-scale 1 Normal, 2 More, 4 Maximum (effect pools; 1 = left out) */
    bool shadow_soft = false;        /* --shadow-soft */
    bool shadow_range = false;       /* --shadow-range (character shadows stop short of floors far below) */
    int frames_in_flight = 0;        /* --frames-in-flight 1-3, 0 = left out (runtime default 2) */
    int sharpen = 0;                 /* --sharpen 1-100 (contrast-adaptive sharpening), 0 = off */
    bool bloom = false;              /* --bloom (lights glow into the 3D scene) */
    float bloom_strength = -1;       /* --bloom-strength 0.1-3 after --bloom, < 0 = left out (runtime default 0.6) */
    float taa_sharpness = -1;        /* --taa-sharpness 0-1 with TAA or temporal upscaling, < 0 = left out (runtime default) */
    bool dynres = false;             /* --dynres auto: dynamic resolution, the temporal upscaling's render size drops to hold 60 fps */
    bool dynres_saved = false;       /* the profile file had dynres (not written; parse_ini's migration) */
    bool vrs = false;                /* --vrs auto: variable rate shading, flat or blurred parts of the world shaded at a coarser rate */
    bool vrs_saved = false;          /* the profile file had vrs (not written; parse_ini's migration) */
    float camera_shake = 1;          /* --camera-shake 0-2 (scale of the camera shake: footfalls, landings, hits, finishers; 1 = as shipped, left out) */
    float saturation = 1;            /* --saturation 0.5-2 (the final grade; 1 = unchanged, left out) */
    std::string hdr = "off";         /* --hdr off|auto|on (HDR10 output when the display offers it; off left out) */
    int hdr_peak = 1000;             /* --hdr-peak 400-10000 nits with --hdr (1000 left out) */
    int hdr_paper_white = 200;       /* --hdr-paper-white 80-500 nits with --hdr (200 left out) */
    bool rain_hd = false;            /* --rain-hd (finer rain at several depths while it rains) */
    bool rain_puddles = false;       /* --rain-hd-puddles after --rain-hd (puddles with drop ripples on the wet ground) */
    bool wet_light_streaks = false;  /* --wet-light-streaks after --rain-hd (lamps and fires mirrored in the wet ground as long streaks) */
    bool wet_light_streaks_saved = false; /* the profile file had wet_light_streaks (not written; parse_ini's migration) */
    bool rain_water = false;         /* --rain-water after --rain-hd (water running along the kerbs, drips from awnings and ledges) */
    bool rain_water_saved = false;   /* the profile file had rain_water (not written; parse_ini's migration) */
    bool wet_footprints = false;     /* --wet-footprints after --rain-hd and --rain-hd-puddles (wet footprints out of the puddles) */
    bool wet_footprints_saved = false; /* the profile file had wet_footprints (not written; parse_ini's migration) */
    bool materials = false;          /* --materials after --rain-hd (the wet ground takes each surface's material: asphalt glossy, dirt mud, grass barely wet) */
    bool materials_saved = false;    /* the profile file had materials (not written; parse_ini's migration) */
    bool damp_streets = false;       /* --damp-streets (dry night streets: a faint damp sheen on asphalt, with or without --rain-hd) */
    bool damp_streets_saved = false; /* the profile file had damp_streets (not written; parse_ini's migration) */
    bool neon_reflections = false;   /* --neon-reflections after --neon-glow (neon signs mirrored in wet and damp ground) */
    bool neon_reflections_saved = false; /* the profile file had neon_reflections (not written; parse_ini's migration) */
    std::string reflections = "classic"; /* --reflections classic|sssr with better rain or damp streets (the wet ground's reflections: classic or FidelityFX SSSR) */
    bool ssao = false;               /* --ssao (ambient occlusion of the 3D world) */
    float ssao_strength = -1;        /* --ssao-strength 0.1-2 after --ssao, < 0 = left out (runtime default 0.8) */
    std::string ssao_mode = "classic";   /* --ssao-mode classic|gtao after --ssao (classic left out) */
    std::string gtao_quality = "high";   /* --gtao-quality low|medium|high after --ssao-mode gtao (high left out) */
    bool ssgi = false;               /* --ssgi QUALITY with GTAO ambient occlusion (bounce lighting) */
    std::string ssgi_quality = "medium"; /* low|medium|high: --ssgi's value when on */
    float ssgi_strength = -1;        /* --ssgi-strength 0.1-3 with --ssgi, < 0 = left out (runtime default 1) */
    bool contact_shadows = false;    /* --contact-shadows (the ground right under people and props darkens) */
    bool lamp_lights = false;        /* --lamp-lights (lamps, fire and neon light the world around them) */
    float lamp_lights_strength = -1; /* --lamp-lights-strength 0.1-3 after --lamp-lights, < 0 = left out (runtime default 1) */
    bool lamp_flicker = false;       /* --lamp-flicker (a few street lamps flicker now and then; with the lamp lighting effects) */
    bool lamp_flicker_saved = false; /* the profile file had lamp_flicker (not written; parse_ini's migration) */
    bool char_lighting = false;      /* --char-lighting (lamp light on characters per pixel, following their shape) */
    bool char_lighting_saved = false; /* the profile file had char_lighting (not written; parse_ini's migration) */
    bool hair = false;               /* --hair (better hair: strand highlights on the characters' hair; with char_lighting) */
    bool hair_saved = false;         /* the profile file had hair (not written; parse_ini's migration) */
    bool skin = false;               /* --skin (realistic skin: light through ears and rims, sweat sheen; with char_lighting) */
    bool skin_saved = false;         /* the profile file had skin (not written; parse_ini's migration) */
    bool eyes = false;               /* --eyes (realistic eyes: wet glints of the lights; with char_lighting) */
    bool eyes_saved = false;         /* the profile file had eyes (not written; parse_ini's migration) */
    bool cloth = false;              /* --cloth (clothing materials: leather, denim, cotton; with char_lighting) */
    bool cloth_saved = false;        /* the profile file had cloth (not written; parse_ini's migration) */
    bool char_pbr = false;           /* --char-pbr (realistic lighting: key, fill and rim lights, materials from the char-maps pack; with char_lighting) */
    bool char_pbr_saved = false;     /* the profile file had char_pbr (not written; parse_ini's migration) */
    bool char_hair = false;          /* --char-hair --char-hair-shells 0 (hair definition: strand shading on the painted hair; with char_pbr) */
    bool char_hair_saved = false;    /* the profile file had char_hair (not written; parse_ini's migration) */
    bool world_lighting = false;     /* --world-lighting (lamp light on walls, floors and buildings per pixel) */
    bool world_lighting_saved = false; /* the profile file had world_lighting (not written; parse_ini's migration) */
    bool normal_maps = false;        /* --normal-maps (relief from the <hash>_n / _s maps of install_dir/relief-pack, added at launch) */
    bool normal_maps_saved = false;  /* the profile file had normal_maps (not written; parse_ini's migration) */
    bool dry_highlights = false;     /* --dry-highlights (metal and glass highlights from the relief pack's material channels) */
    bool dry_highlights_saved = false; /* the profile file had dry_highlights (not written; parse_ini's migration) */
    bool parallax = false;           /* --parallax (relief with depth from the height in the relief pack's normal maps) */
    bool parallax_saved = false;     /* the profile file had parallax (not written; parse_ini's migration) */
    bool level_lights = false;       /* --level-lights (the lamp, character and world lights come from the level's own lights) */
    bool level_lights_saved = false; /* the profile file had level_lights (not written; parse_ini's migration) */
    bool level_lights_cheap = false; /* --level-lights-max 12 after --level-lights (fewer lights for integrated GPUs) */
    bool fire_light = false;         /* --fire-light (burning fire barrels light walls, floor and people with a flickering glow) */
    bool fire_light_saved = false;   /* the profile file had fire_light (not written; parse_ini's migration) */
    bool fight_fx = false;           /* --fight-fx (fight details: hit sparks, dust when someone falls, glossy HD blood) */
    bool fight_fx_saved = false;     /* the profile file had fight_fx (not written; parse_ini's migration) */
    bool hit_impact = false;         /* --hit-impact (strong blows: an instant of colour separation and a slight image jolt) */
    bool hit_impact_saved = false;   /* the profile file had hit_impact (not written; parse_ini's migration) */
    bool lens_flares = false;        /* --lens-flares (anamorphic streaks from street lamps, neon and fires) */
    bool lens_flares_saved = false;  /* the profile file had lens_flares (not written; parse_ini's migration) */
    bool wet_chars = false;          /* --wet-chars (characters wet in the rain; with char_lighting) */
    bool wet_chars_saved = false;    /* the profile file had wet_chars (not written; parse_ini's migration) */
    bool fight_sweat = false;        /* --fight-sweat (fighters' skin sweats in long fights; with char_lighting and skin) */
    bool fight_sweat_saved = false;  /* the profile file had fight_sweat (not written; parse_ini's migration) */
    bool fire_smoke = false;         /* --fire-smoke (smoke over the burning fires, lit by their flames) */
    bool fire_smoke_saved = false;   /* the profile file had fire_smoke (not written; parse_ini's migration) */
    bool fresh_paint = false;         /* --fresh-paint (a tag the player sprays looks wet, drips and dries) */
    bool fresh_paint_saved = false;   /* the profile file had fresh_paint (not written; parse_ini's migration) */
    bool broken_glass = false;        /* --broken-glass (broken bottle glass on the street, glinting under the lamps) */
    bool broken_glass_saved = false;  /* the profile file had broken_glass (not written; parse_ini's migration) */
    bool lamp_shadows = false;       /* --lamp-shadows (characters near a lit lamp or fire cast a shadow away from it) */
    bool lamp_shadows_saved = false; /* the profile file had lamp_shadows (not written; parse_ini's migration) */
    bool rt_shadows = false;         /* --rt-shadows (ray-traced lamp shadows of the characters; with lamp_shadows and render64,
                                        RT hardware only, the game keeps the old shadows otherwise); off in every preset, not part of the match */
    bool rt_world_shadows = false;   /* --rt-world-shadows on (buildings and scenery join the ray-traced shadows; with rt_shadows);
                                        off in every preset, not part of the match */
    bool rt_reflections = false;     /* --rt-reflections (ray-traced reflections in wet ground and glass; with rt_shadows, the SSSR
                                        reflections and rain_hd or damp_streets); off in every preset, not part of the match */
    bool world_shadows = false;      /* --world-shadows (buildings, props and cars cast shadows along the level's moonlight) */
    bool world_shadows_saved = false; /* the profile file had world_shadows (not written; parse_ini's migration) */
    bool world_shadows_low = false;  /* --world-shadows-size 1024 after --world-shadows (a smaller, cheaper map for integrated
                                      * GPUs) */
    bool world_shadows_low_saved = false; /* the profile file had world_shadows_low (not written; parse_ini's migration) */
    bool shadow_pcss = false;        /* --shadow-pcss (contact-hardening edges for the lamp and world shadows; passed only with one of
                                        them on); off in every preset, not part of the match; the light's size stays in Extra arguments */
    bool light_shafts = false;       /* --light-shafts (street lamps hang a visible cone of light in the air, thicker in the rain) */
    bool light_shafts_saved = false; /* the profile file had light_shafts (not written; parse_ini's migration) */
    bool light_shafts_cheap = false; /* --light-shafts-cheap after --light-shafts (a coarser, cheaper pass for integrated GPUs);
                                      * no preset turns it on, not part of preset matching */
    bool volfog = false;             /* --volfog (froxel volumetric fog: lamp, fire and neon light seen in the night air; it
                                      * replaces the light shafts in the runtime) */
    bool volfog_saved = false;       /* the profile file had volfog (not written; parse_ini's migration) */
    bool interior_smoke = false;     /* --interior-smoke after --volfog (a hanging cigarette haze indoors that shows the lamps' beams) */
    bool interior_smoke_saved = false; /* the profile file had interior_smoke (not written; parse_ini's migration) */
    std::string volfog_quality;      /* --volfog-quality low|medium|high after --volfog; empty = high; not part of preset
                                      * matching */
    bool soft_particles = false;     /* --soft-particles (smoke, fire and dust fade where they meet the ground and walls); opt-in:
                                      * off in every preset, saved as soft_particles_opt_in */
    bool fps_overlay = false;        /* --fps-overlay (the on-screen counter in a corner); off in every preset, not
                                      * part of preset matching */
    std::string fps_overlay_items;   /* --fps-overlay-items: fps,ms,cpu,gpu subset in that order (fps_overlay_mask); empty =
                                      * an older profile: fps and ms, plain --fps-overlay */
    std::string fps_overlay_corner;  /* --fps-overlay-corner tl|tr|bl|br; empty = tl */
    bool filmic = false;             /* --filmic (1979-film look of the 3D scene: tonemap, grade, halation) */
    bool auto_exposure = false;      /* --auto-exposure (eye adaptation of the 3D scene; in the filmic pass, or a small
                                      * exposure-only pass without it) */
    bool cutscene_dof = false;       /* --cutscene-dof (depth of field while the cutscene letterbox bars show; in the
                                      * filmic pass, or a small pass of its own without it) */
    bool motion_blur = false;        /* --motion-blur (per-pixel blur along the camera's motion and, with TAA, the characters';
                                      * a strength stays typed as --motion-blur=F); off in every preset, not part of the match */
    bool sky_hd = false;             /* --sky-hd (procedural night sky, moon, skyline windows and haze) */
    bool skyline_3d = false;         /* --skyline-3d (with sky_hd: a 3D New York skyline with lit windows that shifts as the camera moves) */
    bool skyline_3d_saved = false;   /* the profile file had skyline_3d (not written; parse_ini's migration) */
    bool sharp_fonts = true;         /* false: --no-sharp-fonts (the runtime's 4x font atlases are on by default; on in
                                      * every preset) */
    bool neon_glow = false;          /* --neon-glow (lit and neon signs glow at night: needs emission masks, neon_masks) */
    float neon_glow_strength = -1;   /* --neon-glow-strength 0.1-3 after --neon-glow, < 0 = left out (runtime default 1.25) */
    bool sharp_faces = false;        /* --sharp-faces (character skins upscaled 2x at runtime from the game's own textures) */
    bool sharp_faces_over_pack = false; /* --sharp-faces-over-pack (character skins stay sharp even when the texture pack
                                         * replaces them; offered only with sharp_faces and a texture pack, see
                                         * sharp_faces_over_pack_offered; off in every preset, not part of the match) */
    /* Draw distance preset: 1 = as shipped (no flags), 2-4 = farther fog/far plane and small props
     * (--draw-distance and --prop-detail, see draw_distance_args in command.cpp). */
    int draw_distance = 1;
    bool sim60 = false;              /* --sim60 */
    bool anim_interp = false;        /* --anim-interp (characters between their poses) */
    std::string hud_style = "original"; /* original|hd|hd-glass|glass */
    /* --hud-hd-track-opacity, -fill-opacity, -frost, -height after the style flag; < 0 = left
     * out. Only for the hd and hd-glass styles. */
    float hud_track_opacity = -1, hud_fill_opacity = -1, hud_frost = -1, hud_height = -1;
    int spray_time = SPRAY_TIME_DEFAULT;           /* --spray-time 100-200 percent, 110 = left out (runtime default) */
    /* Extra level in dB on the game's spoken lines, its music and every other sound
     * (--dialogue-volume, --music-volume, --sfx-volume; -40..12, 0 = left out). Not part of any preset. */
    int dialogue_volume = 0, music_volume = 0, sfx_volume = 0;
    /* Positioned (3D) sound (Sound card, not part of any preset): --audio-hrtf
     * (binaural for headphones), --no-audio-air and --no-audio-occlusion when off (the runtime's
     * defaults are on). --no-audio-reverb-geo when audio_reverb_geo is off
     * (location-based reverb with the Steam Audio library; the runtime's default is on).
     * --no-audio-pathing when audio_pathing is off (sound around corners, the same library). */
    bool audio_hrtf = false, audio_air = true, audio_occlusion = true, audio_reverb_geo = true, audio_pathing = true;
    bool text_fixes = true;          /* false: --no-text-fixes */
    bool script_fixes = true;        /* false: --no-script-fixes (mission soft-lock fixes, Game page Gameplay) */
    bool skip_intro = false;         /* --skip-intro (boot movies not played; off in the runtime and in a plain Profile,
                                      * on in every preset and in a profile file saved before the option) */
    bool skip_intro_saved = false;   /* the profile file had skip_intro (not written; parse_ini's migration) */
    bool smart_allies = false;       /* --smart-allies: the crew AI re-engages, spreads and helps (Game page; off in
                                      * every preset, not part of the preset match) */
    bool enemy_tactics = false;      /* --enemy-tactics: enemies take turns, surround and punish passivity (Game page;
                                      * off in every preset, not part of the preset match) */
    std::string gpu_vertex_programs = "auto"; /* auto|on|off: --gpu-vertex-programs / --no-gpu-vertex-programs; auto = the
                                                 runtime default (on) on every card */
    std::string preset = "custom";   /* laptop|balanced|gaming|ultra|custom: detect_preset() when saved */
    std::string extra_args;          /* appended as typed (split like a shell, no escapes) */
    std::vector<std::pair<std::string, std::string>> unknown;
};

/* The graphics card the recommended preset was worked out for (gpu.h refresh_gpu_detection), as
 * gpu_* keys of [launcher]; written only when a card was detected. */
struct GpuDetection {
    std::string id;                  /* vendor:device:driver ("10de:1f08:566.36"), empty = nothing detected */
    std::string name, driver;        /* display name, decoded driver version */
    std::string tier;                /* t0..t3 or unknown (gpu_tier_key) */
    std::string recommended;         /* preset key (preset_key) */
    int vram_mb = 0, budget_mb = 0;  /* device-local memory and its budget, 0 = unknown */
    int bc = -1;                     /* BC texture support: 1, 0, -1 = unknown */
    int table = 0;                   /* the tier table version it was worked out with */
};

/* The [launcher] section besides "selected". */
struct LauncherSettings {
    int setup_done = -1;             /* -1 = not in the file (an older launcher wrote it) */
    bool close_on_start = false, show_advanced = false;
    std::string last_page, last_log;
    std::string crash_seen;          /* the crashed-with-mods log whose Home notice was answered (mods.h) */
    std::string ui_language;         /* the launcher's own language: en|es, empty = the system's */
    bool backup_saves = true;        /* copy the save before each PLAY (backup.h) */
    int backup_count = 5;            /* backups kept per save folder, 1-20 */
    bool start_directly = false;     /* #19: opening the launcher starts the selected profile (autostart.h) */
    bool perf_overlay_asked = false; /* the one-time on-screen counter question was answered (wizard or Display page card) */
    std::string ui_scale;            /* interface size: auto (or empty)|1|1.25|1.5 (uiscale.h) */
    GpuDetection gpu;
    std::vector<std::pair<std::string, std::string>> unknown;
};

/* A controller's own settings (the Controls page's Controllers panel), for every profile, in a
 * [controller KEY] section: KEY is the SDL GUID in lower case, with #K for the Kth (2 and up) of
 * identical controllers attached at once (controller_key). */
struct ControllerPref {
    std::string key;
    std::string name;                /* the name shown instead of SDL's, empty = SDL's */
    int player = 0;                  /* 1-4 (--pad-slot), 0 = Auto */
    std::vector<std::pair<std::string, std::string>> unknown;
};

struct ProfileFile {
    std::vector<Profile> profiles;
    std::string selected;
    LauncherSettings settings;
    std::vector<ControllerPref> controllers; /* written when they have a name, a player or unknown keys */
    std::vector<std::string> other_sections; /* unknown sections, raw lines incl. the header */
};

/* Parses the file text; returns false on a malformed line (out is still filled with what was
 * readable). Warnings (unknown keys, bad values, bad lines) go to *warnings when given. */
bool parse_ini(const std::string &text, ProfileFile &out, std::vector<std::string> *warnings);
std::string write_ini(const ProfileFile &file);

bool load_ini(const std::string &path, ProfileFile &out, std::vector<std::string> *warnings, std::string *err);
bool save_ini(const std::string &path, const ProfileFile &file, std::string *err);

/* The key = value pairs of p's [profile] section, as write_ini writes them (file order). */
std::vector<std::pair<std::string, std::string>> profile_pairs(const Profile &p);

/* The in-game settings' pending file (runtime/src/settings_model.h SM_PENDING_MAGIC): its first line,
 * then "[profile NAME]" and "KEY = VALUE" lines, the settings the player changed in the game. Each key
 * the in-game menu offers (SM_MENU) with a value in its domain is set in that profile with the same
 * rules as parse_ini; any other key or a bad value is ignored (a warning). Returns the number of keys
 * set, or -1 when the text is not such a file (no magic line, no or a second section, a line without
 * '=', a profile file has no profile of that name): then file is left as it was. */
int merge_pending(ProfileFile &file, const std::string &text, std::vector<std::string> *warnings);

/* Moves the options a control now covers (--sim60/--no-sim60, --hud-hd-glass, --supersample N,
 * --shadow-scale N, --shadow-soft, --shadow-range / --no-shadow-range, --frames-in-flight N, --sharpen N, --bloom / --no-bloom,
 * --bloom-strength F, --rain-hd / --no-rain-hd, --rain-hd-puddles / --no-rain-hd-puddles, --wet-light-streaks / --no-wet-light-streaks, --materials / --no-materials, --damp-streets / --no-damp-streets, --neon-reflections / --no-neon-reflections, --dry-highlights / --no-dry-highlights, --parallax / --no-parallax, --fight-fx / --no-fight-fx, --hit-impact / --no-hit-impact, --lens-flares / --no-lens-flares, --wet-chars / --no-wet-chars, --fight-sweat / --no-fight-sweat, --ssao / --no-ssao, --contact-shadows / --no-contact-shadows, --ssao-strength F, --ssao-mode classic|gtao, --gtao-quality low|medium|high, --world-shadows / --no-world-shadows, --world-shadows-size 1024 / 2048, --lamp-lights / --no-lamp-lights, --lamp-lights-strength F, --neon-glow / --no-neon-glow, --neon-glow-strength F, --char-lighting / --no-char-lighting, --hair / --no-hair, --skin / --no-skin, --eyes / --no-eyes, --cloth / --no-cloth, --char-pbr / --no-char-pbr, --world-lighting / --no-world-lighting, --normal-maps / --no-normal-maps, --soft-particles / --no-soft-particles, --fps-overlay / --no-fps-overlay, --fps-overlay-items LIST, --fps-overlay-corner C, --sharp-fonts / --no-sharp-fonts, --filmic / --no-filmic, --auto-exposure / --no-auto-exposure, --cutscene-dof / --no-cutscene-dof, --motion-blur / --no-motion-blur, --sky-hd / --no-sky-hd, --sharp-faces / --no-sharp-faces, --sharp-faces-over-pack / --no-sharp-faces-over-pack, --fx-scale N (1-4), --spray-time N, --dialogue-volume DB, --music-volume DB, --sfx-volume DB, --text-fixes / --no-text-fixes, --script-fixes / --no-script-fixes, --skip-intro / --no-skip-intro) from extra_args into their fields, so the command line stays the same: the
 * fields come before extra_args and the runtime keeps the last value of each. A value the runtime
 * would reject stays typed, and so does --hud-hd-glass after another --hud option (its order
 * matters) or on top of the glass style (--soft-particles-distance F stays typed). parse_ini calls it
 * for every profile. Returns the number of options moved. */
int migrate_extra_args(Profile &p);

/* The on-screen counter's items (Profile::fps_overlay_items) as a mask of FPS_OVERLAY_*: empty is
 * fps + ms (what --fps-overlay alone shows). set_fps_overlay_mask saves a non-empty mask in the
 * runtime's order ("fps,ms,cpu,gpu"). enable_fps_overlay turns the counter on, FPS only unless the
 * profile already has items (or is an older one with none: fps + ms stays). */
enum { FPS_OVERLAY_FPS = 1, FPS_OVERLAY_MS = 2, FPS_OVERLAY_CPU = 4, FPS_OVERLAY_GPU = 8 };
int fps_overlay_mask(const Profile &p);
void set_fps_overlay_mask(Profile &p, int mask);
void enable_fps_overlay(Profile &p);
/* "cpu,fps" -> its mask; -1 for an empty, unknown or malformed list (the runtime's rule). */
int parse_fps_overlay_items(const std::string &s);
/* Whether the Display page offers the one-time "new: on-screen counter" card: not asked yet and the
 * counter is off in the profile. */
bool perf_overlay_offer(const ProfileFile &file, const Profile &p);

/* True when the "sharp faces over texture pack" option means something: sharp faces on and a
 * texture pack chosen. The launcher shows the toggle and passes --sharp-faces-over-pack only then. */
bool sharp_faces_over_pack_offered(const Profile &p);
/* Bounce lighting is passed (--ssgi): on, with ambient occlusion in GTAO mode (it rides on its passes). */
bool ssgi_used(const Profile &p);
/* The ray-traced reflections can work (the toggle is enabled): the 64-bit renderer, the lamp shadows
 * and their rays, the SSSR reflections and wet ground (better rain or damp streets). */
bool rt_reflections_offered(const Profile &p);
/* --rt-reflections is passed: offered and on. */
bool rt_reflections_used(const Profile &p);

/* Display > Image's upscaling pills, one upscaler at a time. FSR 1 (choose_fsr) turns temporal
 * upscaling off; a temporal upscaling mode (choose_taa_upscale) turns FSR 1 off. The temporal
 * upscaler row (Warriors (TAA) / AMD FSR 3.1) always shows: picking one (choose_upscaler) while
 * temporal upscaling is off turns it on at quality (the mode --upscaler implies) and FSR 1 off.
 * upscaler_shown is the pill shown selected: "" while temporal upscaling is off. */
void choose_fsr(Profile &p, const std::string &mode);
void choose_taa_upscale(Profile &p, const std::string &mode);
void choose_upscaler(Profile &p, const std::string &upscaler);
const char *upscaler_shown(const Profile &p);

/* Graphics presets. Each sets the covered fields: resolution, widescreen, fullscreen, msaa,
 * supersample, aniso, shadow_scale, shadow_soft, shadow_range, frames_in_flight, sim60, hud_style (the HUD
 * overrides cleared), bloom (its strength cleared), rain_hd, rain_puddles, wet_light_streaks (Quality), materials (Quality), damp_streets (Quality), neon_reflections (Quality), hair, skin, eyes and cloth (Quality), char_pbr and char_hair (Balanced and Quality), normal_maps and, dry_highlights and parallax (Quality), ssao (its strength cleared), contact_shadows, lamp_lights (its strength cleared), lamp_flicker (Quality, Ultra and Integrated), level_lights (Quality; level_lights_cheap off in every preset), neon_glow (its strength cleared; on in Balanced and Quality), char_lighting, world_lighting, fire_light and light_shafts (Quality and Ultra; fight_fx in Quality, Ultra and Integrated; wet_chars and fight_sweat in Quality, Ultra and Integrated; hit_impact in Quality, Ultra and Integrated; lens_flares in Quality and Ultra; light_shafts_cheap off in every preset, not part of the match), fire_smoke, rain_water, wet_footprints and interior_smoke (Quality, Ultra and Integrated), world_shadows (Quality; world_shadows_low off in every preset, matched only while world_shadows is on), soft_particles and motion_blur (off in every preset: opt-in, motion_blur not part of the match), sharp_fonts (on in every preset), filmic, auto_exposure and cutscene_dof (with the filmic look: Balanced and Quality), sky_hd and skyline_3d (Quality, Ultra, Balanced and Integrated) and sharp_faces, sharp_faces_over_pack and fps_overlay (off in every preset, not part of the match), and skip_intro (on in every preset; a Game option, not part of the match), plus install_dir/texpack-v3 as the texture
 * pack when that folder exists and none is chosen. Laptop (Performance): 1920x1080 fullscreen
 * widescreen, aniso 4, 2 frames in flight, sim60, hd-glass HUD, no bloom, no better rain, no puddles, no ambient
 * occlusion, no contact shadows, no lamp lights, no character lighting, no filmic look, no enhanced sky, and draw distance and effect pools back to as shipped (1).
 * Balanced: the same with TAA and temporal upscaling (taa_upscale quality), soft shadows at shadow scale 1, bloom, better rain with puddles, draw
 * distance 2 and effect pools 2, the filmic look, the enhanced sky and character lighting, no lamp lights (the mildest step up; both part of its match), frames in flight
 * left to the runtime. Gaming (Quality): MSAA 2 with TAA and temporal upscaling (taa_upscale ultra), aniso 16, shadow scale 2, soft shadows, shadow range,
 * bloom, better rain with puddles, ambient occlusion, contact shadows, lamp lights, character lighting, the filmic look and the enhanced sky, frames in flight left to the runtime,
 * draw distance and pools left as they are; lamp_shadows off; taa_sharpness cleared in every preset (part of the match). Ultra: Quality without upscaling (taa_upscale off) and with
 * lamp_shadows. Integrated (integrated graphics, the profile tuned by hand on an Iris Xe
 * laptop): 1600x900 with TAA and temporal upscaling (taa_upscale balanced) and dynamic resolution, aniso 16, soft shadows at
 * shadow scale 1 with shadow range, Quality's lighting and materials (GTAO medium, lamp, character, world and fire lights,
 * hair, skin, eyes and cloth, relief and parallax, the level's lights capped at 12, world shadows on the 1024 map, low
 * volumetric fog instead of the light shafts, soft particles), Balanced's draw distance and pools, and no MSAA, contact
 * shadows, damp streets, neon reflections or lamp shadows; its fog quality is part of its match. fsr and taa_upscale are
 * covered too (fsr off in every preset). Supersampling stays off in all (opt in by hand). Any other combination is Custom.
 * The values are stable keys of the saved files' order, not the cards' order: gui.cpp shows Integrated between
 * Performance and Balanced. */
enum class Preset { Laptop, Balanced, Gaming, Ultra, Integrated, Custom };
void apply_preset(Profile &p, Preset preset, const std::string &install_dir);
Preset detect_preset(const Profile &p);
const char *preset_key(Preset preset);          /* laptop|balanced|gaming|ultra|integrated|custom */
Preset preset_from_key(const std::string &key); /* Custom for an unknown key */

/* The profile a first run and the New button start from: preset (gpu.h's preset_for_gpu picks it
 * from the PC's graphics card; Custom gives Balanced) with English, stats and PlayStation black
 * button icons. The packs are install_dir/glyph-packs/ps-black and install_dir/texpack-v3, each
 * set only when its folder exists, so a missing pack never becomes a broken --texture-pack.
 * Plain Profile() keeps the runtime defaults, so saved profiles parse as before. */
Profile recommended_profile(const std::string &install_dir, Preset preset = Preset::Gaming);

/* A name not used by another profile in file, based on base ("base", "base 2", ...). */
std::string unique_profile_name(const ProfileFile &file, const std::string &base);

/* The ControllerPref key of the nth (1-based) attached controller with an SDL GUID string. */
std::string controller_key(const std::string &guid, int nth);
ControllerPref *find_controller(ProfileFile &file, const std::string &key);   /* nullptr when absent */
const ControllerPref *find_controller(const ProfileFile &file, const std::string &key);
ControllerPref &controller_pref(ProfileFile &file, const std::string &key);   /* added when absent */
/* Player 1-4 (or 0, Auto) for a controller; a player another controller had goes back to Auto. */
void set_controller_player(ProfileFile &file, const std::string &key, int player);

/* A float as the ini and the command line write it (%.3g: 0.25, 4, 1.5). */
std::string format_float(float v);

} // namespace launcher
#endif
