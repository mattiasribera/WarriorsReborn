/* Profile -> xbrun command line. The argv is what Play starts (argv[0] is the xbrun binary):
 *   xbrun <disc>/default.xbe <disc> [options]
 * Options at their default are left out, so a default profile runs the bare command. */
#ifndef LAUNCHER_COMMAND_H
#define LAUNCHER_COMMAND_H
#include <string>
#include <vector>
#include "profile.h"

namespace launcher {

std::vector<std::string> build_argv(const Profile &p);
/* With --pad-slot N=KEY for each controller that has a player (pad_slot_args), before the extra
 * args (runtime/src/hle_input.h input_pad_slot_parse). */
std::vector<std::string> build_argv(const Profile &p, const std::vector<ControllerPref> &controllers);
std::vector<std::string> pad_slot_args(const std::vector<ControllerPref> &controllers);

/* The optional smoothed character models: CHARACTERS_HD_DIR next to the launcher. count_wmesh is the
 * number of *.wmesh files in dir (0 when it is missing or empty); add_auto_mesh_pack appends
 * --mesh-pack <dir> when models > 0 and argv has no --mesh-pack yet (a typed one wins). */
extern const char *const CHARACTERS_HD_DIR;
int count_wmesh(const std::string &dir);
void add_auto_mesh_pack(std::vector<std::string> &argv, const std::string &dir, int models);

/* Relief: build_argv adds --normal-maps for Profile::normal_maps; at launch add_relief_pack gives it
 * the RELIEF_PACK_DIR folder next to the game (dir; found = it exists) as the last --texture-pack,
 * after the user's own (typed ones included), unless argv already lists it (dir or the plain name).
 * Without the folder and without it listed, --normal-maps is taken back out: no companion maps, so
 * the flag would do nothing. Nothing happens when argv has no --normal-maps.
 * Then, for Realistic lighting (--char-pbr in argv), add_char_maps_pack with find_char_maps of the
 * folder holding dir (the character maps sit next to the relief pack). */
extern const char *const RELIEF_PACK_DIR;
void add_relief_pack(std::vector<std::string> &argv, const std::string &dir, bool found);
/* Realistic lighting's character maps (_n / _s / _h of the characters' skins): CHAR_MAPS_DIRS[0]
 * (char-maps) next to the game, else CHAR_MAPS_DIRS[1] (char-maps-all, the dist's name).
 * find_char_maps(base): the first of them that is a folder in base, "" for none. */
extern const char *const CHAR_MAPS_DIRS[2];
std::string find_char_maps(const std::string &base);
/* With --char-pbr in argv (build_argv: Profile::char_pbr under char_lighting): the maps folder dir as
 * a --texture-pack before the relief pack (relief: its folder; the first pack holding a map wins),
 * or appended without it, plus --normal-maps (the runtime reads the maps with it) when argv has none.
 * Already listed (dir or a plain CHAR_MAPS_DIRS name): only --normal-maps. Without the folder (dir
 * empty) or with RUNTIME_MAX_TEXTURE_PACKS packs already listed, --char-pbr and the launcher's hair
 * definition (--char-hair --char-hair-shells 0) are taken out instead: realistic lighting needs its
 * maps (the limit case is logged once on stderr). */
enum class CharMapsPack { None, Added, Listed, Missing, Full };
CharMapsPack add_char_maps_pack(std::vector<std::string> &argv, const std::string &dir, const std::string &relief);
/* The PlayStation glyph pack chosen at launch (auto_glyph_pack, xbe_check.h): --texture-pack dir before
 * the first --texture-pack (the first match wins), or appended without one. Nothing when dir is empty,
 * already listed (the ps-* icons' own pack) or the runtime's pack limit is reached. */
void add_glyph_pack(std::vector<std::string> &argv, const std::string &dir);
/* "Run benchmark": the game's --bench with its report file, after the
 * profile's own arguments (the settings being measured). bench_report_name: "bench-<profile>-<stamp>.txt",
 * the profile name reduced to letters, digits, '-' and '_'. */
void add_bench_args(std::vector<std::string> &argv, const std::string &report);
std::string bench_report_name(const std::string &profile, const std::string &stamp);

/* --no-gpu-vertex-programs for a profile left at gpu_vertex_programs = auto on a T0 card (gpu.tier;
 * integrated graphics are always T0) with FSR off: at full resolution their GPU already limits the
 * frame rate, so the world's vertex programs stay on the CPU. With FSR on the card draws fewer
 * pixels and the GPU path wins (an Intel integrated GPU: 10-15 ms of CPU per frame saved), so nothing is added.
 * Nothing either when argv already has either flag (the profile's on/off or a typed one) or for
 * any other tier (the runtime default, on). */
void add_auto_gpu_vertex_programs(std::vector<std::string> &argv, const Profile &p, const GpuDetection &gpu);

/* True for the PlayStation button-icon styles (ps-black, ps-white, ps-color). With a glyph packs
 * folder they come from its pack (glyph_pack_dir); without one the runtime paints them itself from
 * the player's own game files (--button-icons ps-*). */
bool is_ps_icons(const std::string &button_icons);

/* <glyph_packs>/ps-black, /ps-white or /ps-color for the PlayStation button icons; empty for the
 * Xbox icons, an unknown value or no glyph packs folder. */
std::string glyph_pack_dir(const Profile &p);

/* <disc>/default.xbe with the separator style of disc (backslash for Windows paths). */
std::string disc_xbe_path(const std::string &disc);

/* Splits typed extra arguments on whitespace; "..." and '...' group, backslashes are literal
 * (so Windows paths can be typed as they are). */
std::vector<std::string> split_args(const std::string &s);

/* One argument for a POSIX shell / for CommandLineToArgvW (the CreateProcessW command line). */
std::string quote_posix(const std::string &arg);
std::string quote_windows(const std::string &arg);
std::string windows_command_line(const std::vector<std::string> &argv);

/* The command to copy: POSIX sh, or PowerShell on Windows (& "C:\path\TheWarriors.exe" ... when the
 * binary path needs quotes). */
std::string display_command(const std::vector<std::string> &argv, bool windows);

} // namespace launcher
#endif
