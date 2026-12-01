/* The launcher's component kit: the inner pages' pieces drawn
 * as a New York subway at night. Station-name bands for page titles, riveted steel panels, option
 * plates (the chosen one sprayed red), sodium indicator-lamp toggles, recessed fields, red and
 * keycap buttons, and the night behind the pages. Drawing only: the widgets that use them (and
 * what they change) stay in gui.cpp; the pure layout rules are in kit_layout.h. */
#ifndef LAUNCHER_KIT_H
#define LAUNCHER_KIT_H
#include <cstdint>
#include "imgui.h"

namespace launcher {

/* Soft round light textures (gui.h HomeArt::soft and soft_add), set once a frame by app_draw; the
 * kit draws without glows while they are 0. */
struct KitArt {
    uint64_t soft = 0, soft_add = 0;
};
extern KitArt kit_art;

/* text with extra spacing between its letters (UTF-8); returns its width. dl may be null (measure). */
float kit_spaced_text(ImDrawList *dl, ImFont *f, float size, ImVec2 p, ImU32 c, const char *text, float spacing);

/* The night behind a page from a to b: the sky's dark gradient and a sodium street lamp's glow at
 * the top right. */
void kit_night(ImDrawList *dl, ImVec2 a, ImVec2 b);

/* A page title as a subway station's name band on a tile border, w wide at a: the name in capitals
 * on the left, the subtitle (may be null) right-aligned beside it, or under it when the band is too
 * narrow. Returns the band's height; dl null only measures. */
float kit_station_band(ImDrawList *dl, ImVec2 a, float w, const char *title, const char *subtitle);

/* A steel panel from a to b: brushed dark steel, a lit top edge and a rivet in each corner. */
void kit_steel_panel(ImDrawList *dl, ImVec2 a, ImVec2 b);

/* One option plate from a to b with its label at text scale; the chosen one is sprayed red. */
void kit_plate(ImDrawList *dl, ImVec2 a, ImVec2 b, const char *label, float scale, bool on, bool hovered, bool held);

/* An on/off switch from a to b: a steel track with a knob that lights as a sodium lamp when on. */
void kit_lamp_toggle(ImDrawList *dl, ImVec2 a, ImVec2 b, bool on, bool hovered);

/* The inner shadow of a recessed field from a to b (drawn over the field's fill). */
void kit_recess(ImDrawList *dl, ImVec2 a, ImVec2 b, float rounding);

/* A red spray button's slab from a to b (its label is drawn by the button over it); a disabled one
 * is plain steel, so its label (kitcol::slab_off_text) stays readable. */
void kit_red_slab(ImDrawList *dl, ImVec2 a, ImVec2 b, bool enabled);

/* A key binding's slot from a to b: a dark recess; lit while hovered or waiting for a key. */
void kit_key_well(ImDrawList *dl, ImVec2 a, ImVec2 b, bool hovered, bool capturing);

/* A keycap from p to q (its depth is drawn under it); its label is drawn over it by the caller. */
void kit_keycap(ImDrawList *dl, ImVec2 p, ImVec2 q);

/* The setup wizard's route strip (S5) at a, w wide: n stations on a subway line, the last one the
 * end station. Stations before `current` are passed (filled cream), the current one is lit red, the
 * ones after it hollow; the track is lit up to the current station. The end station shows end_art
 * (the wheel from the player's game, 0 for a drawn wheel), dim until current reaches it. Names
 * are placed by kit_layout.h line_layout. Returns the strip's height; dl null only measures. */
float kit_subway_line(ImDrawList *dl, ImVec2 a, float w, const char *const *names, int n, int current, uint64_t end_art);

/* A big choice (an option card) from a to b: a steel plate with an indicator lamp centred on lamp
 * that lights red when chosen; its texts are drawn over it by the caller. */
void kit_choice_plate(ImDrawList *dl, ImVec2 a, ImVec2 b, ImVec2 lamp, bool on, bool hovered, bool focused);

namespace kitcol {
/* The kit's own inks: keycap text, the empty slot's plus, the brass of sub-headings and the line
 * between settings rows. */
extern const ImVec4 key_ink, key_empty, brass, row_line, plate_text, slab_off_text;
}

} // namespace launcher
#endif
