/* High-level emulation (HLE) of the Direct3D 8 API boundary: every D3D8 library entry point the
 * title calls is replaced with a host function, so the statically linked D3D8 code never
 * programs the NV2A (MMIO at 0xFD000000). Device, surfaces, textures and buffers are guest-memory
 * objects with the Xbox D3DResource layout; Clear fills the render target, Swap posts the back
 * buffer to the host video backend (src/video.h). Title code that writes D3D globals inline
 * (D3D_g_RenderState, deferred state arrays, dirty flags) keeps writing them at their original
 * addresses; nothing consumes them yet (the title's blend and depth states arrive through
 * SetRenderState_Simple). */
#ifndef HLE_D3D_H
#define HLE_D3D_H
#include "hle_audio.h"   /* HleLookup, HLE_SIG_LEN */
#include "renderer.h"    /* RState */
#include "hud_glass.h"   /* HudGlassConfig */
#include "bloom.h"       /* BloomConfig */
#include "filmic.h"      /* FilmicConfig */
#include "hdr.h"         /* HdrConfig */
#include "auto_exposure.h"   /* AutoExposureConfig */
#include "dof.h"         /* DofConfig */
#include "motion_blur.h" /* MotionBlurConfig */
#include "shadow_range.h" /* ShadowRangeConfig */
#include "lamp_shadow.h" /* LampShadowConfig */
#include "rt_shadows.h" /* RtShadowConfig */
#include "world_shadow.h" /* WorldShadowConfig */
#include "shadow_pcss.h" /* ShadowPcssConfig */
#include "rain.h"        /* RainConfig */
#include "ssao.h"        /* SsaoConfig */
#include "lamp_lights.h" /* LampLightsConfig */
#include "light_shafts.h" /* LightShaftsConfig */
#include "volfog.h"       /* VolfogConfig */
#include "interior_smoke.h" /* InteriorSmokeConfig */
#include "wet_streaks.h"  /* WetStreaksConfig */
#include "materials.h"    /* MaterialsConfig */
#include "damp.h"         /* DampConfig */
#include "neon_refl.h"    /* NeonReflConfig */
#include "sssr.h"         /* SssrConfig */
#include "char_light.h"  /* CharLightConfig */
#include "char_pbr.h"    /* CharPbrConfig */
#include "char_hair.h"   /* CharHairConfig */
#include "hair.h"        /* HairConfig */
#include "hats.h"        /* HatConfig */
#include "world_light.h" /* WorldLightConfig */
#include "fire_light.h"  /* FireLightConfig */
#include "fire_smoke.h"  /* FireSmokeConfig */
#include "fresh_paint.h"  /* FreshPaintConfig */
#include "rain_water.h"  /* RainWaterConfig */
#include "broken_glass.h" /* BrokenGlassConfig */
#include "char_sheen.h"  /* CharSheenConfig */
#include "level_lights.h" /* LevelLightsConfig */
#include "gpu_skin.h"    /* GpuSkinConfig */
#include "soft_particles.h"   /* SoftConfig */
#include "vsh.h"         /* VshProgram */
#include "sky.h"         /* SkyConfig */
#include "sharp_faces.h" /* SharpFacesConfig */
#include "neon_glow.h"   /* NeonGlowConfig */
#include "cam_fx.h"      /* CamFxConfig */
#include <stdint.h>

/* Patches the D3D entry points (same rules as hle_audio_install: an entry is patched only when
 * its first bytes match and its symbol, if known, resolves to the same address). */
int hle_d3d_install(HleLookup lookup);
void hle_d3d_summary(void);              /* per-function call counts, frames, last clear color */
extern int hle_d3d_log_limit;            /* log lines per function after the first Swap (default 1) */
extern int hle_d3d_frame_limit;          /* exit after this many presented frames (0 = no limit) */
extern const char *hle_d3d_dump_path;    /* BMP of the last presented frame, written on exit */
extern const char *hle_d3d_video;        /* video backend preference ("sdl" or "null") */
extern const char *hle_d3d_renderer;     /* host renderer: "vulkan" (default, CPU path if it fails) or "none" */
extern int hle_d3d_tri_check;            /* --tri-check / XB_TRI_CHECK=1: log non-finite and exploded post-transform vertices (tri_check.h) */
/* Always-on [hitch] / [level-summary] lines (perf_log.h): the name of each level the title loads
 * (any thread; the summary of the previous level is printed at the next presented frame), and
 * whether a level load is pending (the frames are loading frames; NULL: unknown). */
void hle_d3d_level_loaded(const char *name);
extern int (*hle_d3d_level_pending)(void);
extern int hle_d3d_stats;                /* --stats: a timing line per 60 presented frames */
/* Called at each Swap on the guest thread with the title's ms clock (diagnostics such as --ai-debug);
 * last is set on the frame-limit frame. NULL = none. */
