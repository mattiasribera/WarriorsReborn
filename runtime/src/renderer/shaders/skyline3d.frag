#version 450
#extension GL_GOOGLE_include_directive : require
// The 3D skyline's surfaces (--skyline-3d, renderer_skyline3d; renderer.h describes the look). Walls
// carry a window grid in world units with src/skyline3d.h's lit-window rule (sky3d_window_lit,
// mirrored here: keep both in step), roofs and plain faces the facade, beacons a slow red blink;
// everything hazes toward the horizon with distance. Alpha: the bloom light mask (lit windows and
// beacons, faded by the haze).
#include "sky_common.glsl"
layout(push_constant) uniform PC {
    mat4 clip;
    vec4 haze;     // rgb, strength at full distance
    vec4 params;   // haze distance, windows 0-1, seconds, scale across (design metres -> world units)
    uvec4 cols;    // facade XRGB, glow XRGB, scale up (float bits), 0
} pc;
layout(location = 0) in vec2 v_uv;
layout(location = 1) flat in uint v_id;
layout(location = 0) out vec4 out_color;

// src/skyline3d.h: SKY3D_CELL_U, SKY3D_CELL_V, SKY3D_WINDOW_MIN_V, the face kinds.
const float CELL_U = 3.4, CELL_V = 3.6, MIN_V = 6.0;
const uint FACE_ROOF = 4u, FACE_BEACON = 5u;

vec3 xrgb(uint c) { return vec3(float(c >> 16 & 255u), float(c >> 8 & 255u), float(c & 255u)) / 255.0; }

// sky3d_building_share and sky3d_window_lit (src/skyline3d.h), bit for bit.
float building_share(uint b) {
    float s = sky_u01(sky_hash(b * 0x9E3779B1u ^ 0x51u));
    return 0.08 + 0.5 * s * sqrt(s);
}
bool window_lit(uint b, uint face, int col, int row, float windows) {
    if (float(row) * CELL_V < MIN_V || face > 3u) return false;
    float share = building_share(b);
    if (sky_u01(sky_hash3(ivec3(int(b), row, 0x2D))) < 0.25) share *= 0.2;
    return sky_u01(sky_hash3(ivec3(int(b), int(face * 4096u) + col, row))) < share * windows;
}
// A rare lit window flickers for a few seconds (skyline.frag's rule): 0 or 1 now.
float flicker(uint wh, float t) {
    float phase = sky_u01(sky_hash(wh ^ 0x77u));
    uint slot = uint(int(floor(t / 6.0 + phase)));
    if (sky_u01(sky_hash(wh ^ slot * 2654435761u)) >= 0.02) return 1.0;
    return step(0.3, fract(sin(t * 29.0 + float(wh & 1023u)) * 43758.5453));
}

void main() {
    const uint b = v_id & 0xFFFFu, face = v_id >> 16 & 15u;
    const float t = pc.params.z, su = pc.params.w, sv = uintBitsToFloat(pc.cols.z);
    const float dist = 1.0 / max(abs(gl_FragCoord.w), 1e-6);
    const vec3 fac = xrgb(pc.cols.x), glow = xrgb(pc.cols.y);
    // Per building and face: a slightly different stone, the faces toward the centre (0) a little
    // lighter than the sides, the backs darkest; the upper floors catch some of the city's glow.
    const float tone = 0.8 + 0.45 * sky_u01(sky_hash(b * 0x27D4EB2Fu ^ 7u));
    const float side = face == 0u ? 1.0 : face == 2u ? 0.72 : face < 4u ? 0.86 : 1.0;
    const float hv = v_uv.y * sv;   // height above the ground, world units
    vec3 base = fac * tone * side + glow * (0.05 + 0.07 * clamp(hv / 150.0, 0.0, 1.0));
    vec3 col = base;
    float light = 0.0;   // light emitted (windows, beacons), 0-1
    // Derivatives in uniform control flow.
    const vec2 cell = vec2(v_uv.x * su / CELL_U, hv / CELL_V);
    const vec2 fw = max(fwidth(cell), vec2(1e-5));
    if (face < 4u) {
        const ivec2 ci = ivec2(floor(cell));
        const vec2 f = fract(cell);
        // the window: an anti-aliased rectangle inside its cell
        const vec2 lo = vec2(0.22, 0.3), hi = vec2(0.78, 0.8);
        const vec2 in2 = clamp((f - lo) / fw + 0.5, 0.0, 1.0) * clamp((hi - f) / fw + 0.5, 0.0, 1.0);
        const float win = in2.x * in2.y * step(MIN_V, float(ci.y) * CELL_V);
        const uint wh = sky_hash3(ivec3(int(b), int(face * 4096u) + ci.x, ci.y));
        const float lit = window_lit(b, face, ci.x, ci.y, pc.params.y) ? flicker(wh, t) : 0.0;
        const float w = sky_u01(sky_hash(wh ^ 0x3Bu));
        vec3 warm = w < 0.12 ? vec3(0.72, 0.84, 1.0) : mix(vec3(1.0, 0.72, 0.38), vec3(1.0, 0.9, 0.68), w);
        warm *= 0.5 + 0.45 * sky_u01(sky_hash(wh ^ 0x5Du));
        const vec3 glass = fac * 0.55 + glow * 0.06;
        const vec3 sharp = mix(base, lit > 0.0 ? warm : glass, win);
        // Cells under about two pixels: their average instead (no shimmer). Lit share including the
        // dark floors (0.75 + 0.25 x 0.2 of a building's share), window area 0.28 of a cell.
        const float avg_lit = building_share(b) * 0.8 * pc.params.y * step(MIN_V, hv);
        const vec3 avg = mix(base, mix(glass, vec3(1.0, 0.8, 0.5) * 0.7, avg_lit), 0.28 * step(MIN_V, hv));
        const float detail = 1.0 - smoothstep(0.3, 0.6, max(fw.x, fw.y));
        col = mix(avg, sharp, detail);
        light = mix(0.28 * avg_lit, lit * win, detail);
    } else if (face == FACE_ROOF) {
        col = base * 1.12 + glow * 0.04;
    } else if (face == FACE_BEACON) {
        const float blink = exp(-8.0 * fract(t / 1.7 + sky_u01(sky_hash(b ^ 0xB3u))));
        col = vec3(1.0, 0.1, 0.06) * (0.2 + 0.8 * blink);
        light = blink;
    }
    // Haze by distance; emitted light reaches a little further through it.
    const float hz = pc.haze.w * (1.0 - exp(-dist / pc.params.x));
    col = mix(col, pc.haze.rgb, hz * (1.0 - 0.35 * light));
    out_color = vec4(col, clamp(0.6 * light * (1.0 - hz), 0.0, 1.0));
}
