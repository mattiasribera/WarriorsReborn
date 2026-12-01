#include "kit.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include <vector>

#include "imgui_internal.h"
#include "kit_layout.h"
#include "theme.h"

namespace launcher {

KitArt kit_art;

static ImU32 rgba(int r, int g, int b, float a = 1) { return IM_COL32(r, g, b, (int)(a * 255 + 0.5f)); }
static ImVec4 rgb4(int r, int g, int b, float a = 1) { return ImVec4(r / 255.f, g / 255.f, b / 255.f, a); }
static ImTextureID tid(uint64_t t) { return (ImTextureID)t; }

namespace kitcol {
const ImVec4 key_ink = rgb4(236, 233, 226), key_empty = rgb4(107, 109, 115), brass = rgb4(201, 166, 107), row_line = rgb4(52, 54, 60),
             plate_text = rgb4(195, 197, 202), slab_off_text = rgb4(176, 179, 186);
}

/* A soft round light of radii (rx, ry) centred on c. */
static void glow(ImDrawList *dl, uint64_t tex, ImVec2 c, float rx, float ry, ImU32 colour) {
    if (tex) dl->AddImage(tid(tex), ImVec2(c.x - rx, c.y - ry), ImVec2(c.x + rx, c.y + ry), ImVec2(0, 0), ImVec2(1, 1), colour);
}

/* A rounded box shaded from c0 at its top to c1 at its bottom. */
static void box_gradient(ImDrawList *dl, ImVec2 a, ImVec2 b, ImU32 c0, ImU32 c1, float rounding) {
    const int v0 = dl->VtxBuffer.Size;
    dl->AddRectFilled(a, b, c0, rounding);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, ImVec2(0, a.y), ImVec2(0, b.y), c0, c1);
}

float kit_spaced_text(ImDrawList *dl, ImFont *f, float size, ImVec2 p, ImU32 c, const char *text, float spacing) {
    float x = p.x;
    for (const char *q = text; *q;) {
        const char *e = q + 1;
        while ((*e & 0xC0) == 0x80) e++;
        if (dl) dl->AddText(f, size, ImVec2(x, p.y), c, q, e);
        x += f->CalcTextSizeA(size, FLT_MAX, 0, q, e).x + spacing;
        q = e;
    }
    return x - p.x - (x > p.x ? spacing : 0);
}

void kit_night(ImDrawList *dl, ImVec2 a, ImVec2 b) {
    const float w = b.x - a.x, h = b.y - a.y;
    dl->AddRectFilledMultiColor(a, b, ImGui::GetColorU32(col::night_top), ImGui::GetColorU32(col::night_top),
                                ImGui::GetColorU32(col::night_low), ImGui::GetColorU32(col::night_low));
    glow(dl, kit_art.soft, ImVec2(a.x + w * 0.92f, a.y - h * 0.05f), w * 0.42f, h * 0.32f, rgba(242, 162, 58, 0.12f));
}

/* The station band's measures: the tile border, the dark outline, the cream line and the padding. */
static const float BAND_TILE = 8, BAND_OUTLINE = 3, BAND_LINE = 2, BAND_PAD_X = 20, BAND_PAD_T = 12, BAND_PAD_B = 11,
                   BAND_SUB_W = 360, BAND_GAP = 20;