extern void (*hle_d3d_swap_hook)(uint32_t swap, uint32_t game_ms, int last);
/* Live control (src/gamectl.h). pace: called on the guest thread at every Swap after the frame was
 * queued and the input script stepped, before the 60 Hz pacing sleep; nonzero skips that sleep.
 * host_frame: called on the host thread after each presented frame with the shown pixels
 * (0x00RRGGBB, pitch w; NULL when the frame went to a swapchain), its sequence number, its
 * recorded draws and movie draws. NULL: none. */
extern int (*hle_d3d_pace_hook)(uint32_t swap);
extern void (*hle_d3d_host_frame_hook)(const uint32_t *px, uint32_t w, uint32_t h, uint32_t seq, uint32_t draws, uint32_t movie);
/* The in-game settings menu (src/hle_settings.h): called on the host
 * thread after each presented frame (the frame boundary its live changes apply at). NULL: none. */
extern void (*hle_d3d_settings_hook)(void);
/* Photo mode (src/hle_photo.h): the frozen-frame replay.
 * hle_d3d_photo_freeze(1): the guest's render thread blocks at the end of its next Swap (the frame
 * queued; the title's clock held, hle_xapi_clock_hold) until hle_d3d_photo_freeze(0).
 * hle_d3d_photo_frozen(): 1 once it is blocked and the host has taken its last frame: from then on
 * hle_d3d_service replays that frame every host poll hle_d3d_photo_view asks for one, with the view
 * it fills (its clip-space matrix on every back-buffer 3D draw's positions and on the GPU-skinned
 * draws' c69-c72, its view change on the frame's view-dependent inputs); a readback replay is
 * rendered offscreen (no present, no menu overlay) and handed to hle_d3d_photo_pixels.
 * hle_d3d_photo_camera: the frozen frame's world-to-clip matrix (rows x y z w, a world program's
 * c69-c72): 1, or 0 when it has none (no 3D world: a menu, a movie). */
typedef struct {
    float m[4][4];       /* clip-space matrix (column form: clip' = m clip) of back-buffer 3D draws */
    float m_sky[4][4];   /* the same for draws whose view has no translation (the sky dome) */
    float d[4][4];       /* view change (entry view -> photo view, column form; x right, y up, z forward) */
    float sx, sy, ox, oy;   /* the clip-space part of m (zoom, tile, jitter): x' = sx x + ox w, y' = sy y + oy w */
    int hide_hud;        /* 2D draws (the HUD, the title's menus) left out */
    int hide_chars;      /* character draws left out */
    int readback;        /* a capture frame: offscreen, to hle_d3d_photo_pixels */
} HleD3dPhotoView;
void hle_d3d_photo_freeze(int on);
int hle_d3d_photo_frozen(void);
int hle_d3d_photo_camera(float wvp[4][4]);
/* The renderer's output size (a replayed frame's readback), known on the game side (no renderer query). */
void hle_d3d_photo_output(int *w, int *h);
extern int (*hle_d3d_photo_view)(HleD3dPhotoView *v);
extern void (*hle_d3d_photo_pixels)(const uint32_t *px, uint32_t w, uint32_t h);
/* photo mode's --photo-prepare flag (hle_photo.h), read by renderer_open; NULL: photo mode not installed. */
extern const int *hle_d3d_photo_prepare_hook;
/* Live setters for it, on the host thread at that boundary; 0 done, -1 not possible in this run (the
 * renderer did not start with temporal upscaling / TAA). hle_d3d_live_ok(): 1 when they can work. */
int hle_d3d_live_upscale_mode(const char *mode);   /* native|ultra|quality|balanced|performance (clamped to the start size) */
int hle_d3d_live_dynres(int on);
int hle_d3d_live_taa_sharpness(float s);           /* < 0: the automatic sharpness */
void hle_d3d_live_saturation(float s);              /* the final grade's saturation, from the next frame */
void hle_d3d_live_hdr_levels(float peak, float paper);   /* HDR peak / paper white (nits) */
int hle_d3d_live_upscale_ok(void);
int hle_d3d_live_taa_ok(void);
/* The title's game clock (ms; it stops while the game is paused); 0 when unreadable. Guest thread. */
int hle_d3d_game_clock_ms(uint32_t *ms);
/* HD output, host side only (the title keeps its 640x480 device):
 * --render-scale N, --resolution WxH, --msaa N, --aniso N, --widescreen. */
extern int hle_d3d_render_scale, hle_d3d_res_w, hle_d3d_res_h, hle_d3d_msaa, hle_d3d_aniso, hle_d3d_widescreen;
/* Graphics options: --supersample N (internal render size N x the output, box-filtered down;
 * RendererConfig.supersample), --shadow-scale N (the title's render targets at N x their scaled
 * size) and --shadow-soft (3x3 PCF on the character shadows). 0 = off / the default. */
