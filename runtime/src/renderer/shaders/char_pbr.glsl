// --char-pbr (RendererConfig.char_pbr, src/char_pbr.h; included by geom.frag built with -DCHAR_LIT,
// after hair.glsl, skin.glsl and mat.glsl): physically based shading of the character draws
// (draw.lights == 0) when lit.pbr.x is set; nothing here runs otherwise.
//
// The math mirrors src/char_pbr.c (tested there): GGX / Trowbridge-Reitz D, height-correlated Smith
// visibility, Schlick Fresnel; per unit of light colour a surface of albedo A sends A (1 - F(n.v))
// n.l + pi D V F n.l to the eye. Lighting is done in linear light (the frame's colours are taken as
// gamma 2.2) and converted back.
//
// Inputs per fragment: the albedo (the combiners again with a white vertex colour and the title's
// shadow stage lit: main's p_alb), the title's colour with and without its shadow (c, open). The
// title's baked light at the texel B = c / albedo (its shadow included, as the plain look darkens it)
// is the scale and tint of the scene's light there (ambient / occlusion) for the PBR lights; the
// lamps scale with open / albedo, as --char-lighting's added light did. Diffuse light: B x norm x (ambient x the sky's share at the
// normal + the key, fill and rim lights' (1 - F) n.l), normalised (lit.pbr.z, char_pbr_lights) so
// that its mean over the normals facing the camera is B: the world's brightness, with the new
// lights' form. The lamps of --char-lighting add their diffuse share as before (char_light, as a
// factor of the baked light) and a GGX highlight each (pbr_lamp, from char_light's loop). Material:
// pbr_material (the texture's `_s` map: a "pbr" contract one, normal_maps.h, R roughness and
// F0 = 0.08 G; a legacy one F0 = 0.08 R, roughness 1 - G; else the skin / cloth masks; else a
// matte default); hair and eyes keep their own highlights (no GGX on them) and, like the skin's
// light through and the cloth's sheens, are fed by the key, fill and rim lights as by lamps (colour:
// the scene's light x the light's weight). Fog covers it all as the title's fog covers the surface.
// T8 (S10, the plastic look): skin two GGX lobes rolled off and a per-channel softened, wrapped
// diffuse; denim / cotton a Charlie sheen and a wrapped terminator instead of GGX; leather's
// roughness broken by its grain; every highlight occluded in creases and by the horizon of the
// normal-mapped normal (pbr_occlusion). char_pbr.c holds the tested math (char_pbr_skin_specular,
// char_pbr_cloth_brdf, char_pbr_detail_rough, char_pbr_spec_occlusion, char_pbr_horizon).
const float PBR_PI = 3.14159265;
const float PBR_ROUGH = 0.65, PBR_F0 = 0.04;                 // a matte dielectric (char_pbr.h CHAR_PBR_F0_DEFAULT)
const float PBR_SKIN_ROUGH = 0.5, PBR_SKIN_F0 = 0.028;     // CHAR_PBR_F0_SKIN
const float PBR_LEATHER_ROUGH = 0.42, PBR_DENIM_ROUGH = 0.8, PBR_COTTON_ROUGH = 0.9;
const float PBR_F0_PER_LEVEL = 0.08;                        // CHAR_PBR_F0_PER_LEVEL
const float PBR_SKY_LOW = 0.70;                             // CHAR_PBR_SKY_LOW
const float PBR_HAIR = 0.5;                                 // the hair's lobes under the key, fill and rim (lamps: 1)
// T8 (S10, "se ven como de plastico"): materials beyond one clean, uniform highlight (char_pbr.h)
const float PBR_SKIN_LOBE2_ROUGH = 0.6, PBR_SKIN_LOBE2_MIX = 0.2;   // CHAR_PBR_SKIN_LOBE2_*: the oily lobe
const float PBR_SKIN_ROUGH_BIAS = 0.06;     // the skin's broad lobe a little rougher than its map
const vec3 PBR_SKIN_SOFT = vec3(0.65, 0.35, 0.2);   // per channel: the diffuse normal pulled towards the smooth one (light diffused under the skin)
const float PBR_CLOTH_SHEEN = 0.7, PBR_CLOTH_SHEEN_ROUGH = 0.55;   // denim / cotton: a sheen lobe instead of a GGX highlight
const float PBR_CLOTH_WRAP = 0.2;           // fabric's own scattering softens its terminator
const float PBR_DETAIL_ROUGH = 0.08, PBR_LEATHER_DETAIL_ROUGH = 0.16;   // roughness broken by the albedo's detail
const float PBR_CAVITY_AO = 0.6;            // a crease's (detail -1) occlusion of the highlights
const float PBR_HORIZON_FADE = 1.3;         // CHAR_PBR_HORIZON_FADE
const float PBR_SKIN_SPEC_KNEE = 1.0;       // the skin's highlights roll off instead of clipping
float p_rough = PBR_ROUGH, p_f0 = PBR_F0;
float p_spec_w = 1.0;          // the GGX highlights' share (0 on hair and eyes)
float p_skin = 0.0, p_cloth = 0.0, p_leather = 0.0;   // material weights (the `_s` map's id, else the --skin / --cloth masks)
float p_det = 0.0;             // the albedo's detail at the texel, -1 (a crease) .. 1 (a ridge) (skin.glsl / mat.glsl)
float p_so = 1.0;              // the highlights' occlusion (cavity, horizon)
float p_str = 1.0;             // the `_s` map's strength (--specular-strength): the sheen's too
vec3 p_lspec = vec3(0.0);      // the lamps' GGX highlights (pbr_lamp)
vec3 cl_n = vec3(0.0, 0.0, 1.0);   // char_light's shading normal

