#version 450
// Camera effects at the scene's end (src/cam_fx.h, renderer.h renderer_camfx): one full-target pass
// over a copy of the resolved scene (alpha: the bloom light mask, kept).
// - hit impact jolt: the image offset by shake (uv) and zoomed in by zoom about the centre, so the
//   offset never pulls in the clamped edge;
// - hit impact colour split: red sampled ca x (uv - centre) x 2 further out, blue as far in (radial
//   chromatic aberration: nothing at the centre, ca at the edges); no brightness change;
// - lens flares: the streak image (bilinear, 1/4 x 1/8 of the size), desaturated toward a cool blue
//   and screened on (scene + streak x (1 - scene)) times its strength.
// All zero gives the scene back exactly (every tap at a texel centre).
layout(set = 0, binding = 0) uniform sampler2D scene;
layout(set = 0, binding = 1) uniform sampler2D streak;
layout(push_constant) uniform PC {
    vec4 a;   // 1 / target size (2), ca, streak strength
    vec4 b;   // shake (uv, 2), zoom, 0
} pc;
layout(location = 0) out vec4 o;

const float STREAK_GAIN = 10.0;   // the smear spreads a light over hundreds of texels: back to a visible line

void main() {
    vec2 uv = gl_FragCoord.xy * pc.a.xy;
    vec2 suv = 0.5 + (uv - 0.5) * (1.0 - pc.b.z) + pc.b.xy;
    vec4 s = texture(scene, suv);
    vec3 c = s.rgb;
    if (pc.a.z > 0.0) {
        vec2 d = (suv - 0.5) * 2.0 * pc.a.z;
        c.r = texture(scene, suv + d).r;
        c.b = texture(scene, suv - d).b;
    }
    if (pc.a.w > 0.0) {
        vec3 st = texture(streak, suv).rgb;
        float l = dot(st, vec3(0.2126, 0.7152, 0.0722));
        vec3 tint = mix(vec3(l), st, 0.35) * vec3(0.55, 0.78, 1.0);
        vec3 h = clamp(tint * (STREAK_GAIN * pc.a.w), 0.0, 1.0);
        c = 1.0 - (1.0 - c) * (1.0 - h);
    }
    o = vec4(c, s.a);
}