extern int hle_d3d_supersample, hle_d3d_shadow_scale, hle_d3d_shadow_soft;
extern int hle_d3d_sharpen; /* --sharpen 0-100 (RendererConfig.sharpen) */
extern int hle_d3d_fps_overlay;        /* --fps-overlay (RendererConfig.fps_overlay) */
extern int hle_d3d_fps_overlay_corner; /* --fps-overlay-corner: FPS_CORNER_* (fps_overlay.h) */
extern int hle_d3d_fps_overlay_items;  /* --fps-overlay-items: FPS_ITEM_* mask, 0 = FPS_ITEMS_DEFAULT (fps, ms) */
extern int hle_d3d_dynamic_state;     /* --no-dynamic-state = 0 (RendererConfig.no_dynamic_state) */
extern int hle_d3d_pipeline_async;    /* --sync-pipelines = 0 (RendererConfig.pipeline_async) */
extern int hle_d3d_vrs;               /* --vrs: RENDERER_VRS_* (RendererConfig.vrs) */
extern int hle_d3d_pipeline_cache;     /* --no-pipeline-cache = 0 (RendererConfig.no_pipeline_cache) */
extern const char *hle_d3d_pipeline_cache_dir; /* the --hdd folder (RendererConfig.pipeline_cache_dir); NULL: memory only */
/* --present auto|mailbox|fifo|immediate|readback: auto = a Vulkan swapchain in the SDL window
 * (mailbox when available, else fifo); readback = the renderer's image read back and shown by
 * the video backend (always used with --video x11|null, --dump-frame or when the swapchain
 * cannot be made). --fullscreen starts in desktop fullscreen. */
extern const char *hle_d3d_present;
/* --frames-in-flight N (1-3, default 2): frames the GPU may still be executing when the swapchain
 * path moves on to the next one (RendererConfig.frames_in_flight); 1 = wait after each present. */
extern int hle_d3d_frames_in_flight;
/* --direct-geometry / --no-direct-geometry (on by default): the renderer writes each frame's vertices
 * straight into its mapped geometry buffer (RendererConfig.direct_geometry) instead of a host copy. */
extern int hle_d3d_direct_geometry;
/* --hud-hd / --hud-glass and their tunables (src/hud_glass.h; off by default): the target health
 * bars are restyled (thicker, outline, gradient fill) or drawn as low-opacity bars on a
 * frosted-glass panel (renderer_glass); the rage meter (player panel) is never changed. */
extern HudGlassConfig hle_d3d_glass;
/* --bloom, --bloom-strength, --bloom-threshold (src/bloom.h; off by default): glow of the 3D scene,
 * split from the HUD after the frame's last depth-tested back-buffer draw (renderer_bloom). */
extern BloomConfig hle_d3d_bloom;
/* --filmic, --filmic-strength, --filmic-grain, --filmic-vignette, --filmic-lut (src/filmic.h; off
 * by default): the filmic look of the 3D scene, applied where it ends, before the HUD
 * (renderer_filmic). */
extern FilmicConfig hle_d3d_filmic;
/* --hdr off|auto|on, --hdr-peak NITS, --hdr-paper-white NITS, --saturation F (src/hdr.h; HDR off and
 * saturation 1 by default): HDR10 output when the display offers it, the final grade's saturation. */
extern HdrConfig hle_d3d_hdr;
/* --auto-exposure, --auto-exposure-strength (src/auto_exposure.h; off by default): the eye
 * adaptation at the filmic anchor (with the filmic look, or a minimal exposure-only pass without it). */
extern AutoExposureConfig hle_d3d_auto_exposure;
/* --cutscene-dof, --cutscene-dof-strength (src/dof.h; off by default): depth of field at the filmic
 * anchor while the title's cutscene letterbox bars show. */
extern DofConfig hle_d3d_dof;
/* --motion-blur, --motion-blur=F, --motion-blur-strength F (src/motion_blur.h; off by default): per-pixel motion blur of the
 * 3D scene along the motion TAA and frame generation already build, at the filmic anchor, before the HUD. */
extern MotionBlurConfig hle_d3d_motion_blur;
/* --rain-hd, --rain-hd-density (src/rain.h; off by default): while the title draws its rain layers,
 * they are replaced by the renderer's procedural rain (renderer_rain) in their place. */
extern RainConfig hle_d3d_rain;
/* --sky-hd (src/sky.h; off by default): the title's sky dome and cloud cap are replaced by the
 * renderer's procedural sky (renderer_sky), and its skyline backdrop gets windows and haze
 * (renderer_skyline). */