float pbr_luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
float pbr_d(float ndh, float a2) {
    float d = ndh * ndh * (a2 - 1.0) + 1.0;
    return a2 / (PBR_PI * d * d);
}
float pbr_v(float ndv, float ndl, float a2) {
    float gv = ndl * sqrt(ndv * ndv * (1.0 - a2) + a2), gl = ndv * sqrt(ndl * ndl * (1.0 - a2) + a2);
    return 0.5 / max(gv + gl, 1e-6);
}
float pbr_f(float f0, float vdh) {
    float x = 1.0 - clamp(vdh, 0.0, 1.0), x2 = x * x;
    return f0 + (1.0 - f0) * x2 * x2 * x;
}
// pi D V F n.l at unit n, v (to the eye), l (to the light) and roughness r; 0 behind.
float pbr_ggx(vec3 n, vec3 v, vec3 l, float r) {
    float ndl = dot(n, l), ndv = dot(n, v);
    if (ndl <= 0.0 || ndv <= 0.0) return 0.0;
    vec3 h = normalize(l + v);
    float a = max(r * r, 0.002), a2 = a * a;
    return PBR_PI * pbr_d(max(dot(n, h), 0.0), a2) * pbr_v(ndv, ndl, a2) * pbr_f(p_f0, dot(v, h)) * ndl;
}
// The material's highlight: GGX; on skin two lobes (char_pbr_skin_specular), the second tighter.
float pbr_spec(vec3 n, vec3 v, vec3 l) {
    float s = pbr_ggx(n, v, l, p_rough);
    if (p_skin > 0.0) s = mix(s, (1.0 - PBR_SKIN_LOBE2_MIX) * s + PBR_SKIN_LOBE2_MIX * pbr_ggx(n, v, l, p_rough * PBR_SKIN_LOBE2_ROUGH), p_skin);
    return s;
}
// Cloth's sheen (char_pbr_cloth_brdf): Charlie D, Neubelt-Pettineo V, pi D V n.l; and its albedo.
float pbr_sheen(vec3 n, vec3 v, vec3 l) {
    float ndl = dot(n, l), ndv = dot(n, v);
    if (ndl <= 0.0 || ndv <= 0.0) return 0.0;
    float a = max(PBR_CLOTH_SHEEN_ROUGH * PBR_CLOTH_SHEEN_ROUGH, 0.002), inv = 1.0 / a;
    float c = clamp(dot(n, normalize(l + v)), 0.0, 1.0);
    float d = (2.0 + inv) * pow(max(1.0 - c * c, 0.0), 0.5 * inv) / (2.0 * PBR_PI);
    return PBR_PI * d / (4.0 * max(ndl + ndv - ndl * ndv, 1e-6)) * ndl;
}
float pbr_sheen_albedo(float ndv) {
    float r = PBR_CLOTH_SHEEN_ROUGH;
    return min((0.33 + 0.27 / r) * exp(-0.95 * ndv / r), 1.0);
}
vec3 p_lsheen = vec3(0.0);     // the lamps' sheen on cloth (pbr_lamp)
// Before char_light: the texel's roughness, F0 and highlight share.
void pbr_material() {
    p_rough = PBR_ROUGH;
    p_f0 = PBR_F0;
    p_spec_w = 1.0;
#ifdef SKIN
    if (s_w > 0.0) {
        float k = min(s_w, 1.0);
        p_rough = mix(p_rough, PBR_SKIN_ROUGH, k);
        p_f0 = mix(p_f0, PBR_SKIN_F0, k);
        p_skin = k;
        p_det = s_pore;
    }
#endif
#ifdef MAT
    float cl = m_le + m_de + m_co;
    if (cl > 0.0) {
        p_rough = mix(p_rough, (m_le * PBR_LEATHER_ROUGH + m_de * PBR_DENIM_ROUGH + m_co * PBR_COTTON_ROUGH) / cl, min(cl, 1.0));
        p_leather = min(m_le, 1.0);
        p_cloth = min(m_de + m_co, 1.0);
        if (p_skin <= 0.0) p_det = m_detail;
    }
    p_spec_w *= 1.0 - min(m_eye, 1.0);
#endif
#ifdef HAIR
    p_spec_w *= 1.0 - min(h_w, 1.0);
#endif
#ifdef RELIEF
    // the texture's `_s` map (normal_maps.h), its strength (--specular-strength) scaling the highlights:
    // the "pbr" contract (flag 32): R roughness, G F0 scale, B material id x 16 (hair 2 and eyes 3 keep
    // their own highlights); else the legacy one: R the specular level, G the smoothness (a
    // --dry-highlights texel: B / A)
    uint rflags = uint(draw.relief.z) >> 2;
    if ((rflags & 2u) != 0u) {
        if ((rflags & 32u) != 0u) {
            p_rough = clamp(r_sm.r, 0.08, 1.0);
            p_f0 = PBR_F0_PER_LEVEL * r_sm.g;
            int mid = int(r_sm.b * 255.0 / 16.0 + 0.5);
            if (mid == 2 || mid == 3) p_spec_w = 0.0;
            // the map's material id decides (0: none, keep the masks'): skin and lips, leather, denim and cotton
            if (mid != 0) {
                p_skin = mid == 1 || mid == 4 ? 1.0 : 0.0;
                p_leather = mid == 5 ? 1.0 : 0.0;
                p_cloth = mid == 6 || mid == 7 ? 1.0 : 0.0;
            }
        } else {
            p_rough = clamp(1.0 - r_spec.y, 0.08, 1.0);
            p_f0 = PBR_F0_PER_LEVEL * r_spec.x;
        }
    }
    p_spec_w *= draw.relief.y;
    p_str = draw.relief.y;
#endif
    // roughness broken by the albedo's detail (char_pbr_detail_rough): creases rougher, ridges smoother;
    // skin's broad lobe a little rougher than its map
    p_rough = clamp(p_rough + PBR_SKIN_ROUGH_BIAS * p_skin - mix(PBR_DETAIL_ROUGH, PBR_LEATHER_DETAIL_ROUGH, p_leather) * clamp(p_det, -1.0, 1.0), 0.08, 1.0);
    // cloth: the sheen (pbr_shade) instead of the GGX highlight
    p_spec_w *= 1.0 - p_cloth;
}
// Once the shading normal is known (char_light): the highlights' occlusion (char_pbr_spec_occlusion of
// the crease's occlusion; char_pbr_horizon of the normal-mapped normal against the smooth one).
void pbr_occlusion(vec3 n) {
    vec3 v = normalize(-v_view), ng = n;
#ifdef RELIEF
    ng = r_ng;
#endif
    float ao = 1.0 - PBR_CAVITY_AO * max(-p_det, 0.0);
    float ndv = max(dot(n, v), 0.0);
    p_so = clamp(pow(ndv + ao, exp2(-16.0 * p_rough - 1.0)) - 1.0 + ao, 0.0, 1.0);
    float hz = clamp(1.0 + PBR_HORIZON_FADE * dot(reflect(-v, n), ng), 0.0, 1.0);
    p_so *= hz * hz;
}
// In char_light's loop: one lamp's highlight (col: its colour x falloff x walls' share; l: unit
// direction to it; n: the shading normal).
void pbr_lamp(vec3 col, vec3 l, vec3 n) {
    vec3 v = normalize(-v_view);
    p_lspec += col * pbr_spec(n, v, l);
    if (p_cloth > 0.0) p_lsheen += col * pbr_sheen(n, v, l);
}