float kit_station_band(ImDrawList *dl, ImVec2 a, float w, const char *title, const char *subtitle) {
    const float inset = BAND_TILE + BAND_OUTLINE + BAND_LINE, inner = w - 2 * inset - 2 * BAND_PAD_X;
    ImFont *tf = fonts.display, *sf = fonts.hint;
    const std::string name = upper_latin1(title);
    const float spacing = tf->FontSize * 0.05f, tw = kit_spaced_text(nullptr, tf, tf->FontSize, a, 0, name.c_str(), spacing),
                th = tf->FontSize;
    /* the subtitle beside the name when it gets a reasonable width there, else under it */
    bool beside = false;
    float sw = 0, sh = 0;
    if (subtitle && *subtitle) {
        const float natural = sf->CalcTextSizeA(sf->FontSize, FLT_MAX, 0, subtitle).x;
        const float room = inner - tw - BAND_GAP, want = natural < BAND_SUB_W ? natural : BAND_SUB_W;
        beside = room >= (want < 220 ? want : 220);
        const float wrap = beside ? (room < BAND_SUB_W ? room : BAND_SUB_W) : inner;
        ImVec2 ss = sf->CalcTextSizeA(sf->FontSize, FLT_MAX, wrap, subtitle);
        sw = ss.x, sh = ss.y;
        if (beside) sw = wrap < natural ? ss.x : natural;
    }
    const float content_h = beside ? (th > sh ? th : sh) : th + (sh > 0 ? 6 + sh : 0);
    const float h = 2 * inset + BAND_PAD_T + content_h + BAND_PAD_B;
    if (!dl) return h;
    const ImVec2 b(a.x + w, a.y + h);
    /* its shadow on the wall, then the tile border: two browns in a 5 px checker */
    dl->AddRectFilledMultiColor(ImVec2(a.x + 4, b.y), ImVec2(b.x - 4, b.y + 10), rgba(0, 0, 0, 0.45f), rgba(0, 0, 0, 0.45f), rgba(0, 0, 0, 0),
                                rgba(0, 0, 0, 0));
    dl->AddRectFilled(a, b, rgba(107, 90, 62), 3);
    const ImU32 light = rgba(140, 122, 85);
    for (float y = a.y; y < b.y; y += 5)
        for (float x = a.x; x < b.x; x += 5) {
            const bool border = y < a.y + BAND_TILE || y + 5 > b.y - BAND_TILE || x < a.x + BAND_TILE || x + 5 > b.x - BAND_TILE;
            if (border && ((int)((x - a.x) / 5) + (int)((y - a.y) / 5)) % 2)
                dl->AddRectFilled(ImVec2(x, y), ImVec2(x + 5 < b.x ? x + 5 : b.x, y + 5 < b.y ? y + 5 : b.y), light);
        }
    /* the dark outline, the cream line and the black band inside it */
    const ImU32 band = rgba(15, 15, 16);
    dl->AddRectFilled(ImVec2(a.x + BAND_TILE, a.y + BAND_TILE), ImVec2(b.x - BAND_TILE, b.y - BAND_TILE), band);
    float o = BAND_TILE + BAND_OUTLINE;
    dl->AddRectFilled(ImVec2(a.x + o, a.y + o), ImVec2(b.x - o, b.y - o), rgba(233, 230, 220));
    dl->AddRectFilled(ImVec2(a.x + inset, a.y + inset), ImVec2(b.x - inset, b.y - inset), band);
    const float x = a.x + inset + BAND_PAD_X, y = a.y + inset + BAND_PAD_T;
    kit_spaced_text(dl, tf, tf->FontSize, ImVec2(x, y + (beside && sh > th ? (sh - th) / 2 : 0)), rgba(241, 238, 230), name.c_str(), spacing);
    if (sh > 0) {
        const ImU32 sc = rgba(169, 167, 160);
        if (beside)
            dl->AddText(sf, sf->FontSize, ImVec2(b.x - inset - BAND_PAD_X - sw, y + (th > sh ? (th - sh) / 2 : 0)), sc, subtitle, nullptr, sw + 1);
        else
            dl->AddText(sf, sf->FontSize, ImVec2(x, y + th + 6), sc, subtitle, nullptr, inner);
    }
    return h;
}

/* A rivet: a light head in a dark ring. */
static void rivet(ImDrawList *dl, ImVec2 c) {
    dl->AddCircleFilled(c, 2.4f, rgba(74, 77, 83), 12);
    dl->AddCircleFilled(c, 1.3f, rgba(154, 157, 163), 10);
}