extern SkyConfig hle_d3d_sky;
/* --sharp-faces (src/sharp_faces.h; off by default): character skins are upscaled 2x from the game's
 * own texels on a worker thread; a texture pack or built-in replacement for the same texture wins. */
extern SharpFacesConfig hle_d3d_sharp_faces;
/* --neon-glow (src/neon_glow.h; off by default): textures with an emission mask (<hash>.emit.png /
 * .emit.dds in a texture pack) keep their lit texels' own colour through fog and darkness and mark
 * them in the bloom light mask (renderer_set_emission). */
extern NeonGlowConfig hle_d3d_neon_glow;
/* --ssao, --ssao-strength, --ssao-radius (src/ssao.h; off by default): ambient occlusion of the
 * opaque 3D world, applied after its last opaque draw (renderer_ssao), before effects and HUD. */
extern SsaoConfig hle_d3d_ssao;
/* --lamp-lights, --lamp-lights-strength (src/lamp_lights.h; off by default): the title's lamp halos
 * become point lights that light the opaque 3D world around them (renderer_lamp_lights). */
extern LampLightsConfig hle_d3d_lamp;
/* --light-shafts, --light-shafts-strength, --light-shafts-cheap (src/light_shafts.h; off by default):
 * the lamp halos' lights (as for --lamp-lights, which it does not need) and the fires of --fire-light
 * hang a visible cone or glow of light in the air, thicker while the title's rain falls
 * (renderer_light_shafts). */
extern LightShaftsConfig hle_d3d_shafts;
/* --volfog, --volfog-quality, --volfog-strength (src/volfog.h; off by default): the same lights
 * (the level's lamps or the halos, the fires of --fire-light, the neon signs of
 * --neon-reflections) seen in the night air through a froxel volume (renderer_volfog); while on,
 * --light-shafts is skipped. */
extern VolfogConfig hle_d3d_volfog;
/* --interior-smoke (src/interior_smoke.h; off by default): with --volfog, a hanging tobacco haze
 * indoors (no rain layers, and no sky dome or a roof all round the camera), thicker under the
 * ceiling and drifting slowly, which shows the lamps' beams (RVolfog.smoke); eased in and out. */
extern InteriorSmokeConfig hle_d3d_ismoke;
/* --wet-light-streaks, --wet-light-streaks-strength, --wet-light-streaks-cap (src/wet_streaks.h; off
 * by default): with --rain-hd's wet ground, the frame's lights (the lighting's list: the level's
 * lights or the lamp halos, and the fires of --fire-light; none of those options is needed) are
 * mirrored in the wet ground as long streaks, and rays that find nothing reflect the fog colour. */
extern WetStreaksConfig hle_d3d_wet_streaks;
/* --materials, --materials-strength (src/materials.h; off by default): with --rain-hd's wet ground,
 * each level's top-down material map is built from its collision mesh (the disc's <level>.lev,
 * read at the level load: hle_d3d_materials_disc) and the wet ground takes each surface's look
 * (asphalt glossy, dirt matte mud, grass barely wet). */
extern MaterialsConfig hle_d3d_materials;
/* --damp-streets, --damp-streets-strength (src/damp.h; off by default): in dry night frames the wet
 * ground's pass runs in its damp mode (asphalt and tar from the level's material map, built for it
 * alone too), without rain HD. */
extern DampConfig hle_d3d_damp;
/* --neon-reflections, --neon-reflections-strength (src/neon_refl.h; off by default): the glowing signs
 * of --neon-glow are mirrored in the wet ground (with --wet-light-streaks) and the damp streets. */
extern NeonReflConfig hle_d3d_neon_refl;
/* --reflections classic|sssr, --reflections-quality (src/sssr.h; classic by default): the wet and damp
 * ground's screen-space reflections, the classic march or the ported FidelityFX SSSR. */
extern SssrConfig hle_d3d_sssr;
/* The disc folder the material maps are read from (call once before the title runs). */
void hle_d3d_materials_disc(const char *disc_dir);
/* --char-lighting (src/char_light.h; off by default): the lamp halos' lights (as for --lamp-lights,
 * which it does not need) light the characters per pixel with their own smooth normals
 * (renderer_draw_lit); with --lamp-lights the lamp pass then leaves character pixels alone. */
extern CharLightConfig hle_d3d_char_light;
/* --char-pbr, --char-pbr-strength (src/char_pbr.h; off by default; needs --char-lighting): the lit
 * character draws are shaded physically based: albedo from the title's combiners, the baked light as
 * ambient, key / fill / rim lights from the level's shadow light plus the lamps, GGX highlights,
 * the mesh's own (skinned) vertex normals. */
extern CharPbrConfig hle_d3d_char_pbr;
/* --char-hair, --char-hair-shells, --char-hair-length (src/char_hair.h; off by default; needs
 * --char-lighting and turns --hair on): hair shells over each GPU-skinned character's hair, strands
 * combed from the crown, Marschner R / TRT lobes and a Kajiya-Kay diffuse in the lit hair draws. */
