/* --motion-blur: per-pixel motion blur of the 3D scene along each pixel's
 * own motion between the last frame and this one.
 *
 * The renderer (renderer_motion_blur, shaders/mblur.frag) reads the motion the TAA and frame
 * generation paths already build: a pixel's depth gives its view distance and the reprojection map
 * (taa_reprojection: this frame's clip position to the last frame's) its camera motion; with --taa a
 * skinned character's own motion comes from the TAA velocity target. The frame is gathered
 * MOTION_BLUR_TAPS times along the motion, centred on the pixel. It runs at the filmic anchor, before
 * the filmic look and after the 3D scene, so the HUD, text and cutscene bars are never blurred, and
 * a frame without motion is exactly the frame without it. Keep motion_blur_length and
 * motion_blur_tap_weight in step with shaders/mblur.frag. */
#ifndef MOTION_BLUR_H
#define MOTION_BLUR_H

#define MOTION_BLUR_STRENGTH_DEFAULT 1.0f
#define MOTION_BLUR_STRENGTH_MIN 0.1f
#define MOTION_BLUR_STRENGTH_MAX 2.0f
typedef struct {
    int on;           /* --motion-blur / --no-motion-blur */
    float strength;   /* --motion-blur=F, --motion-blur-strength F: 0.1-2, the shutter (1: half a frame's motion) */
} MotionBlurConfig;
#define MOTION_BLUR_DEFAULTS {0, MOTION_BLUR_STRENGTH_DEFAULT}

/* Parses one option (val: the next argument or NULL): --motion-blur, --motion-blur=F,
 * --no-motion-blur, --motion-blur-strength F. Returns the arguments consumed (1 or 2), 0 when opt is
 * not a motion blur option, -1 for a missing or out-of-range value (c unchanged). */
int motion_blur_arg(MotionBlurConfig *c, const char *opt, const char *val);

/* Gathers per pixel (the centre and this many taps along the blur). */
#define MOTION_BLUR_TAPS 8
/* The share of a frame's motion the shutter stays open for at strength 1 (a 180 degree shutter). */
#define MOTION_BLUR_SHUTTER 0.5f
/* A blur shorter than this (pixels) is none: the frame's pixel as is (a still scene is untouched). */
#define MOTION_BLUR_MIN_PX 0.5f
/* The longest blur, as a share of the frame's height (3%: about 32 pixels at 1080p). */
#define MOTION_BLUR_MAX_FRAC 0.03f
/* The blur of a pixel whose surface moved by (mx, my) pixels since the last frame, in a frame
 * `height` pixels high: the motion times MOTION_BLUR_SHUTTER x strength, none under
 * MOTION_BLUR_MIN_PX and at most MOTION_BLUR_MAX_FRAC x height long (the direction kept). Writes the
 * blur vector (the gather runs from -v / 2 to +v / 2) and returns its length (0: no blur, out 0). */
float motion_blur_length(float mx, float my, float strength, float height, float out[2]);

/* The weight of a tap for a centre pixel at view distance zc (the pixel's blur reaches the tap's
 * place, `dist` pixels from it): a tap nearer than the centre counts only as far as its own blur
 * (vlen, pixels: it reaches vlen / 2 each way) reaches the centre (a still near object does not smear
 * over a moving far one: vlen / 2 / dist, at most 1); a tap farther counts less the farther behind the centre it is (a moving near
 * object does not pull in a still background: 1 within MOTION_BLUR_DEPTH_NEAR of zc, fading to 0 over
 * MOTION_BLUR_DEPTH_FADE of zc plus MOTION_BLUR_DEPTH_BIAS view units). A tap at the centre's own
 * distance weighs 1. */
#define MOTION_BLUR_DEPTH_NEAR 0.05f
#define MOTION_BLUR_DEPTH_FADE 0.15f
#define MOTION_BLUR_DEPTH_BIAS 0.5f
float motion_blur_tap_weight(float zc, float zt, float vlen, float dist);
#endif