void kit_steel_panel(ImDrawList *dl, ImVec2 a, ImVec2 b) {
    const float r = 5;
    box_gradient(dl, a, b, rgba(39, 41, 45), rgba(28, 29, 32), r);
    for (float x = a.x + 2; x < b.x - 2; x += 3) /* brushed */
        dl->AddRectFilled(ImVec2(x, a.y + 1), ImVec2(x + 1, b.y - 1), rgba(255, 255, 255, 0.018f));
    dl->AddLine(ImVec2(a.x + r, a.y + 1), ImVec2(b.x - r, a.y + 1), rgba(255, 255, 255, 0.06f));
    dl->AddRect(a, b, rgba(58, 60, 66), r);
    rivet(dl, ImVec2(a.x + 9, a.y + 9));
    rivet(dl, ImVec2(b.x - 9, a.y + 9));
    rivet(dl, ImVec2(a.x + 9, b.y - 9));
    rivet(dl, ImVec2(b.x - 9, b.y - 9));
}

void kit_plate(ImDrawList *dl, ImVec2 a, ImVec2 b, const char *label, float scale, bool on, bool hovered, bool held) {
    const float r = 3;
    if (held) a.y += 1, b.y += 1;
    dl->AddRectFilled(ImVec2(a.x, a.y + 2), ImVec2(b.x, b.y + (held ? 1 : 2)), on ? rgba(0, 0, 0) : rgba(14, 14, 16), r);
    if (on) {
        glow(dl, kit_art.soft_add, ImVec2((a.x + b.x) / 2, (a.y + b.y) / 2), (b.x - a.x) / 2 + 14, (b.y - a.y) / 2 + 12, rgba(227, 18, 12, 0.35f));
        box_gradient(dl, a, b, rgba(255, 51, 34), rgba(185, 12, 7), r);
        glow(dl, kit_art.soft_add, ImVec2(a.x + (b.x - a.x) * 0.3f, a.y + (b.y - a.y) * 0.2f), (b.x - a.x) * 0.6f, (b.y - a.y) * 0.9f,
             rgba(255, 140, 110, 0.22f));
        dl->AddRect(a, b, rgba(11, 11, 11), r);
    } else {
        box_gradient(dl, a, b, rgba(48, 50, 55), rgba(35, 36, 40), r);
        dl->AddLine(ImVec2(a.x + r, a.y + 1), ImVec2(b.x - r, a.y + 1), rgba(255, 255, 255, 0.07f));
        dl->AddRect(a, b, hovered ? rgba(90, 93, 100) : rgba(62, 64, 70), r);
    }
    ImFont *f = ImGui::GetFont();
    const float size = ImGui::GetFontSize() * scale;
    const ImVec2 ts = f->CalcTextSizeA(size, FLT_MAX, 0, label);
    const ImVec2 tp(a.x + (b.x - a.x - ts.x) / 2, a.y + (b.y - a.y - ts.y) / 2);
    if (on) dl->AddText(f, size, ImVec2(tp.x + 1, tp.y + 1), rgba(0, 0, 0, 0.5f), label);
    dl->AddText(f, size, tp, on || hovered ? rgba(255, 255, 255) : ImGui::GetColorU32(kitcol::plate_text), label);
}

void kit_lamp_toggle(ImDrawList *dl, ImVec2 a, ImVec2 b, bool on, bool hovered) {
    const float h = b.y - a.y, r = h / 2 - 3, cy = a.y + h / 2;
    if (on) {
        dl->AddRectFilled(a, b, hovered ? rgba(70, 50, 22) : rgba(59, 42, 18), h / 2);
        dl->AddRect(a, b, rgba(110, 79, 32), h / 2);
        const ImVec2 c(b.x - h / 2, cy);
        glow(dl, kit_art.soft_add, c, r * 3.2f, r * 3.2f, rgba(242, 162, 58, 0.75f));
        dl->AddCircleFilled(c, r, rgba(255, 196, 107), 20);
        dl->AddCircleFilled(ImVec2(c.x - r * 0.25f, c.y - r * 0.25f), r * 0.45f, rgba(255, 240, 210, 0.85f), 12);
    } else {
        dl->AddRectFilled(a, b, hovered ? rgba(70, 72, 78) : rgba(58, 60, 65), h / 2);
        dl->AddRectFilledMultiColor(ImVec2(a.x + h / 2, a.y + 1), ImVec2(b.x - h / 2, a.y + 4), rgba(0, 0, 0, 0.3f), rgba(0, 0, 0, 0.3f),
                                    rgba(0, 0, 0, 0), rgba(0, 0, 0, 0));
        dl->AddCircleFilled(ImVec2(a.x + h / 2, cy), r, rgba(233, 233, 236), 20);
    }
}