extern CharHairConfig hle_d3d_char_hair;
/* --hair, --hair-strength (src/hair.h; off by default; needs --char-lighting): each skin's hair
 * texels (from the draw's own bind-pose mesh and colours) are shaded as hair in the lit character
 * draws: strand-aligned highlights of the lamp lights, darker lower layers. */
extern HairConfig hle_d3d_hair;
/* --hat-fix, --hat-subdiv (src/hats.h; both on by default): the hats on the
 * characters' heads stop receiving the title's coarse character shadow (no lit and shadowed
 * blocks), get smoothed normals and, with --char-lighting, are lit per pixel like the characters;
 * --hat-subdiv also rounds their meshes (PN triangles). */
extern HatConfig hle_d3d_hats;
/* --skin, --skin-strength (src/hair.h; off by default; needs --char-lighting): each skin's skin
 * texels (the same meshes and colours as the hair's) are shaded as skin in the lit character draws:
 * light through thin parts and rims against the light, a red terminator, a sweat sheen, deeper
 * creases. */
extern SkinConfig hle_d3d_skin;
/* --eyes, --eyes-strength, --cloth, --cloth-strength (src/hair.h; off by default; need
 * --char-lighting): each skin's eyes get a wet glint of the lamp lights over an eyeball and darker
 * lid edges; its clothes are shaded as leather, denim or cotton. */
extern EyesConfig hle_d3d_eyes;
extern ClothConfig hle_d3d_cloth;
/* --world-lighting, --world-lighting-strength (src/world_light.h; off by default): the lamp halos'
 * lights (as for --lamp-lights, which it does not need) light the world and prop draws per pixel
 * with their own normals (renderer_draw_world_lit); with --lamp-lights the lamp pass then lights
 * only the characters (or is skipped when --char-lighting lights them). */
extern WorldLightConfig hle_d3d_world_light;
/* --fire-light, --fire-light-strength (src/fire_light.h; off by default): the flame draws of the
 * burning barrels become flickering warm point lights (the nearest FIRE_MAX_LIGHTS) added to the
 * light list of --world-lighting, --char-lighting and --lamp-lights; without one of them it does
 * nothing. */
extern FireLightConfig hle_d3d_fire;
/* --fire-smoke, --fire-smoke-density (src/fire_smoke.h; off by default): smoke rising from the
 * burning fires (the flame draws of --fire-light, found and followed on their own), lit by their
 * flames, and a short burst of smoke where flames flare up; drawn after the opaque world, soft
 * against the scene. */
extern FireSmokeConfig hle_d3d_smoke;
/* --fresh-paint, --fresh-paint-dry (src/fresh_paint.h; off by default): a graffiti tag the player
 * sprays this session is wet and glossy (the lamps glint in it), a few drips run down from it, and
 * it dries back to the title's look over the dry time (game seconds). */
extern FreshPaintConfig hle_d3d_paint;
/* --rain-water, --wet-footprints (src/rain_water.h; off by default): with --rain-hd, streams along the
 * kerbs (in the wet ground's pass, with the puddles) and drips from the edges of awnings and ledges
 * (the level's collision map); and footprints out of the puddles (with the puddles). */
extern RainWaterConfig hle_d3d_rain_water;
/* --broken-glass (src/broken_glass.h; off by default): broken bottle glass scattered on the street
 * ground (the level's collision map: kerbs and wall feet), glinting under the lamp halos, and a fresh
 * cluster where a bottle breaks (hle_d3d_bglass_cue, fed by the bottle cues of hle_d3d_bglass_cues). */
extern BrokenGlassConfig hle_d3d_bglass;
/* The sound bank's cue indices of a bottle breaking (broken_glass.h bg_bottle_cues; at most 32). */
void hle_d3d_bglass_cues(const uint32_t *index, int n);
/* hle_audio.h hle_audio_cue_hook: a 3D cue starts at pos (the title's audio axes); a bottle cue
 * leaves fresh glass on the ground under it. Any thread. */
void hle_d3d_bglass_cue(uint32_t index, const float pos[3]);
/* --wet-chars, --fight-sweat (src/char_sheen.h; both off by default; need --char-lighting): characters
 * soak in the rain (wet, darker clothes, glistening hair and skin) and dry under cover; fighters'
 * skin gains a sweat sheen the longer they fight (needs --skin's mask for the skin texels). */
extern CharSheenConfig hle_d3d_sheen;
/* --lens-flares, --hit-impact (src/cam_fx.h; both off by default): anamorphic streaks from the strong
 * lights on screen, and a short colour split with an image jolt on strong blows (hle_hitimpact.h). */
