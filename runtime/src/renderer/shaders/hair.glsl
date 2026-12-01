// --hair (renderer_set_hair; geom.frag built with -DCHAR_LIT -DHAIR, and -DRELIEF for a draw with
// relief maps too): the skin's hair mask (src/hair.h) in set 2, binding 2, sampled at the stage-0
// (skin) coordinates: R weight, G height along the hair (0 the lowest, 1 the crown), B / A the
// strand direction in texel space (0.5 + 0.5 (du, dv)). lit.hair: world up in view space,
// strength.
//
// Kajiya-Kay ("Rendering fur with three dimensional textures", 1989) with Scheuermann's two
// shifted lobes ("Hair rendering and shading", GDC 2004): the strands run along T, the surface's
// world-down direction (world up projected on the tangent plane; the painted hair falls down the
// head), and a light of half vector H lights them as sin(T, H)^e. The primary lobe (tight, the
// light's colour) uses T tilted towards the tips, the secondary (wider, tinted by the hair, broken
// into glints) T tilted towards the roots, both jittered by the strand detail: the skin's own
// luminance across the strand direction (its painted strands), plus a little noise of one or two
// strands per texel that fades out once a strand would be under a pixel. The lower layers (the
// height) and the gaps between strands are darker. Everything scales with the weight and strength;
// a texel of weight 0 is drawn exactly as without hair.
layout(set = 2, binding = 2) uniform sampler2D hair_map;
const float HAIR_PRIMARY = 0.45;     // the primary lobe's peak (x the light's colour and falloff)
const float HAIR_SECONDARY = 0.55;   // the secondary one's (x the hair's tint)
const float HAIR_E1 = 80.0, HAIR_E2 = 20.0;
const float HAIR_SHIFT1 = -0.10, HAIR_SHIFT2 = 0.16, HAIR_JITTER = 0.12;
const float HAIR_SKY = 0.60;         // the sheen of the draw's own (baked) light from above
const float HAIR_LOW = 0.70;         // the lowest hair's brightness (the crown 1)
const float HAIR_GAP = 0.30;         // darkening in the gaps between strands
float h_w = 0.0;                     // weight x strength; 0: not hair
float h_h = 1.0;                     // height along the hair
float h_s = 0.0;                     // strand detail, -1 (a gap) .. 1 (a strand)
float h_glint = 1.0;                 // the secondary lobe's break-up
vec3 h_tint = vec3(0.0);             // the hair's hue (its texel's colour, brightest channel 1)
vec3 h_t1, h_t2, h_v;                // shifted strand directions, view direction (hair_frame)
float h_tw = 0.0;                    // the strand direction's reliability (0 at the crown)
vec3 h_spec = vec3(0.0);             // the lights' highlights (char_light)

