// --wet-chars, --fight-sweat (renderer_set_char_sheen; src/char_sheen.h): a lit character draw's
// wetness draw.sheen.x and sweat draw.sheen.y (0-1 each; push words 16..19 of every lit variant).
// Both 0 (the default, and every world-lit draw): sheen_setup leaves sh_on false and nothing here
// changes the colour.
//
// The texel's share of skin, hair and cloth comes from --skin's and --hair's masks (s_w, h_w; the
// rest is cloth, the whole draw without masks; eyes keep their own glint):
// - wet darkens cloth by SH_DARK_CLOTH (water fills the fibres), hair by SH_DARK_HAIR, skin by
//   SH_DARK_SKIN, and gives a wet gloss: skin SH_WET_SKIN, hair SH_WET_HAIR, cloth SH_WET_CLOTH;
// - sweat gives the skin (only by the mask) a gloss up to SH_SWEAT, the face most (the mask's sheen
//   weight s_sheen);
// - the gloss shades a tight Blinn-Phong highlight of each of the frame's lights (char_light adds
//   them: sheen_light), stronger towards grazing (Schlick), tighter on hair and skin than on cloth, through the
//   lamp pass's soft knee and the character gain; plus a Fresnel reflection of the sky from above
//   (the reflected direction against world up) scaled by the draw's own baked light (in_v0, the
//   level's light at the vertex), so wet characters glisten in an unlit street too.
// Fog hides the sheen as it hides the surface; the darkening stays (it is the surface's colour).
const float SH_DARK_CLOTH = 0.30, SH_DARK_HAIR = 0.18, SH_DARK_SKIN = 0.05;
const float SH_WET_SKIN = 0.75, SH_WET_HAIR = 1.0, SH_WET_CLOTH = 0.35;
const float SH_SWEAT = 0.8;
const float SH_E_CLOTH = 24.0, SH_E_SKIN = 60.0, SH_E_HAIR = 90.0;   // highlight exponents
const float SH_SPEC = 0.9;    // the lights' highlight at full gloss (x the exponent's normalisation)
const float SH_ENV = 0.55;    // the sky's reflection at full gloss, grazing, x the baked light
bool sh_on = false;
float sh_g = 0.0;             // gloss 0-1.x
float sh_e = SH_E_CLOTH;      // its exponent
float sh_dark = 0.0;          // darkening 0-1
vec3 sh_spec = vec3(0.0);     // the lights' highlights (sheen_light)

// Before char_light (after skin_setup / hair_setup).
void sheen_setup() {
    float wet = draw.sheen.x, sweat = draw.sheen.y;
    sh_on = wet > 0.0 || sweat > 0.0;
    if (!sh_on) return;
    float sk = 0.0, hw = 0.0, face = 0.0;
#ifdef SKIN
    sk = clamp(s_w, 0.0, 1.0);
    face = s_sheen;
#endif
#ifdef HAIR
    hw = clamp(h_w, 0.0, 1.0);
#endif
    float cl = max(1.0 - sk - hw, 0.0);
#ifdef MAT
    cl *= 1.0 - clamp(m_eye, 0.0, 1.0);   // the eyes are already wet
#endif
    sh_dark = wet * (SH_DARK_CLOTH * cl + SH_DARK_HAIR * hw + SH_DARK_SKIN * sk);
    sh_g = wet * (SH_WET_SKIN * sk + SH_WET_HAIR * hw + SH_WET_CLOTH * cl) + sweat * SH_SWEAT * sk * (0.55 + 0.45 * face);
    float t = sk + hw + cl;
    sh_e = t > 1e-4 ? (SH_E_SKIN * sk + SH_E_HAIR * hw + SH_E_CLOTH * cl) / t : SH_E_CLOTH;
}
// In char_light's loop: one light (col: its colour; fw: falloff x walls' share; l: unit direction
// towards it; n: the shading normal).
void sheen_light(vec3 col, float fw, vec3 l, vec3 n) {
    vec3 v = normalize(-v_view), h = normalize(l + v);
    float ndl = dot(n, l);
    float vis = smoothstep(-0.05, 0.2, ndl);
    float f1 = 1.0 - max(dot(h, v), 0.0), f2 = f1 * f1;
    float spec = exp2(sh_e * log2(max(dot(n, h), 1e-4))) * (sh_e + 8.0) / 64.0;
    sh_spec += col * (fw * vis * spec * (0.35 + 0.65 * f2 * f2 * f1));   // stronger towards grazing (Schlick)
}
// After the material's own shading (col: the lit colour; c0: the baked light at the vertex).
vec3 sheen_apply(vec3 col, vec3 c0) {
    if (!sh_on) return col;
    col *= 1.0 - clamp(sh_dark, 0.0, 0.9);
    float fog = 1.0 - clamp(v_fog, 0.0, 1.0);
    vec3 n = cl_n, v = normalize(-v_view);
#if defined(HAIR) || defined(SKIN)
    vec3 up = lit.hair.xyz;
#else
    vec3 up = lit.pbr.x > 0.0 ? lit.pbr_up.xyz : vec3(0.0, 1.0, 0.0);
#endif
    if (dot(up, up) < 0.5) up = vec3(0.0, 1.0, 0.0);
    vec3 r = reflect(-v, n);
    float sky = smoothstep(-0.1, 0.7, dot(r, up));
    float f1 = 1.0 - clamp(dot(n, v), 0.0, 1.0), f2 = f1 * f1;
    float fres = 0.04 + 0.96 * f2 * f2 * f1;
    float base = dot(clamp(c0, 0.0, 2.0), vec3(0.299, 0.587, 0.114));
    vec3 sp = sh_spec / (1.0 + 0.5 * sh_spec) * lit.cam.w * SH_SPEC;
    return col + (sp + vec3(SH_ENV * fres * sky * base)) * sh_g * fog;
}