extern CamFxConfig hle_d3d_camfx;
/* --level-lights, --level-lights-max (src/level_lights.h; off by default): the light list of
 * --lamp-lights, --char-lighting, --world-lighting and --lamp-shadows comes from the level's own
 * lights (the title's LightManager, read every frame) instead of the lamp halos, which stay the
 * fallback and the source of --light-shafts; without one of those options it does nothing. */
extern LevelLightsConfig hle_d3d_level;
/* --lamp-shadows, --lamp-shadows-strength (src/lamp_shadow.h; off by default): characters near a lit
 * lamp or fire (the lights of --lamp-lights / --fire-light, tracked for it alone too) cast a ground
 * shadow pointing away from it (renderer_lamp_shadows). */
extern LampShadowConfig hle_d3d_lamp_shadow;
/* --rt-shadows (src/rt_shadows.h; off by default): the --lamp-shadows character shadows traced with
 * ray queries in the 64-bit render helper; live: `xbctl opt rt-shadows 0|1` (A/B of one frame). */
extern RtShadowConfig hle_d3d_rt_shadows;
/* --audio-occlusion: 1 builds the level's wall map (materials.h
 * mat_wall_map_build, the one of --lamp-shadows walls / --light-walls) for the sound even when no
 * renderer option uses it. hle_d3d_audio_walls: the walls between a listener and a source in the
 * title's audio axes (y up), 0 without a map; any thread. Doors open in it only while the renderer
 * uses the map (--wall-doors). */
extern int hle_d3d_audio_occlusion;
int hle_d3d_audio_walls(const float lis[3], const float src[3]);
/* Steam Audio: the level's collision for the acoustics (src/acoustics.c), set by main.c
 * when Steam Audio runs: called on the guest thread at every level load (the disc folder, the level and
 * the load's number) and at every swap with the collision triangles the title has opened (doors). */
extern void (*hle_d3d_audio_level)(const char *disc, const char *level, uint32_t gen);
extern void (*hle_d3d_audio_doors)(uint32_t gen, const uint16_t *open, uint32_t n);
/* --world-shadows, --world-shadows-strength, --world-shadows-size, --world-shadows-range
 * (src/world_shadow.h; off by default): the frame's opaque world casts shadows along the title's
 * shadow light c90 into the world draws that receive the title's character shadow
 * (renderer_world_shadow), faded out indoors by the renderer's indoor gate. */
extern WorldShadowConfig hle_d3d_world_shadow;
/* --shadow-pcss, --shadow-pcss-size (src/shadow_pcss.h; off by default): contact-hardening edges for
 * the world shadows and the lamp shadows (RendererConfig.shadow_pcss). */
extern ShadowPcssConfig hle_d3d_shadow_pcss;
/* --gpu-skinning / --no-gpu-skinning (src/gpu_skin.h; on by default): the character vertex programs
 * the matcher knows run on the GPU (renderer_draw_skinned) instead of the CPU interpreter, with the
 * same output; other programs, and devices without it, stay on the CPU. With it,
 * --gpu-vertex-programs / --no-gpu-vertex-programs (on by default): every world and object program
 * the shader supports too (gsk_world_program_eligible; the others log once why); the CPU still computes what its own passes read of them (the
 * depth fit's positions through the program's oPos slice, the --shadow-range fit's draw). */
extern GpuSkinConfig hle_d3d_gpu_skin;
/* --contact-shadows, --contact-shadows-strength (src/ssao.h; off by default): the ground right under
 * and around characters and props darkens a little (renderer_contact). */
extern ContactConfig hle_d3d_contact;
/* --soft-particles, --soft-particles-distance (src/soft_particles.h; off by default): the title's
 * view-plane particle billboards after the opaque world fade where they meet the scene behind them
 * (renderer_soft, RENDERER_SOFT). */
extern SoftConfig hle_d3d_soft;
/* --shadow-range, --shadow-range-dist (src/shadow_range.h; off by default): character shadows fade
 * out on receivers more than the distance below the caster (RendererConfig.shadow_range). */
extern ShadowRangeConfig hle_d3d_shadow_range;
extern int hle_d3d_fullscreen;
/* --dump-textures DIR: every unique texture sampled by a draw as DIR/<hash>.png + manifest.csv;
 * --texture-pack DIR (repeatable, up to HLE_D3D_MAX_PACKS): replaces textures whose content hash
 * has a DIR/<hash>.png (src/texpack.h); with several packs the first one that has a hash wins. */
#define HLE_D3D_MAX_PACKS 8
extern const char *hle_d3d_dump_textures, *hle_d3d_texture_packs[HLE_D3D_MAX_PACKS];
extern int hle_d3d_texture_pack_count;
/* --texpack-sync: replacements and --neon-glow masks are read and decoded on the render thread
 * when first drawn (the old behaviour, for debugging) instead of on the loader threads with a
 * per-frame upload budget. --no-texpack-prefetch: the loaders read only what is drawn, not the
 * textures a level load registers. */