void kit_recess(ImDrawList *dl, ImVec2 a, ImVec2 b, float rounding) {
    const float r = rounding > 1 ? rounding : 1;
    dl->AddRectFilledMultiColor(ImVec2(a.x + r, a.y + 1), ImVec2(b.x - r, a.y + 6), rgba(0, 0, 0, 0.55f), rgba(0, 0, 0, 0.55f),
                                rgba(0, 0, 0, 0), rgba(0, 0, 0, 0));
}

void kit_red_slab(ImDrawList *dl, ImVec2 a, ImVec2 b, bool enabled) {
    const float r = 3;
    if (enabled) {
        dl->AddRectFilled(ImVec2(a.x + 3, a.y + 3), ImVec2(b.x + 3, b.y + 3), rgba(0, 0, 0), r);
        box_gradient(dl, a, b, rgba(255, 51, 34), rgba(185, 12, 7), r);
    } else {
        /* steel, not a darkened red: the label must stay readable while the button waits */
        box_gradient(dl, a, b, rgba(66, 68, 74), rgba(50, 52, 57), r);
        dl->AddLine(ImVec2(a.x + r, a.y + 1), ImVec2(b.x - r, a.y + 1), rgba(255, 255, 255, 0.08f));
        dl->AddRect(a, b, rgba(84, 87, 94), r, 0, 1.5f);
        return;
    }
    dl->AddRect(a, b, rgba(11, 11, 11), r, 0, 2);
}

void kit_key_well(ImDrawList *dl, ImVec2 a, ImVec2 b, bool hovered, bool capturing) {
    const float r = 4;
    dl->AddRectFilled(a, b, capturing ? rgba(70, 14, 12) : hovered ? rgba(29, 30, 34) : rgba(19, 20, 22), r);
    kit_recess(dl, a, b, r);
    if (capturing) dl->AddRect(a, b, rgba(255, 51, 34), r, 0, 1.5f);
    else if (hovered) dl->AddRect(a, b, rgba(90, 93, 100), r);
}

void kit_keycap(ImDrawList *dl, ImVec2 p, ImVec2 q) {
    const float r = 4;
    dl->AddRectFilled(ImVec2(p.x, p.y + 3), ImVec2(q.x, q.y + 3), rgba(26, 27, 30), r); /* the key's depth */
    box_gradient(dl, p, q, rgba(74, 76, 82), rgba(53, 55, 60), r);
    dl->AddLine(ImVec2(p.x + r, p.y + 1), ImVec2(q.x - r, p.y + 1), rgba(255, 255, 255, 0.15f));
}

/* The route strip's measures: a station's and the end station's radius, the ring, the track. */
static const float STOP_R = 17, END_R = 21, STOP_RING = 3, TRACK_H = 6, LINE_TOP = 6, NAME_GAP = 9;

/* A small wheel drawn with lines, for the end station when the game's wheel is not loaded. */
static void drawn_wheel(ImDrawList *dl, ImVec2 c, float r, ImU32 colour) {
    dl->AddCircle(c, r, colour, 24, 1.5f);
    dl->AddCircle(c, r * 0.35f, colour, 12, 1.2f);
    for (int i = 0; i < 8; i++) {
        const float t = i * IM_PI / 4;
        dl->AddLine(ImVec2(c.x + cosf(t) * r * 0.35f, c.y + sinf(t) * r * 0.35f), ImVec2(c.x + cosf(t) * r, c.y + sinf(t) * r), colour, 1);
        dl->AddCircleFilled(ImVec2(c.x + cosf(t + IM_PI / 8) * r, c.y + sinf(t + IM_PI / 8) * r), 1.6f, colour, 6);
    }
}