// --char-hair (renderer_set_hair_shell, draw.shell: t, strands per texel, flags, lod; all 0 without
// it): bit 0 of the flags turns on the strand shading below, bit 1 marks a draw with shells over it,
// bit 3 (8) the shading-only mode of --char-hair-shells 0 (h_def below).
// Strand tangent: the mask's flow (texel space, root to tip) carried into view space through the
// texture mapping (the cotangent frame of the screen derivatives), so it follows the combing from the
// crown everywhere, the crown included. Lobes (Marschner et al. 2003, in the form of Karis 2016,
// "Physically based hair shading in Unreal"): R, the white reflection off the cuticle, shifted
// towards the root (HAIR_ALPHA_R) and narrow; TRT, the light that went through the strand and back,
// shifted towards the tip, wider and tinted by the hair's own colour twice (absorbed twice), with a
// glint. Diffuse: Kajiya-Kay's (light across a cylinder, wrapped), so a key light from above lights
// the crown no more than the side: the hair keeps its albedo dark and rich. Shells (t > 0): a
// fragment keeps the strands that reach its layer: fine strands across the flow grouped in soft clumps,
// each reaching 82-100 % of the hair's length there and tapering only near its tip (hair_setup); the
// rest is discarded with a dither on the edges (TAA resolves it into soft strands). The scalp under shells and the inner layers are
// darker (self-shadowing towards the roots).
const float HAIR_ALPHA_R = -0.10, HAIR_ALPHA_TRT = 0.15;   // longitudinal shifts (radians, + towards the tip)
const float HAIR_BETA_R = 0.14, HAIR_BETA_TRT = 0.28;      // longitudinal widths
const float HAIR_F0 = 0.046;                                // the cuticle's Fresnel (eta 1.55)
const float HAIR_R_GAIN = 2.5, HAIR_TRT_GAIN = 0.9;
const float HAIR_ROOT = 0.88;                                // the scalp's brightness under shells
bool h_ch = false;                   // the strand shading
// Flag 8 (--char-hair-shells 0: no shells, the painted hair kept): the strand shading tuned for the
// title's own painted hair, for definition, not a new look: the painting keeps its colour, brightness
// and strands (no flattening, no darker roots or lower layers, the --char-pbr lights' own diffuse),
// and gets one crisp, near-white R highlight along the painted flow, broken finely by the painted
// strands (no shift per strand: no bands), with a weaker, less saturated TRT (no gold blotches).
bool h_def = false;
const float HAIR_DEF_BETA_R = 0.10;     // the R lobe's width (crisper than HAIR_BETA_R)
const float HAIR_DEF_R_GAIN = 8.0;      // its gain: a peak near --hair's primary lobe (the cuticle's Fresnel is small)
const float HAIR_DEF_TRT_GAIN = 0.8;
const float HAIR_DEF_GAP = 0.08;        // the painted gaps between strands: a touch darker
const float HAIR_DEF_SKY = 0.8;         // the scene's light from above (x HAIR_SKY): a sheen along the flow
bool h_kill = false;                 // a shell fragment between strands: discarded in main
float h_layer = 0.0;                 // a shell's layer t (0: the draw's own surface)
vec3 h_tan = vec3(0.0);              // the strand tangent from the flow (view space; 0: unknown)
vec3 h_c0 = vec3(0.0);               // the texel's colour
float h_flat = 1.0;                  // the painted strands' brightness pulled towards their surroundings'
const float HAIR_FLAT_SHELL = 0.65, HAIR_FLAT_BASE = 0.3;   // how much (shells repeat the painting at every layer)
// The shells' dither: white noise of the pixel and of the sub-pixel view position, so TAA's jitter
// (and photo mode's samples) draw another pattern each frame and resolve it into soft coverage.
float hair_dither() {
    return fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233)) + dot(v_view, vec3(1731.13, 3917.37, 2711.71))) * 43758.5453);
}

float hair_hash(float x) { return fract(sin(x * 12.9898) * 43758.5453); }
float hair_noise(float x) {
    float i = floor(x), f = fract(x);
    return mix(hair_hash(i), hair_hash(i + 1.0), f * f * (3.0 - 2.0 * f)) * 2.0 - 1.0;
}
float hair_luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }

