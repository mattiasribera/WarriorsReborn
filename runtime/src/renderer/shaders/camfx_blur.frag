#version 450
// Lens flares (--lens-flares): one pass of the horizontal smear. Seven bilinear taps at -3..3 x
// stride texels along X, weighted 0.55^|k| and divided by 1 + 2 x 0.55 (not by their sum, 3.03: each
// pass keeps 1.44 times the energy, so a light's streak stays visible far from it); the passes run at strides 1, 4, 16 and 64,
// so together they reach every offset up to 255 quarter-size texels (about half a 1080p screen's
// width each side) with a falloff that is steep near the light and long and faint far from it.
layout(set = 0, binding = 0) uniform sampler2D src;
layout(push_constant) uniform PC {
    vec4 a;   // source texel size (uv), 1 / destination size
    vec4 b;   // stride (texels), 0, 0, 0
} pc;
layout(location = 0) out vec4 o;

void main() {
    vec2 uv = gl_FragCoord.xy * pc.a.zw;
    float dx = pc.a.x * pc.b.x;
    const float w[4] = float[4](1.0, 0.55, 0.3025, 0.166375);
    vec3 s = texture(src, uv).rgb * w[0];
    for (int k = 1; k < 4; k++) {
        s += (texture(src, uv + vec2(dx * float(k), 0.0)).rgb + texture(src, uv - vec2(dx * float(k), 0.0)).rgb) * w[k];
    }
    o = vec4(s / 2.1, 1.0);
}