float kit_subway_line(ImDrawList *dl, ImVec2 a, float w, const char *const *names, int n, int current, uint64_t end_art) {
    ImFont *f = fonts.hint, *fb = fonts.label;
    const float fs = f->FontSize;
    std::vector<float> name_w(n), word_w(n);
    for (int i = 0; i < n; i++) {
        ImFont *ff = i == current ? fb : f;
        name_w[i] = ff->CalcTextSizeA(fs, FLT_MAX, 0, names[i]).x;
        for (const char *q = names[i]; *q;) { /* the widest word */
            const char *e = q;
            while (*e && *e != ' ') e++;
            word_w[i] = std::max(word_w[i], ff->CalcTextSizeA(fs, FLT_MAX, 0, q, e).x);
            q = *e ? e + 1 : e;
        }
    }
    const LineLayout l = line_layout(name_w, word_w, w);
    const float size = fs * l.scale, wrap = l.wrap ? l.label_w : 0;
    float names_h = 0;
    for (int i = 0; i < n; i++)
        names_h = std::max(names_h, (i == current ? fb : f)->CalcTextSizeA(size, FLT_MAX, wrap, names[i]).y);
    const float cy = a.y + LINE_TOP + END_R, names_y = a.y + LINE_TOP + 2 * END_R + NAME_GAP;
    const float h = names_y - a.y + names_h + 4;
    if (!dl || n == 0) return h;

    /* the track, lit red up to the current station */
    const float t0 = a.x + l.track0, t1 = a.x + l.track1, lit = a.x + line_fill(l, current);
    dl->AddRectFilled(ImVec2(t0, cy - TRACK_H / 2), ImVec2(t1, cy + TRACK_H / 2), rgba(42, 44, 49), TRACK_H / 2);
    if (lit > t0) {
        glow(dl, kit_art.soft_add, ImVec2((t0 + lit) / 2, cy), (lit - t0) / 2 + 12, 12, rgba(227, 18, 12, 0.35f));
        dl->AddRectFilled(ImVec2(t0, cy - TRACK_H / 2), ImVec2(lit, cy + TRACK_H / 2), rgba(227, 18, 12), TRACK_H / 2);
    }
    for (int i = 0; i < n; i++) {
        const ImVec2 c(a.x + l.x[i], cy);
        const bool end = i == n - 1, done = i < current, cur = i == current;
        if (end) {
            const bool reached = current >= n - 1;
            if (reached) glow(dl, kit_art.soft_add, c, END_R * 2.2f, END_R * 2.2f, rgba(255, 90, 217, 0.6f));
            dl->AddCircleFilled(c, END_R, rgba(12, 11, 16), 32);
            const float ir = END_R - STOP_RING - 1;
            if (end_art) {   /* the wheel image covers its radius times HOME_ART_EXTENT (1.08) */
                const float e = ir * 1.08f;
                dl->AddImage((ImTextureID)end_art, ImVec2(c.x - e, c.y - e), ImVec2(c.x + e, c.y + e), ImVec2(0, 0), ImVec2(1, 1),
                             rgba(255, 255, 255, reached ? 1 : 0.5f));
            } else {
                drawn_wheel(dl, c, ir - 2, reached ? rgba(255, 150, 230) : rgba(132, 96, 138));
            }
            dl->AddCircle(c, END_R - STOP_RING / 2, reached ? rgba(255, 90, 217) : rgba(98, 70, 106), 32, STOP_RING);
        } else {
            if (cur) {
                glow(dl, kit_art.soft_add, c, STOP_R * 2.4f, STOP_R * 2.4f, rgba(227, 18, 12, 0.55f));
                dl->AddCircle(c, STOP_R + 3, rgba(227, 18, 12, 0.3f), 32, 3);
            }
            const ImU32 fill = cur ? rgba(227, 18, 12) : done ? rgba(233, 230, 220) : rgba(20, 21, 24);
            const ImU32 ring = cur ? rgba(11, 11, 11) : done ? rgba(233, 230, 220) : rgba(66, 68, 75);
            dl->AddCircleFilled(c, STOP_R, fill, 32);
            dl->AddCircle(c, STOP_R - STOP_RING / 2, ring, 32, STOP_RING);
            char num[8];
            snprintf(num, sizeof num, "%d", i + 1);
            ImFont *nf = fonts.nav;
            const float ns = nf->FontSize * 0.95f;
            const ImVec2 ts = nf->CalcTextSizeA(ns, FLT_MAX, 0, num);
            dl->AddText(nf, ns, ImVec2(c.x - ts.x / 2, c.y - ts.y / 2), cur ? rgba(255, 255, 255) : done ? rgba(20, 21, 24) : rgba(128, 130, 137),
                        num);
        }
        /* the station's name, centred under it inside its room */
        ImFont *ff = cur ? fb : f;
        const ImU32 tc = cur ? rgba(255, 255, 255) : done ? rgba(201, 199, 192) : end ? rgba(160, 140, 165) : rgba(135, 137, 143);
        const char *q = names[i], *qe = q + strlen(q);
        float y = names_y;
        while (*q) {   /* line by line, each centred */
            const char *e = l.wrap ? ff->CalcWordWrapPositionA(size / ff->FontSize, q, qe, l.label_w) : qe;
            if (e == q) e = q + 1; /* never stall on a word wider than the room */
            const char *te = e;
            while (te > q && te[-1] == ' ') te--;
            const float lw = ff->CalcTextSizeA(size, FLT_MAX, 0, q, te).x;
            dl->AddText(ff, size, ImVec2(c.x - lw / 2, y), tc, q, te);
            y += size;
            q = e;
            while (*q == ' ') q++;
        }
    }
    return h;
}

