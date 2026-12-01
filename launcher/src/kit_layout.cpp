#include "kit_layout.h"

#include <algorithm>

namespace launcher {

/* Widths that hold every label at scale s with padding pad, then the room left (avail minus them
 * and the gaps) shared equally, so the plates fill avail. */
static void fill(PlateLayout &l, const std::vector<float> &t, float s, float pad, float avail, float gaps) {
    const size_t n = t.size();
    float used = gaps;
    l.w.resize(n);
    for (size_t i = 0; i < n; i++) used += l.w[i] = t[i] * s + 2 * pad;
    const float extra = avail > used ? (avail - used) / n : 0;
    for (float &w : l.w) w += extra;
}

/* The plates fitted into avail on one line: equal shares when every label fits one, else natural
 * widths plus an equal share of the rest, else less padding, else smaller text (down to min_scale). */
static void fit(PlateLayout &l, const std::vector<float> &t, float avail, const PlateMetrics &m) {
    const size_t n = t.size();
    const float gaps = m.gap * (n > 1 ? n - 1 : 0);
    float sum = 0, widest = 0;
    for (float w : t) sum += w, widest = std::max(widest, w);
    l.scale = 1;
    if ((widest + 2 * m.pad) * n + gaps <= avail) {
        l.w.assign(n, (avail - gaps) / n);
    } else if (sum + 2 * m.pad * n + gaps <= avail) {
        fill(l, t, 1, m.pad, avail, gaps);
    } else if (sum + 2 * m.min_pad * n + gaps <= avail) {
        fill(l, t, 1, (avail - gaps - sum) / (2 * n), avail, gaps);
    } else {
        const float s = sum > 0 ? (avail - gaps - 2 * m.min_pad * n) / sum : 1;
        l.scale = std::max(m.min_scale, std::min(1.0f, s));
        fill(l, t, l.scale, m.min_pad, avail, gaps);
    }
}

PlateLayout plate_layout(const std::vector<float> &text_w, float inline_avail, float row_avail, const PlateMetrics &m) {
    PlateLayout l;
    const size_t n = text_w.size();
    if (n == 0) return l;
    const float gaps = m.gap * (n > 1 ? n - 1 : 0);
    float sum = 0, widest = 0;
    for (float w : text_w) sum += w, widest = std::max(widest, w);
    const float equal = (widest + 2 * m.pad) * n + gaps, natural = sum + 2 * m.pad * n + gaps;
    const bool may_inline = (int)n <= m.max_inline || row_avail <= 0;
    if (may_inline && equal <= inline_avail) {
        l.w.assign(n, widest + 2 * m.pad);
    } else if (may_inline && natural <= inline_avail) {
        l.w.resize(n);
        for (size_t i = 0; i < n; i++) l.w[i] = text_w[i] + 2 * m.pad;
    } else if (row_avail > 0) {
        l.own_row = true;
        fit(l, text_w, row_avail, m);
    } else {
        fit(l, text_w, inline_avail, m);
    }
    l.total = gaps;
    for (float w : l.w) l.total += w;
    return l;
}

LineLayout line_layout(const std::vector<float> &name_w, const std::vector<float> &word_w, float width, const LineMetrics &m) {
    LineLayout l;
    const size_t n = name_w.size();
    if (n == 0) return l;
    const float share = std::max(0.0f, width - 2 * m.pad) / n;
    l.x.resize(n);
    for (size_t i = 0; i < n; i++) l.x[i] = m.pad + (i + 0.5f) * share;
    l.track0 = l.x.front(), l.track1 = l.x.back();
    l.label_w = std::max(0.0f, share - m.label_gap);
    float widest = 0, widest_word = 0;
    for (float w : name_w) widest = std::max(widest, w);
    for (float w : word_w.empty() ? name_w : word_w) widest_word = std::max(widest_word, w);
    const float s = widest > 0 ? l.label_w / widest : 1;
    if (s >= m.min_scale) {
        l.scale = std::min(1.0f, s);
    } else {   /* wrap: the widest word decides the size */
        l.wrap = true;
        const float sw = widest_word > 0 ? l.label_w / widest_word : 1;
        l.scale = std::max(m.floor_scale, std::min(1.0f, sw));
    }
    return l;
}

int card_columns(int n, float avail, float gap, float min_w) {
    if (n <= 1) return n < 0 ? 0 : n;
    return (avail - gap * (n - 1)) / n + 0.01f >= min_w ? n : 1;
}

float line_fill(const LineLayout &l, int current) {
    if (l.x.empty()) return 0;
    if (current < 0) current = 0;
    if (current >= (int)l.x.size()) current = (int)l.x.size() - 1;
    return l.x[current];
}

std::string upper_latin1(const std::string &text) {
    std::string out = text;
    for (size_t i = 0; i < out.size(); i++) {
        unsigned char c = (unsigned char)out[i];
        if (c >= 'a' && c <= 'z') {
            out[i] = (char)(c - 32);
        } else if (c == 0xC3 && i + 1 < out.size()) {   /* U+00C0..U+00FF */
            unsigned char d = (unsigned char)out[i + 1];
            if (d >= 0xA0 && d <= 0xBE && d != 0xB7) out[i + 1] = (char)(d - 0x20); /* à..þ -> À..Þ, not ÷ */
            i++;
        } else if (c >= 0x80) {   /* skip the rest of any other sequence */
            while (i + 1 < out.size() && ((unsigned char)out[i + 1] & 0xC0) == 0x80) i++;
        }
    }
    return out;
}

} // namespace launcher
