/* The Home page's "window onto Coney Island at night": the pure part (no SDL, no ImGui) of the
 * scene gui.cpp draws. The Wonder Wheel turns with the game's menu scene (wonderwheel_100.scn,
 * coney.h), its neon rings switch with the scene's events and the rim carts' bulbs follow their
 * nodes; the wheel and the rings are rasterized once from their meshes and textures into images
 * that the page then draws as rotated quads. Plus the time curves of the page's small motions
 * (sodium lamp flicker, train window-light sweep, paint drips, rain).
 *
 * Screen space here is the front orthographic view of the wheel in wheel-radius units, centred on
 * the hub, x right and y DOWN (the page's): a prop's local (x, z) maps to (x / R, -z / R) and a scene
 * position relative to the hub to (-dy / R, -dz / R). Angles are degrees, counter-clockwise on
 * screen positive. */
#ifndef LAUNCHER_HOME_SCENE_H
#define LAUNCHER_HOME_SCENE_H
#include "coney.h"

namespace launcher {

/* d wrapped into (-180, 180]. */
float wrap_deg(float d);

/* A scene node's in-plane rotation: the angle of its local +Z axis in the front view, measured
 * from screen up, counter-clockwise positive (scratchpad scn/build.py roll_deg), from its
 * quaternion (x, y, z, w). */
float scene_roll_deg(const float quat[4]);

/* The scene loops every frame_count frames at its fps; the clock at t seconds: the frame inside
 * the current loop and how many loops have passed. */
void scene_clock(const Scene &scene, double t, float &frame, int &loop);

/* How far the wheel turns over one loop of the scene (45 degrees for the game's). */
float wheel_loop_deg(const Scene &scene);

/* The wheel's turn at t seconds since the scene started: roll(frame) - roll(0) of the wheel node
 * (the mesh at rest is already in the scene's start pose) plus one loop's turn per loop passed, so
 * it keeps turning instead of snapping back. Draw the wheel and its neons rotated by this. */
float wheel_turn_deg(const Scene &scene, double t);

/* Whether a neon is lit at a frame: codes 25 switch it on and 24 off (assumed); before the first
 * event it is the opposite of that event; a neon without events stays lit. */
bool neon_on(const SceneNode &node, float frame);

/* The four corner bulbs of rim cart k (scene slot CONEY_SLOT_RIM_CART + k) at t seconds, as x, y
 * pairs in screen space (see above): the cart's position and roll from the scene, turned with the
 * loops already passed like the wheel. False when the scene has no such node. */
constexpr int CART_BULBS = 4;
bool cart_bulbs(const Scene &scene, int k, double t, float out[CART_BULBS * 2]);

/* Vertex i of a prop in screen space: (x / R, -z / R). */
void prop_screen(const PropMesh &mesh, size_t i, float &x, float &y);

/* The prop's triangles rasterized into a size x size image covering screen space [-extent,
 * extent] on both axes (supersampled 2x), each pixel textured from tex (bilinear, uv wrapping).
 * Over: the texels composited by their alpha (a straight-alpha image to draw blended). Additive:
 * the texels' colour times alpha summed, alpha 255 (an image to draw additively, black adds
 * nothing). */
enum class Raster { Over, Additive };
Image raster_prop(const PropMesh &mesh, const Image &tex, int size, float extent, Raster mode);

/* An additive image with a soft glow: the image plus gain times its Gaussian blur of sigma
 * pixels (blur_darken of titleimage.h), clamped. */
Image add_glow(const Image &in, float sigma, float gain);

/* Everything the Home scene needs from the game, made off the UI thread (home_bake). */
struct HomeBaked {
    bool ok = false;
    std::string err;
    Image wheel, neon[4], sign; /* wheel: straight alpha; neon (slot order a..d) and sign: additive */
    Scene scene;
};
/* The image size and the screen-space half extent the wheel and neon images cover. */
constexpr int HOME_ART_SIZE = 512;
constexpr float HOME_ART_EXTENT = 1.08f;
HomeBaked home_bake(const ConeyArt &art);

/* The sodium street lamp's brightness (0..1) at t seconds: steady, with a stutter twice every
 * 11 s (the prototype's flicker keyframes). */
float lamp_flicker(double t);

/* The train passing behind the sidebar every 16 s: the window-light stripes' horizontal offset in
 * pixels and their opacity (0 between trains). */
void train_sweep(double t, float &offset, float &opacity);
/* The light stripes repeat every TRAIN_PERIOD pixels, lit from TRAIN_LIT0 to TRAIN_LIT1. */
constexpr float TRAIN_PERIOD = 96, TRAIN_LIT0 = 26, TRAIN_LIT1 = 70;

/* A paint drip under PLAY: its length as a fraction of its full length (0.25..1, a 7 s cycle that
 * grows with ease-in, then holds) at t seconds, for a drip whose cycle starts delay seconds
 * early. */
float drip_scale(double t, double delay);

/* Rain drop i of RAIN_DROPS at t seconds in a w x h box: the top end (x, y) of its streak and its
 * length; drops fall to the lower left and wrap around. Deterministic in i and t. */
constexpr int RAIN_DROPS = 90;
void rain_drop(int i, double t, float w, float h, float &x, float &y, float &len);

} // namespace launcher
#endif
