/* Game-independent test of the component kit's pure part:
 * option plates never wrap, more than three choices get their own full-width line, a row too
 * short for its plates moves them to their own line, and a line too short for them shrinks the
 * padding and then the text; plus the station band's capitals and (T7, S5) the setup wizard's
 * subway line: stations evenly spread, names that never collide or leave the line. */
#include "../src/kit_layout.h"
#include <cmath>
#include <cstdio>

using namespace launcher;

static int failures;
#define CHECK(cond, ...) do { if (cond) printf("ok   "); else { printf("FAIL "); failures++; } \
                              printf(__VA_ARGS__); printf("\n"); } while (0)

static bool near(float a, float b, float eps = 0.01f) { return std::fabs(a - b) <= eps; }

static float sum_gaps(const PlateLayout &l, const PlateMetrics &m) {
    float s = 0;
    for (float w : l.w) s += w;
    return s + m.gap * (l.w.size() > 1 ? l.w.size() - 1 : 0);
}

/* every label fits inside its plate with at least the least padding */
static bool labels_fit(const PlateLayout &l, const std::vector<float> &t, const PlateMetrics &m) {
    if (l.w.size() != t.size()) return false;
    for (size_t i = 0; i < t.size(); i++)
        if (l.w[i] + 0.01f < t[i] * l.scale + 2 * m.min_pad) return false;
    return true;
}

static void test_inline() {
    PlateMetrics m;
    /* Ventana | Pantalla completa beside the label: equal plates sized by the longer one */
    std::vector<float> t = {60, 140};
    PlateLayout l = plate_layout(t, 500, 900, m);
    CHECK(!l.own_row, "two plates that fit stay beside the label");
    CHECK(l.w.size() == 2 && near(l.w[0], l.w[1]) && near(l.w[0], 140 + 2 * m.pad), "inline plates are equal, sized by the longest label");
    CHECK(near(l.scale, 1), "inline plates keep the text size");
    CHECK(near(l.total, sum_gaps(l, m)) && l.total <= 500, "total %.1f is the plates and gaps, within the column", l.total);

    /* three plates: equal widths do not fit, natural widths do */
    t = {40, 40, 200};
    l = plate_layout(t, 72 + 72 + 232 + 12 + 10, 900, m);
    CHECK(!l.own_row, "three plates that fit at natural width stay inline");
    CHECK(near(l.w[0], 72) && near(l.w[2], 232), "they take their natural widths (%.1f, %.1f)", l.w[0], l.w[2]);
}

static void test_own_row() {
    PlateMetrics m;
    /* four short choices would fit beside the label, but more than three get their own line */
    std::vector<float> t = {20, 20, 20, 20};
    PlateLayout l = plate_layout(t, 900, 700, m);
    CHECK(l.own_row, "four choices get their own full-width line");
    CHECK(near(l.total, 700), "plates on their own line fill it (%.1f)", l.total);
    CHECK(near(l.w[0], l.w[3]), "short labels share the line equally");

    /* two long choices that do not fit beside the label move under it */
    t = {150, 260};
    l = plate_layout(t, 300, 700, m);
    CHECK(l.own_row, "two plates too wide for the column get their own line");
    CHECK(near(l.total, 700) && near(l.scale, 1), "and fill it at full text size");
    CHECK(labels_fit(l, t, m), "each label fits its plate");

    /* unequal labels: equal shares too small for the long one, natural widths plus equal extra */
    t = {40, 40, 40, 300};
    l = plate_layout(t, 300, 700, m);
    CHECK(l.own_row && near(l.total, 700), "unequal plates fill the line");
    CHECK(l.w[3] >= 300 + 2 * m.pad && near(l.w[0], l.w[1]), "the long label keeps its padding, the short ones share the rest");
}

static void test_shrink() {
    PlateMetrics m;
    /* five long names in a narrow window: the padding shrinks first */
    std::vector<float> t = {100, 100, 100, 100, 100};
    const float row = 500 + 4 * m.gap + 5 * 2 * 10; /* room for a padding of 10 */
    PlateLayout l = plate_layout(t, 200, row, m);
    CHECK(l.own_row && near(l.scale, 1), "the padding shrinks before the text");
    CHECK(near(l.total, row) && labels_fit(l, t, m), "one line, filled, every label fits (%.1f of %.1f)", l.total, row);

    /* shorter still: the text gets smaller, never a second line */
    const float tight = 480;
    l = plate_layout(t, 200, tight, m);
    CHECK(l.scale < 1 && l.scale >= m.min_scale, "the text scales down (%.3f)", l.scale);
    CHECK(l.total <= tight + 0.01f && labels_fit(l, t, m), "still one line within the row (%.1f), every label fits", l.total);

    /* far too short: the text stops at the smallest scale (the line then overflows, it never wraps) */
    l = plate_layout(t, 100, 150, m);
    CHECK(near(l.scale, m.min_scale), "the text never goes below %.2f (%.3f)", m.min_scale, l.scale);
    CHECK(l.w.size() == 5 && labels_fit(l, t, m), "all five plates on the one line");

    /* no full line to move to (a filter beside buttons): inline and shrunk to fit */
    t = {80, 80, 80};
    l = plate_layout(t, 240, 0, m);
    CHECK(!l.own_row, "without a full line the plates stay inline");
    CHECK(l.total <= 240.01f && labels_fit(l, t, m), "and shrink to the room they have (%.1f)", l.total);
}