// At the top of main (uniform control flow: derivatives first; the taps only on hair texels).
void hair_setup() {
    vec2 uv = v_t0.xy;
    vec2 gx = dFdx(uv), gy = dFdy(uv);
    vec3 dpx = dFdx(v_view), dpy = dFdy(v_view);   // --char-hair's cotangent frame (uniform control flow)
    uint chf = uint(draw.shell.z + 0.5);
    h_ch = (chf & 1u) != 0u;
    h_def = h_ch && (chf & 8u) != 0u && draw.shell.x <= 0.0;
    h_layer = draw.shell.x;
    vec4 m = textureGrad(hair_map, uv, gx, gy);
    // flag 4: the hair map is a texture pack's `_h` (src/normal_maps.h): RG the flow root to tip (+u
    // right, +v up the image), B the hair's length (1 = the character's longest = the outer shell), A
    // a strand id; read as the mask (weight from the length, flow down the image)
    bool hmap = (chf & 4u) != 0u;
    float hlen = 1.0, hsid = 0.0;
    if (hmap) {
        hlen = m.b;
        hsid = m.a;
        vec2 f = m.rg * 2.0 - 1.0;
        m = vec4(smoothstep(0.0, 0.05, m.b), 1.0, f.x * 0.5 + 0.5, -f.y * 0.5 + 0.5);
    }
    h_w = m.r * lit.hair.w;
    h_kill = h_layer > 0.0 && (hmap ? hlen < 0.02 : m.r < 0.3);   // a shell off the hair (and its soft border: no fuzz over the skin)
    if (h_w <= 0.0) return;
    h_h = m.g;
    vec2 ts = vec2(textureSize(tex0, 0));
    vec2 d = m.ba * 2.0 - 1.0;
    float dl = length(d);
    d = dl > 1e-3 ? d / dl : vec2(0.0, 1.0);
    vec2 a = vec2(-d.y, d.x);   // across the strands, texel space
    vec2 o = a / ts;
    vec3 c0 = textureGrad(tex0, uv, gx, gy).rgb;
    float l0 = hair_luma(c0), l1 = hair_luma(textureGrad(tex0, uv + o, gx, gy).rgb), l2 = hair_luma(textureGrad(tex0, uv - o, gx, gy).rgb);
    float hp = l0 - 0.5 * (l1 + l2);   // > 0 on a painted strand, < 0 in a gap
    float s = dot(uv * ts, a) * 2.0;    // two strands per texel
    float fw = length(vec2(dot(gx * ts, a), dot(gy * ts, a))) * 2.0;
    float fade = 1.0 - smoothstep(0.5, 1.2, fw);
    float nz = hair_noise(s) * fade;
    h_s = clamp(hp / max(l0, 0.04) * 3.0, -1.0, 1.0) * 0.7 + 0.3 * nz;
    h_glint = 0.55 + 0.45 * (fade > 0.0 ? hair_noise(s * 0.37 + 17.0) * fade : 0.0);
    h_tint = c0 / max(max(c0.r, max(c0.g, c0.b)), 0.04);
    h_c0 = c0;
    if (!h_ch) return;
    // the skin's painted strands, blurred (about three mip levels up): the shells' and scalp's colour
    // keep less of the painting's light / dark bands, which every layer would repeat
    float lb = hair_luma(textureGrad(tex0, uv, gx * 8.0, gy * 8.0).rgb);
    h_flat = h_def ? 1.0 : mix(1.0, clamp(lb / max(l0, 0.02), 0.5, 2.0), h_layer > 0.0 ? HAIR_FLAT_SHELL : HAIR_FLAT_BASE);
    // the flow in view space: dP/du, dP/dv of the cotangent frame, a texel step along d
    vec3 nn = normalize(v_nrm);
    vec3 p2 = cross(dpy, nn), p1 = cross(nn, dpx);
    vec3 tu = p2 * gx.x + p1 * gy.x, tv = p2 * gx.y + p1 * gy.y;
    vec3 t3 = tu * (d.x / ts.x) + tv * (d.y / ts.y);
    float tl = length(t3);
    h_tan = tl > 1e-12 ? t3 / tl : vec3(0.0);
    if (h_layer <= 0.0) return;
    // a shell: the strands that reach this layer. Fine strands (draw.shell.y x 128 across one unit of
    // the texture coordinates, gently wavy along the flow) grouped into soft clumps; every strand
    // reaches 82-100 % of the hair's length there (the `_h` map's B, or the mask's weight; its strand
    // id A, else a hash of the strand), full width up to 55 % of its reach, then tapering to its tip;
    // the last stretch before the reach fades out (the dither turns the layers' steps into a
    // gradient), so the outline stays smooth and only the tips thin out.
    float k = 128.0 * max(draw.shell.y, 0.05);
    float al = dot(uv, d) * 128.0;
    float sc = dot(uv, a) * k + 1.5 * hair_noise(al * 0.08 + 5.0);
    float fws = max(length(vec2(dot(gx, a), dot(gy, a))) * k, 1e-3);   // one pixel, in strands
    float id = floor(sc), f = fract(sc) - 0.5;
    float clump = hair_hash(floor(sc / 7.0) * 3.7 + 1.3);              // clumps of about 7 strands
    float sid = hmap ? mix(hsid, clump, 0.5) : mix(hair_hash(id * 1.37 + 3.1), clump, 0.5);
    float len = hmap ? hlen : clamp((m.r - 0.3) * 1.6, 0.0, 1.0);
    float reach = len * mix(0.82, 1.0, sid);
    float u = h_layer / max(reach, 1e-4);
    float rad = 0.5 * mix(1.0, 0.3, smoothstep(0.55, 1.0, u));
    float cov = u >= 1.0 ? 0.0 : clamp((rad - abs(f)) / fws + 0.5, 0.0, 1.0) * (1.0 - smoothstep(0.8, 1.0, u));
    h_kill = cov <= hair_dither();
}
// In char_light, once per fragment: the strand directions at its shading normal n.
void hair_frame(vec3 n) {
    vec3 up = lit.hair.xyz, t = up - n * dot(n, up);
    float tl = length(t);
    h_tw = smoothstep(0.12, 0.4, tl);
    t = tl > 1e-4 ? t / tl : vec3(0.0, 1.0, 0.0);
    if (h_ch) {   // --char-hair: the flow, root to tip, on the shading normal's plane
        vec3 ft = h_tan - n * dot(n, h_tan);
        float fl = length(ft);
        if (fl > 1e-4) {
            t = ft / fl;
            h_tw = 1.0;
        }
        h_tan = t;
    }
    h_t1 = normalize(t + n * (HAIR_SHIFT1 + HAIR_JITTER * h_s));
    h_t2 = normalize(t + n * (HAIR_SHIFT2 + HAIR_JITTER * h_s));
    h_v = normalize(-v_view);
}
float hair_kk(vec3 t, vec3 h, float e) {
    float th = dot(t, h);
    return pow(sqrt(max(1.0 - th * th, 0.0)), e);
}
// --char-hair: one light's R and TRT lobes along h_tan (unit l towards the light, n . l = ndl).
float hair_m(float x, float b) { return exp(-0.5 * x * x / (b * b)) / (2.5066283 * b); }
vec3 hair_marschner(vec3 l, float ndl) {
    vec3 t = h_tan;
    float si = clamp(dot(l, t), -1.0, 1.0), so = clamp(dot(h_v, t), -1.0, 1.0);
    // longitudinal angles: asin of the sines; their half sum and half difference
    float ti = asin(si), to = asin(so), th = 0.5 * (ti + to), td = 0.5 * (to - ti);
    vec3 li = l - t * si, vo = h_v - t * so;
    float cphi = dot(li, vo) * inversesqrt(max(dot(li, li) * dot(vo, vo), 1e-8));
    float chp = sqrt(clamp(0.5 + 0.5 * cphi, 0.0, 1.0));   // cos(phi / 2)
    float fr = HAIR_F0 + (1.0 - HAIR_F0) * pow(1.0 - clamp(cos(td) * chp, 0.0, 1.0), 5.0);
    float jitter = h_def ? 0.0 : 0.3 * HAIR_JITTER * h_s;   // the strands' own tilt (small: one cohesive band)
    float r = hair_m(th - HAIR_ALPHA_R - jitter, h_def ? HAIR_DEF_BETA_R : HAIR_BETA_R) * 0.25 * chp * fr;
    float ntrt = exp(17.0 * cphi - 16.78);
    vec3 trt_tint = h_tint * h_tint * clamp(hair_luma(h_c0) * 3.0, 0.15, 1.0);
    if (h_def) {   // the painted strands break the highlight up finely; a softer, paler TRT
        float br = clamp(0.75 + 0.35 * h_s, 0.45, 1.0);
        trt_tint = mix(vec3(hair_luma(trt_tint)), trt_tint, 0.6);
        vec3 trt = hair_m(th - HAIR_ALPHA_TRT, HAIR_BETA_TRT) * ntrt * (1.0 - fr) * (1.0 - fr) * trt_tint;
        float vd = smoothstep(-0.1, 0.3, ndl);
        return vd * br * (HAIR_DEF_R_GAIN * vec3(r) + HAIR_DEF_TRT_GAIN * trt) / max(cos(td) * cos(td), 0.2);
    }
    vec3 trt = hair_m(th - HAIR_ALPHA_TRT - jitter, HAIR_BETA_TRT) * ntrt * (1.0 - fr) * (1.0 - fr) * trt_tint * mix(1.0, h_glint, 0.3);
    float vis = smoothstep(-0.25, 0.25, ndl);   // the far side of the head shadows its own strands
    return vis * (HAIR_R_GAIN * vec3(r) + HAIR_TRT_GAIN * trt) / max(cos(td) * cos(td), 0.2);
}
// --char-hair: Kajiya-Kay's diffuse (light across the strand), wrapped round the head.
float hair_kk_diffuse(vec3 l, float ndl) {
    float st = sqrt(max(1.0 - dot(l, h_tan) * dot(l, h_tan), 0.0));
    return clamp((ndl + 0.35) / 1.35, 0.0, 1.0) * mix(0.85, 1.0, st);
}
// One light's highlights (unit direction l, n . l = ndl), before its colour and falloff.
vec3 hair_lobes(vec3 l, float ndl) {
    if (h_ch) return hair_marschner(l, ndl);
    vec3 h = normalize(l + h_v);
    float vis = smoothstep(-0.15, 0.3, ndl) * h_tw;
    return vis * (HAIR_PRIMARY * hair_kk(h_t1, h, HAIR_E1) + HAIR_SECONDARY * hair_kk(h_t2, h, HAIR_E2) * h_glint * h_tint);
}
// After the lights (col: the lit colour; base: the combined colour without them): the darker lower
// layers and gaps, the highlights (soft knee and character gain as the diffuse light) and the
// sheen of the baked light from above; fog hides them as it hides the surface.
vec3 hair_apply(vec3 col, vec3 base, vec3 n) {
    if (h_w <= 0.0) return col;
    float k = min(h_w, 1.0);
    float occ = mix(HAIR_LOW, 1.0, h_h) * (1.0 - HAIR_GAP * max(-h_s, 0.0));
    if (h_ch) {
        // self-shadowing towards the roots: the inner layers, the scalp under shells
        uint chf = uint(draw.shell.z + 0.5);
        // (the strand gaps darken a little, the painted lower layers as before; depth, not darkness)
        occ = h_def ? 1.0 - HAIR_DEF_GAP * max(-h_s, 0.0) : mix(HAIR_LOW, 1.0, h_h) * (1.0 - 0.1 * max(-h_s, 0.0));
        if (h_layer > 0.0) occ *= mix(HAIR_ROOT, 1.0, h_layer);
        else if ((chf & 2u) != 0u) occ *= HAIR_ROOT;
        col *= mix(1.0, occ * h_flat, k);
        vec3 hs = h_spec / (1.0 + 0.5 * h_spec) * lit.cam.w;
        vec3 up = lit.hair.xyz;
        // the scene's light from above as one more (coloured, no grey sheen) light
        hs += (h_def ? HAIR_DEF_SKY : 0.6) * HAIR_SKY * hair_luma(base) * hair_marschner(up, dot(n, up));
        return col + hs * h_w * occ * (1.0 - clamp(v_fog, 0.0, 1.0));
    }
    col *= mix(1.0, occ, k);
    vec3 hs = h_spec / (1.0 + 0.5 * h_spec) * lit.cam.w;
    vec3 up = lit.hair.xyz;
    float sky = smoothstep(-0.2, 0.5, dot(n, up)) * h_tw;
    hs += HAIR_SKY * hair_luma(base) * sky * hair_kk(h_t1, normalize(up + h_v), HAIR_E2) * mix(vec3(1.0), h_tint, 0.5);
    return col + hs * h_w * occ * (1.0 - clamp(v_fog, 0.0, 1.0));
}