// After char_light (L: the lamps' diffuse share, char_light's result): the fragment's colour.
// c: the title's colour; open: the same with its shadow stage lit; alb: the albedo.
vec3 pbr_shade(vec3 c, vec3 open, vec3 alb, vec3 L, vec3 v0) {
    vec3 n = cl_n, v = normalize(-v_view);
    float ndv = max(dot(n, v), 1e-4);
    // the title's light at the texel, with its shadow (the PBR lights') and without (the lamps', as before)
    vec3 B = clamp(c / max(alb, vec3(1.0 / 255.0)), 0.0, 4.0), Bo = clamp(open / max(alb, vec3(1.0 / 255.0)), 0.0, 4.0);
    // a program whose combiners do not read the vertex colour (the white run equals the real one): its
    // light is the vertex colour itself (else B would be 1 and a dark object turned bright)
    vec3 dv = abs(open - alb);
    float ignores = 1.0 - smoothstep(0.004, 0.02, max(dv.r, max(dv.g, dv.b)));
    B = mix(B, v0 * (B / max(Bo, vec3(1e-4))), ignores);
    Bo = mix(Bo, v0, ignores);
    vec3 BL = pow(B, vec3(2.2)), BLo = pow(Bo, vec3(2.2)), albL = pow(max(alb, vec3(0.0)), vec3(2.2));
    float kd = 1.0 - pbr_f(p_f0, ndv);
    // cloth: the diffuse gives up what the sheen takes (white furnace, char_pbr_cloth_brdf)
    float shw = PBR_CLOTH_SHEEN * p_cloth;
    kd = mix(kd, 1.0 - shw * pbr_sheen_albedo(ndv), p_cloth);
    vec3 ng = n;
#ifdef RELIEF
    ng = r_ng;
#endif
    // skin: per channel a normal pulled towards the smooth one (red most): light diffused under the skin
    // blurs the relief more in red (a cheap stand-in for pre-integrated / screen-space subsurface)
    vec3 nsr = normalize(mix(n, ng, PBR_SKIN_SOFT.r * p_skin)), nsg = normalize(mix(n, ng, PBR_SKIN_SOFT.g * p_skin)),
         nsb = normalize(mix(n, ng, PBR_SKIN_SOFT.b * p_skin));
    float sky = mix(PBR_SKY_LOW, 1.0, 0.5 + 0.5 * dot(n, lit.pbr_up.xyz));
    vec3 dsum = vec3(lit.pbr.y * sky);
    float ssum = 0.0, shsum = 0.0;
    float lb = pbr_luma(B);   // the scene's light at the texel (gamma): the hair / skin / eye / cloth terms' light
    for (int j = 0; j < 3; j++) {
        vec4 lw = j == 0 ? lit.pbr_key : j == 1 ? lit.pbr_fill : lit.pbr_rim;
        float w = lw.w;
        if (w <= 0.0) continue;
        vec3 l = lw.xyz;
        float ndl = dot(n, l);
        vec3 d = vec3(max(ndl, 0.0));
        // fabric: a softly wrapped terminator
        if (p_cloth > 0.0) d = mix(d, vec3(clamp((ndl + PBR_CLOTH_WRAP) / (1.0 + PBR_CLOTH_WRAP), 0.0, 1.0)), p_cloth);
#ifdef HAIR
        // --char-hair: the strands' own diffuse (Kajiya-Kay, wrapped): a light from above no longer
        // washes the crown out
        // (not under flag 8, --char-hair-shells 0: the painted hair keeps the lights' own diffuse)
        if (h_ch && !h_def && h_w > 0.0) d = mix(d, vec3(hair_kk_diffuse(l, ndl)), min(h_w, 1.0));
#endif
#ifdef SKIN
        if (p_skin > 0.0) {   // light scattered under the skin comes out past the terminator, more in red
            vec3 sndl = vec3(dot(nsr, l), dot(nsg, l), dot(nsb, l));
            vec3 lam = clamp((sndl + SKIN_WRAP) / (1.0 + SKIN_WRAP), 0.0, 1.0);
            d = mix(d, lam * lam, p_skin);
        }
#endif
        dsum += w * kd * d;
        ssum += w * pbr_spec(n, v, l);
        if (p_cloth > 0.0) shsum += w * pbr_sheen(n, v, l);
        vec3 col = vec3(lb * w * lit.pbr.z);
#ifdef HAIR
        if (h_w > 0.0) h_spec += col * (PBR_HAIR * hair_lobes(l, ndl));
#endif
#ifdef SKIN
        // the light through and the sheen (its diffuse change is above); not the rim light, always
        // behind: it would glow red through every face
        if (s_w > 0.0 && j != 2) skin_light(col, 1.0, 0.0, l, ndl);
#endif
#ifdef MAT
        if (m_any) mat_light(col, 1.0, l, ndl);
#endif
    }
    vec3 lamps = pow(vec3(1.0) + max(L, vec3(0.0)), vec3(2.2)) - 1.0;   // the lamps' diffuse, a share of the baked light as before
    vec3 ls = p_lspec / (1.0 + 0.5 * p_lspec) * lit.cam.w;
    vec3 spec = (BL * (ssum * lit.pbr.z * lit.pbr.w) + ls) * (p_spec_w * p_so);
    // skin: the highlights roll off instead of clipping to white
    spec = mix(spec, spec / (1.0 + PBR_SKIN_SPEC_KNEE * spec), p_skin);
    // cloth's sheen, tinted by the fibres (half their colour, half the light's)
    vec3 shc = mix(vec3(pbr_luma(albL)), albL, 0.5) * 2.0;
    vec3 lsh = p_lsheen / (1.0 + 0.5 * p_lsheen) * lit.cam.w;
    vec3 sheen = (BL * (shsum * lit.pbr.z * lit.pbr.w) + lsh) * (shw * p_so * p_str) * shc;
    vec3 lin = albL * (BL * dsum * lit.pbr.z + BLo * lamps) + spec + sheen;
    vec3 o = pow(max(lin, vec3(0.0)), vec3(1.0 / 2.2));
    return mix(o, c, clamp(v_fog, 0.0, 1.0));
}