void kit_choice_plate(ImDrawList *dl, ImVec2 a, ImVec2 b, ImVec2 lamp, bool on, bool hovered, bool focused) {
    const float r = 4;
    dl->AddRectFilled(ImVec2(a.x, a.y + 2), ImVec2(b.x, b.y + 2), rgba(14, 14, 16), r);
    if (on) box_gradient(dl, a, b, rgba(58, 26, 25), rgba(38, 20, 19), r);
    else box_gradient(dl, a, b, hovered ? rgba(50, 52, 57) : rgba(44, 46, 51), hovered ? rgba(37, 38, 42) : rgba(33, 34, 38), r);
    dl->AddLine(ImVec2(a.x + r, a.y + 1), ImVec2(b.x - r, a.y + 1), rgba(255, 255, 255, 0.06f));
    dl->AddRect(a, b, on ? rgba(227, 18, 12) : focused ? rgba(201, 166, 107) : hovered ? rgba(90, 93, 100) : rgba(62, 64, 70), r, 0,
                on || focused ? 1.5f : 1);
    /* the lamp: a dark socket, lit red when chosen */
    const float lr = 7;
    if (on) {
        glow(dl, kit_art.soft_add, lamp, lr * 3, lr * 3, rgba(255, 58, 42, 0.8f));
        dl->AddCircleFilled(lamp, lr + 2, rgba(11, 11, 11), 20);
        dl->AddCircleFilled(lamp, lr, rgba(255, 58, 42), 20);
        dl->AddCircleFilled(ImVec2(lamp.x - lr * 0.3f, lamp.y - lr * 0.3f), lr * 0.35f, rgba(255, 200, 190, 0.8f), 10);
    } else {
        dl->AddCircleFilled(lamp, lr + 2, rgba(62, 64, 70), 20);
        dl->AddCircleFilled(lamp, lr, rgba(24, 25, 28), 20);
        dl->AddRectFilledMultiColor(ImVec2(lamp.x - lr * 0.6f, lamp.y - lr + 1), ImVec2(lamp.x + lr * 0.6f, lamp.y - lr + 3), rgba(0, 0, 0, 0.6f),
                                    rgba(0, 0, 0, 0.6f), rgba(0, 0, 0, 0), rgba(0, 0, 0, 0));
    }
}

} // namespace launcher