/* every name's room lies inside the line and neighbours keep at least label_gap between them */
static bool names_apart(const LineLayout &l, float width, const LineMetrics &m) {
    for (size_t i = 0; i < l.x.size(); i++) {
        const float a = l.x[i] - l.label_w / 2, b = l.x[i] + l.label_w / 2;
        if (a < -0.01f || b > width + 0.01f) return false;
        if (i + 1 < l.x.size() && l.x[i + 1] - l.label_w / 2 - b < m.label_gap - 0.01f) return false;
    }
    return true;
}

static void test_line() {
    LineMetrics m;
    /* the wizard: four steps and the end station on a roomy line */
    std::vector<float> names = {110, 95, 52, 54, 98};
    LineLayout l = line_layout(names, {}, 800, m);
    CHECK(l.x.size() == 5, "one centre per station (%zu)", l.x.size());
    if (l.x.size() == 5) {
        const float share = (800 - 2 * m.pad) / 5;
        bool even = true;
        for (int i = 0; i < 5; i++) even &= near(l.x[i], m.pad + (i + 0.5f) * share);
        CHECK(even, "stations sit at the middle of equal shares of the line");
        CHECK(near(l.x[0] + l.x[4], 800), "and the line is symmetric");
        CHECK(near(l.track0, l.x[0]) && near(l.track1, l.x[4]), "the track runs from the first station to the last");
        CHECK(near(line_fill(l, 0), l.x[0]) && near(line_fill(l, 2), l.x[2]), "the lit track ends at the current station");
        CHECK(near(line_fill(l, 9), l.x[4]) && near(line_fill(l, -1), l.x[0]), "the lit track never leaves the stations");
    }
    CHECK(near(l.scale, 1) && !l.wrap, "names that fit keep their size and one line");
    CHECK(names_apart(l, 800, m), "names stay apart and on the line (room %.1f)", l.label_w);

    /* the smallest window: names a little too wide get smaller text, not a second line */
    l = line_layout(names, {}, 560, m);
    CHECK(!l.wrap && l.scale < 1 && l.scale >= m.min_scale, "slightly too wide: smaller text (scale %.2f)", l.scale);
    CHECK(110 * l.scale <= l.label_w + 0.01f, "the widest name fits its room at that scale");
    CHECK(names_apart(l, 560, m), "names stay apart and on the line");

    /* much too narrow: names wrap with their widest word fitting */
    std::vector<float> words = {62, 40, 52, 54, 40};
    l = line_layout(names, words, 420, m);
    CHECK(l.wrap, "far too wide: names wrap");
    CHECK(62 * l.scale <= l.label_w + 0.01f && l.scale >= m.floor_scale, "the widest word fits (scale %.2f, room %.1f)", l.scale, l.label_w);
    CHECK(names_apart(l, 420, m), "names stay apart and on the line");

    /* a word wider than any room: the text stops shrinking at floor_scale */
    l = line_layout({300}, {300}, 100, m);
    CHECK(l.x.size() == 1 && near(l.x[0], 50), "one station sits in the middle");
    CHECK(near(l.scale, m.floor_scale), "the text never goes below floor_scale (%.2f)", l.scale);

    l = line_layout({}, {}, 500, m);
    CHECK(l.x.empty() && near(line_fill(l, 0), 0), "no stations: nothing to place");
}

static void test_cards() {
    /* six presets in a wide card: side by side */
    CHECK(card_columns(6, 6 * 200 + 5 * 8, 8, 190) == 6, "cards side by side while each gets min_w");
    CHECK(card_columns(6, 6 * 190 + 5 * 8, 8, 190) == 6, "exactly min_w still fits");
    /* the smallest window: one per line instead of slivers */
    CHECK(card_columns(6, 570, 8, 190) == 1, "too narrow: one card per line");
    CHECK(card_columns(1, 100, 8, 190) == 1, "a single card is always one column");
    CHECK(card_columns(0, 500, 8, 190) == 0, "no cards, no columns");
}

static void test_upper() {
    CHECK(upper_latin1("Pantalla") == "PANTALLA", "ASCII capitals");
    CHECK(upper_latin1("Écran et réglages") == "ÉCRAN ET RÉGLAGES", "Latin-1 accents: \xc3\xa9 -> \xc3\x89");
    CHECK(upper_latin1("Año") == "AÑO", "\xc3\xb1 -> \xc3\x91");
    CHECK(upper_latin1("Größe") == "GRÖßE", "\xc3\x9f has no single capital and stays");
    CHECK(upper_latin1("a\xc3\xb7" "b") == "A\xc3\xb7" "B", "the division sign is not a letter");
    CHECK(upper_latin1("\xe2\x80\x94x") == "\xe2\x80\x94X", "other UTF-8 is left alone");
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    test_inline();
    test_own_row();
    test_shrink();
    test_upper();
    test_line();
    test_cards();
    if (failures) printf("%d check(s) failed\n", failures);
    else printf("all kit layout checks passed\n");
    return failures ? 1 : 0;
}
