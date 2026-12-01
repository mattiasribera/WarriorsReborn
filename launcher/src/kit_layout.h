/* The pure part of the launcher's component kit (kit.h), kept out
 * of the GUI so kit_layout_test can pin it: how a row of option plates is laid out, and the
 * capitals of a station band's name. */
#ifndef LAUNCHER_KIT_LAYOUT_H
#define LAUNCHER_KIT_LAYOUT_H
#include <string>
#include <vector>

namespace launcher {

/* Option plates: one steel plate per choice, always on one line (they never wrap). */
struct PlateMetrics {
    float pad = 16;        /* text to plate edge, each side */
    float min_pad = 6;     /* the least padding before the text gets smaller */
    float gap = 6;         /* between two plates */
    int max_inline = 3;    /* more choices than this always get their own full-width line */
    float min_scale = 0.7f; /* the smallest text scale */
};

struct PlateLayout {
    bool own_row = false;   /* on their own full-width line under the row's label */
    float scale = 1;        /* the labels' text scale (below 1 only when even the full line is short) */
    std::vector<float> w;   /* each plate's width */
    float total = 0;        /* the plates and the gaps between them */
};

/* text_w: the labels' widths at scale 1. inline_avail: the room beside the label (the control
 * column); row_avail: the full line under the label, or 0 where there is none (the plates then
 * stay inline and shrink to fit). Inline plates have equal widths when that fits (else their
 * natural widths); plates on their own line fill it. */
PlateLayout plate_layout(const std::vector<float> &text_w, float inline_avail, float row_avail,
                         const PlateMetrics &m = PlateMetrics());

/* A route strip (the setup wizard's subway line): n stations spread over a line `width` wide, each
 * in an equal share of it (inset by pad on both sides), its name centred under it. A name gets at
 * most its share less label_gap, so two names never touch and none leaves the line: names that do
 * not fit get smaller text (down to min_scale), then wrap onto more lines with their widest word
 * fitting (the text shrinks further only when even one word does not fit). */
struct LineMetrics {
    float pad = 18;         /* the line's inset from each side */
    float label_gap = 10;   /* the least room between two neighbouring names */
    float min_scale = 0.8f; /* the smallest text scale before names wrap */
    float floor_scale = 0.55f; /* never smaller than this, even for a word that does not fit */
};

struct LineLayout {
    std::vector<float> x;    /* each station's centre, from the line's left edge */
    float track0 = 0, track1 = 0; /* the track's ends: the first and the last station's centre */
    float label_w = 0;       /* the room each name gets, centred under its station */
    float scale = 1;         /* the names' text scale */
    bool wrap = false;       /* names wrap at label_w */
};

/* name_w: each name's width at scale 1; word_w: the widest word of each name at scale 1 (may be
 * empty: then the names' widths are used). */
LineLayout line_layout(const std::vector<float> &name_w, const std::vector<float> &word_w, float width,
                       const LineMetrics &m = LineMetrics());

/* Where the lit part of the track ends with station `current` reached: its centre (clamped to the
 * stations; the first station's centre for an empty fill). */
float line_fill(const LineLayout &l, int current);

/* Big choice cards (the presets): side by side while each gets at least min_w of avail (gap
 * between two), else one per line, full width, as the prototype stacks them. Returns the number of
 * columns: n or 1 (0 for no cards). */
int card_columns(int n, float avail, float gap, float min_w);

/* text in capitals (UTF-8): ASCII and the Latin-1 letters (é -> É, ñ -> Ñ); other text unchanged. */
std::string upper_latin1(const std::string &text);

} // namespace launcher
#endif
