#version 450
// Lens flares (--lens-flares, src/cam_fx.h): the streaks' source at 1/4 x 1/8 of the target's size.
// Four bilinear taps (one source texel off the centre in X, two in Y) average the 4x8 source block
// under each texel (the vertical half of it with every other row);
// each keeps only the strong lights: a soft threshold on the brightest channel (from 0.78 to 1 of the
// 8-bit scene: lamp halos' cores, neon tubes, fire), weighted 0.6; with the bloom light mask valid
// this frame (a bloom split ran, mask_role: additive lights 1, everything else 0, the lamps' halo
// sprites included: they are drawn after the split) from 0.5 unmasked to 1 for the additive lights.
layout(set = 0, binding = 0) uniform sampler2D src;
layout(push_constant) uniform PC {
    vec4 a;   // source texel size (uv), 1 / destination size
    vec4 b;   // light mask valid, 0, 0, 0
} pc;
layout(location = 0) out vec4 o;

vec3 bright(vec4 c) {
    float br = max(c.r, max(c.g, c.b));
    float w = smoothstep(0.78, 1.0, br) * (pc.b.x > 0.5 ? 0.5 + 0.5 * clamp(c.a, 0.0, 1.0) : 0.6);
    return c.rgb * w;
}

void main() {
    vec2 uv = gl_FragCoord.xy * pc.a.zw;
    vec2 t = pc.a.xy * vec2(1.0, 2.0);
    vec3 s = bright(texture(src, uv + vec2(-t.x, -t.y))) + bright(texture(src, uv + vec2(t.x, -t.y))) +
             bright(texture(src, uv + vec2(-t.x, t.y))) + bright(texture(src, uv + vec2(t.x, t.y)));
    o = vec4(s * 0.25, 1.0);
}