extern int hle_d3d_texpack_sync, hle_d3d_texpack_prefetch;
/* --level-prefetch on|off (default on): with a texture pack, the
 * replacements a level needs are read during its load (more loader threads and queue slots, several
 * prefetch reads at once) and uploaded ahead of their first draw into a cache keyed by content
 * hash that keeps textures across levels (least recently used evicted at the cap:
 * RendererConfig.texture_streaming); each level's drawn textures are listed in
 * <hdd>/cache/levels/<level>.txt and read at its next request. Needs prefetch
 * (--no-texpack-prefetch turns it off too). off: the loader as before. */
extern int hle_d3d_level_prefetch;
/* --texpack-budget MB: the texture-pack cache's maximum (0 = 1 GiB in process, 4 GiB with the 64-bit render
 * helper); lowered further when the
 * driver reports a smaller memory budget (VK_EXT_memory_budget, src/vram_budget.h). */
extern unsigned hle_d3d_texpack_budget_mb;
/* --mesh-pack DIR: replaces skinned character meshes whose content hash has a DIR/<hash>.wmesh
 * (src/meshpack.h); NULL (the default) leaves every draw as the title issues it. */
extern const char *hle_d3d_mesh_pack;
/* --mesh-pack-lod DIST|on|off (src/mesh_lod.h): a --mesh-pack replacement only for characters
 * within DIST metres of the camera (lens-scaled, with hysteresis); off: for every character. */
#include "mesh_lod.h"
extern MeshLodConfig hle_d3d_mesh_lod;
extern int hle_d3d_meshover_log;
/* --button-icons xbox|kbm|auto: the in-game button prompts as the game's own (or the first
 * texture pack's) glyphs, as key caps and mouse drawings for the current key map
 * (src/kbm_glyphs.h), or following the last used device (keyboard/mouse or controller; the two
 * atlases are cached under separate keys, so a switch costs nothing after the first use). The
 * cell rects come from the game folder (hle_d3d_glyphs_load); without them icons stay Xbox. */
enum { HLE_ICONS_XBOX, HLE_ICONS_KBM, HLE_ICONS_AUTO };
extern int hle_d3d_button_icons;
/* --pad-icons xbox|ps-black|ps-white|ps-color (also set by --button-icons ps-*): the controller
 * icons (whenever the keyboard/mouse ones are not shown) as the game's Xbox glyphs or as the
 * PlayStation-style icons of src/kbm_glyphs.h (KBM_PS_*), painted at run time into the atlas the
 * game draws (its own, the --sharp-fonts upscale or a texture pack's, at that atlas's size) with
 * the rects from the user's own global.pak: no glyph pack needed. A glyph pack made by
 * tools/glyphs/make_ps_glyphs.py already holds the icons, so it is used without this flag. */
extern int hle_d3d_pad_icons;
int hle_d3d_glyphs_load(const char *disc_dir);   /* rect count, or -1 (icons stay Xbox) */
/* --sharp-fonts (src/sharp_font.h; on by default, --no-sharp-fonts turns it off): the main
 * font/HUD atlas and the big font atlas upscaled 4x with rebuilt letter edges on a worker thread
 * the first time they are drawn (when no texture pack replaces them); the button icons and other
 * art keep their look. */
extern int hle_d3d_sharp_fonts;
/* Title render targets (default on; --no-render-targets turns it off): draws and clears into the
 * title's own render targets and depth surfaces (the shadow map) are replayed into offscreen
 * renderer surfaces, which stage textures over the same memory then sample.
 * Off: those draws are skipped and such textures sample white, as before. */
extern int hle_d3d_render_targets;
/* Frame-feedback blur (default on; --no-frame-blur turns it off):
 * a stage texture over the front buffer's memory (the title's motion-blur and blinding quads:
 * rage mode, mace and pepper spray, steam) samples the renderer's previous frame. Off: it samples
 * the guest memory, which the host never writes, as before. */
extern int hle_d3d_frame_blur;
/* --title-shadow-full: the title's character shadow darkens the light --char-lighting and
 * --world-lighting add too (RLampLights.title_shadow_full; the look before 2026-11-13). */
extern int hle_d3d_title_shadow_full;
/* --vp-threads N: vertex program worker threads (-1 auto: hle_d3d_vp_default_workers of the
 * physical cores, 0 off: every draw's vertex programs run on the recording thread). */
