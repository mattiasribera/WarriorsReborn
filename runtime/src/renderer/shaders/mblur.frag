#version 450
// --motion-blur (renderer_motion_blur): the scene gathered along each pixel's
// own motion since the last frame. The motion is frame generation's (fg_mv.comp): a pixel's depth gives
// its view distance (NDC depth = a - b / w; at the far end a direction), the reprojection map (taa_reprojection:
// this frame's clip position to the last one's) takes its clip position to the previous frame's; with
// --taa a skinned character's pixel (the velocity target holds its surface at the same distance) uses its
// own previous position instead. The blur is motion_blur_length's (a shutter of half the motion times the
// strength, none under half a pixel, at most 3% of the height); the taps are motion_blur_tap_weight's: a
// nearer tap counts as far as its own blur reaches the pixel, a farther one fades with its distance
// behind it. No blur is the scene's own pixel (texelFetch), so a still scene is byte for byte the frame
// without the pass. Keep the constants in step with src/motion_blur.h.
#ifdef MSAA
layout(set = 0, binding = 0) uniform sampler2DMS depth_tex;
#else
layout(set = 0, binding = 0) uniform sampler2D depth_tex;
#endif
layout(set = 0, binding = 1) uniform sampler2D src_tex;   // the scene (texelFetch only)
layout(set = 0, binding = 2) uniform sampler2D vel_tex;   // --taa's velocity target (RGBA32F, nearest), read with proj.w
layout(location = 0) out vec4 o;
layout(push_constant) uniform Push {
    vec4 rx, ry, rw;   // the reprojection map's rows (previous clip x, y, w)
    vec4 proj;         // depth a, depth b, valid (1), velocity target live (1)
    vec4 size;         // target width, height, strength, 0
    vec4 vp;           // the 3D viewport in target pixels: x, y, width, height
    vec4 vel;          // velocity texels per target pixel (x, y), the frame's jitter (velocity texels)
} pc;

const int TAPS = 8;
const float SHUTTER = 0.5, MIN_PX = 0.5, MAX_FRAC = 0.03;
const float DEPTH_NEAR = 0.05, DEPTH_FADE = 0.15, DEPTH_BIAS = 0.5;
const float SKY_DIST = 60000.0;

// The surface at pixel centre c: its motion (the offset to where it was, target pixels) and view distance.
// wide: the velocity texel's 3 x 3 neighbourhood too (the centre pixel; the taps read their own texel).
vec3 motion_at(vec2 c, bool wide) {
    vec2 lo = pc.vp.xy + 0.5, hi = pc.vp.xy + pc.vp.zw - 0.5;
    c = clamp(c, lo, hi);
    float d = texelFetch(depth_tex, ivec2(c), 0).r;
    vec2 ndc = (c - pc.vp.xy) / pc.vp.zw * 2.0 - 1.0;
    ndc.y = -ndc.y;
    float a = pc.proj.x, b = pc.proj.y, w = SKY_DIST;
    vec4 v = vec4(ndc, 1.0, 0.0);
    bool near = d < 1.0 && a - d > 0.0 && b > 0.0;
    if (near) {
        w = min(b / (a - d), SKY_DIST);
        v = vec4(ndc * w, w, 1.0);
    }
    vec3 q = vec3(dot(pc.rx, v), dot(pc.ry, v), dot(pc.rw, v));
    vec2 tap = vec2(0.0);
    if (pc.proj.w > 0.5 && near) {
        ivec2 vc = ivec2(floor(c * pc.vel.xy + pc.vel.zw)), vlast = max(ivec2(pc.vel.xy * pc.size.xy + 0.5) - 1, ivec2(0));
        float best = 0.03 * w + 0.01;
        const ivec2 offs[9] = ivec2[9](ivec2(0, 0), ivec2(-1, -1), ivec2(0, -1), ivec2(1, -1), ivec2(-1, 0), ivec2(1, 0), ivec2(-1, 1),
                                       ivec2(0, 1), ivec2(1, 1));
        for (int k = 0; k < (wide ? 9 : 1) && best >= 0.0; k++) {
            ivec2 tc = clamp(vc + offs[k], ivec2(0), vlast);
            vec4 ve = texelFetch(vel_tex, tc, 0);
            float e = abs(ve.w - w);
            if (ve.z > 0.0 && ve.w > 0.0 && e < best) {
                best = k == 0 ? -1.0 : e;   // the centre's own texel wins when it is the surface
                q = vec3(ve.xy * ve.z, ve.z);
                tap = (vec2(tc) + 0.5 - pc.vel.zw) / pc.vel.xy - c;   // the texel's unjittered place (as fg_mv.comp)
            }
        }
    }
    if (!(q.z > 0.0)) return vec3(0.0, 0.0, w);   // behind the previous camera: no motion
    vec2 prev = vec2(q.x / q.z, -q.y / q.z);
    vec2 px = (prev + 1.0) * 0.5 * pc.vp.zw + pc.vp.xy - tap;
    return vec3(px - c, w);
}

// motion_blur_length: the blur vector (the gather runs from -v / 2 to +v / 2); zero under MIN_PX.
vec2 blur_of(vec2 m) {
    vec2 v = m * (SHUTTER * pc.size.z);
    float len = length(v);
    if (!(len >= MIN_PX)) return vec2(0.0);   // NaN fails too
    float cap = MAX_FRAC * pc.size.y;
    return len > cap ? v * (cap / len) : v;
}

// motion_blur_tap_weight
float tap_weight(float zc, float zt, float vlen, float dist) {
    if (zt < zc * (1.0 - DEPTH_NEAR)) return clamp(0.5 * vlen / max(dist, 0.5), 0.0, 1.0);
    if (zt <= zc * (1.0 + DEPTH_NEAR)) return 1.0;
    return clamp(1.0 - (zt - zc * (1.0 + DEPTH_NEAR)) / (DEPTH_FADE * zc + DEPTH_BIAS), 0.0, 1.0);
}

void main() {
    ivec2 ip = ivec2(gl_FragCoord.xy);
    vec4 base = texelFetch(src_tex, ip, 0);
    vec2 c = gl_FragCoord.xy;
    if (pc.proj.z < 0.5 || any(lessThan(c, pc.vp.xy)) || any(greaterThanEqual(c, pc.vp.xy + pc.vp.zw))) {
        o = base;   // no camera, or outside the 3D viewport (the bars, the menus): as it is
        return;
    }
    vec3 mc = motion_at(c, true);
    vec2 v = blur_of(mc.xy);
    float len = length(v);
    if (len == 0.0) {
        o = base;
        return;
    }
    // Interleaved gradient noise moves the taps by up to half a step: no banding in a long blur.
    float jit = fract(52.9829189 * fract(dot(c, vec2(0.06711056, 0.00583715)))) - 0.5;
    vec4 sum = base;
    float wsum = 1.0;
    for (int i = 0; i < TAPS; i++) {
        float t = (float(i) + 0.5 + 0.5 * jit) / float(TAPS) - 0.5;
        vec2 p = c + v * t;
        vec3 mt = motion_at(p, false);
        float w = tap_weight(mc.z, mt.z, length(blur_of(mt.xy)), abs(t) * len);
        // The colour of the texel the depth and the motion were read at (a filtered tap would mix a
        // far surface's colour in at a silhouette).
        vec2 pc_ = clamp(p, pc.vp.xy + 0.5, pc.vp.xy + pc.vp.zw - 0.5);
        sum += texelFetch(src_tex, ivec2(pc_), 0) * w;
        wsum += w;
    }
    o = sum / wsum;
}