extern int hle_d3d_vp_threads;
extern int hle_d3d_dump_every;
extern int hle_d3d_dump_from;
/* The automatic pool size for a machine with that many physical cores. */
int hle_d3d_vp_default_workers(int physical_cores);
/* Test hooks (tests/vp_pool_test.c): one program draw of nv vertices whose v0 is a FLOAT4 stream
 * (stride bytes per vertex) through the draw path's vertex-program pool, its RVertex output in out
 * (complete after hle_d3d_vp_test_wait, as at Swap); and the program draws queued to the pool and
 * run on the recording thread since the last call (read and cleared). */
void hle_d3d_vp_test_draw(const VshProgram *prog, const uint8_t *stream, uint32_t stride, uint32_t nv, const float (*c)[4], RVertex *out);
void hle_d3d_vp_test_draw_at(const VshProgram *prog, const uint8_t *stream, uint32_t stride, uint32_t pos_offset, uint32_t nv,
                             const float (*c)[4], RVertex *out);
void hle_d3d_vp_test_wait(void);
void hle_d3d_vp_test_counts(uint32_t *queued, uint32_t *inline_draws);
/* Renderer target size for a bw x bh back buffer: N x the back buffer with --render-scale, the
 * largest rectangle of the frame's aspect inside --resolution, else the back buffer. The aspect
 * is the back buffer's, or 16:9 with --widescreen (the title then renders anamorphic frames). */
void hle_d3d_output_size(int bw, int bh, int *ow, int *oh);
extern void (*hle_d3d_on_exit)(void);  /* called once before the process exits after the frame limit or window close */
/* Asks the host main thread to exit the process as on a window close, with exit_code (any thread;
 * settings_sync.h's restart: SM_EXIT_RESTART). The first request wins. */
void hle_d3d_request_quit(int exit_code);
/* The exit code when the GPU stopped responding (renderer_device_lost: VK_ERROR_DEVICE_LOST); the
 * game closes instead of playing on behind a frozen picture. */
#define HLE_D3D_EXIT_DEVICE_LOST 3

/* Host main thread: opens the window on the first frame, presents new frames, pumps window
 * events and exits the process when the window is closed or the frame limit is reached. */
void hle_d3d_service(void);
/* Called by Swap (guest thread, D3D lock held) right after it queued a frame: wakes the thread
 * that runs hle_d3d_service so it takes the frame now, not at its next poll (kobj_service_wake). */
extern void (*hle_d3d_frame_queued)(void);

uint32_t hle_d3d_frame_count(void);
uint32_t hle_d3d_clear_color(void);      /* color of the last Clear with a target flag */
/* Frames handed to the video backend by hle_d3d_service, and Swaps dropped unpresented. */
void hle_d3d_present_stats(uint32_t *presented, uint32_t *dropped);
/* Copies the last posted frame (XRGB8888, tightly packed) into a malloc'd buffer the caller
 * frees; returns NULL before the first Swap. */
uint32_t *hle_d3d_last_frame(int *w, int *h);

/* Current output state (blend, color mask, depth write/func, cull) recorded with each draw. */
void hle_d3d_render_state(RState *out);
/* Draws recorded for the frame being drawn; *v / *nv / *ni = the last draw's vertices and its
 * index count (tests). */
uint32_t hle_d3d_recorded(const RVertex **v, uint32_t *nv, uint32_t *ni);
/* The last recorded draw of the frame being drawn (tests): its offscreen target (guest physical
 * addresses of the color and depth surfaces, 0 = none / the back buffer), the render-target
 * surface each stage samples (0 = none), the stages that sample the previous frame, its pixel shader's texture modes and shadow compare
 * function, and its viewport size. Returns 0 when the frame has no draw. */
typedef struct {
    uint32_t target_color, target_depth;
    uint32_t stage_surface[4];
    uint32_t stage_prev_frame;   /* bit per stage: samples the previous frame (hle_d3d_frame_blur) */
    uint32_t prev_mark;          /* the renderer keeps the history at this draw (renderer_prev_frame_mark) */
    uint32_t target_guest_size;  /* its color target is a guest-size surface (RENDERER_SURFACE_GUEST_SIZE: the blur chain) */
    uint32_t tex_modes, shadow_func;
    uint32_t vp_w, vp_h;
} HleD3dDrawInfo;
int hle_d3d_last_draw(HleD3dDrawInfo *d);

/* Table access for tests. */
int hle_d3d_entry_count(void);
uint32_t hle_d3d_entry_addr(int i);
int hle_d3d_entry_argbytes(int i);
const char *hle_d3d_entry_name(int i);
const uint8_t *hle_d3d_entry_sig(int i);   /* HLE_SIG_LEN bytes */

/* Guest addresses in this XBE's D3D8 library (from XbSymbolDatabase and disassembly). */
#define D3D_G_PDEVICE 0x0037d978u   /* D3D8__D3D_g_pDevice */
#define D3D_DEVICE 0x0037d980u      /* the static CDevice; +0 push-buffer put, +4 end */
#endif
