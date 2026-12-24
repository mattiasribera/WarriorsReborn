#include "gui.h"
#include "autostart.h"
#include "command.h"
#include "home_scene.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "i18n.h"
#include "imgui_stdlib.h"
#include "kit.h"
#include "kit_layout.h"
#include "theme.h"
#include "uirules.h"
#include "uiscale.h"
#include "vram.h"
#include <map>
#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace launcher {

#ifdef _WIN32
#define GAME_EXE_NAME "TheWarriors.exe"
static const bool WINDOWS_HOST = true;
#else
#define GAME_EXE_NAME "xbrun"
static const bool WINDOWS_HOST = false;
#endif

static const double CHECK_PERIOD = 2.0; /* seconds between re-checks of the game copy */

/* ---- Pages ---- */

static const char *const PAGE_KEYS[] = {"home", "display", "game", "controls", "mods", "options"};
static const S PAGE_NAMES[] = {S::page_home, S::page_display, S::page_game, S::page_controls, S::page_mods, S::page_options};
/* The launcher v2 pages (an older last_page, and --capture names), mapped to the page that has
 * their settings now. */
static const struct {
    const char *key;
    Page page;
} OLD_PAGE_KEYS[] = {
    {"play", Page::Home}, {"graphics", Page::Display}, {"hud", Page::Display},
    {"gameplay", Page::Game}, {"setup", Page::Game}, {"advanced", Page::Options},
};

const char *page_key(Page page) { return PAGE_KEYS[(int)page]; }

bool page_from_key(const std::string &key, Page &out) {
    for (int i = 0; i < (int)Page::Count; i++)
        if (key == PAGE_KEYS[i]) return out = (Page)i, true;
    for (const auto &o : OLD_PAGE_KEYS)
        if (key == o.key) return out = o.page, true;
    return false;
}

/* ---- State ---- */

void app_load(App &app, const std::string &ini_path, const std::string &log_dir) {
    app.ini_path = ini_path;
    app.log_dir = log_dir;
    app.file = ProfileFile();
    app.warnings.clear();
    std::string err;
    bool existed = is_file(ini_path);
    if (existed && !load_ini(ini_path, app.file, &app.warnings, &err)) app.message = err;
    if (app.file.profiles.empty()) { /* first run: only here, saved profiles are never changed */
        /* The game next to the launcher, or one folder up for a launcher/ subfolder; in the
         * AppImage the one inside the image, and the packs in its data folder. */
        std::string dir = path_dir(ini_path), xbrun = first_run_game_exe(dir, exe_dir(), WINDOWS_HOST);
        std::string data = data_dir_env();
        app_detect_gpu(app);
        Profile p = recommended_profile(!data.empty() ? data : xbrun.empty() ? dir : path_dir(xbrun), app.gpu_preset);
        p.xbrun = xbrun;
        app.gpu_profile = p.name;
        app.file.profiles.push_back(p);
    }
    /* The AppImage: a saved game program that is not found (a Windows copy's, an earlier mount's)
     * takes the one inside the image, which the user cannot choose (#9). */
    for (Profile &p : app.file.profiles) adopt_bundled_xbrun(p, exe_dir(), WINDOWS_HOST);
    /* #14: a game program set to the launcher itself starts the launcher again on Play; take the
     * game program next to it when there is one (else the Game page says what to choose). */
    for (Profile &p : app.file.profiles) repair_launcher_as_game(p, exe_dir(), WINDOWS_HOST);
    /* Portable folders (#9): paths inside the launcher's or the game's folder are shown and saved
     * relative to it, so the folder keeps working when it is moved (another drive, user or PC). */
    for (Profile &p : app.file.profiles) make_paths_portable(p, WINDOWS_HOST);
    if (!existed) app.file.settings.setup_done = 0;
    set_ui_lang(lang_from_setting(app.file.settings.ui_language));
    int i = app_find(app, app.file.selected);
    app.selected = i < 0 ? 0 : i;
    app.check = check_copy(*app_profile(app));
    app.check_time = -1;
    if (!page_from_key(app.file.settings.last_page, app.page)) app.page = Page::Home;
    /* An older launcher's file has no setup state: the wizard only when the game is not ready. */
    int done = app.file.settings.setup_done;
    app.wizard = done == 0 || (done < 0 && !app.check.ready());
    app.wizard_step = 0;
    /* A copy that already works was chosen as a folder; otherwise offer the disc image first. */
    app.iso.use_folder = app.check.disc_ok && app.check.xbe.status == XbeStatus::Ok;
}

void app_gpu_start(App &app) {
    if (app.gpu_job.started()) return;
    builtin_gpu_tiers(); /* loaded here: the worker's choose_gpu only reads it */
    app.gpu_job.start([](const std::atomic<bool> &) {
        GpuProbe probe;
        probe.adapters = probe_gpus(&probe.vulkan);
        return probe;
    });
    if (app.sync_jobs) app.gpu_job.wait();
}

/* The probe's adapters in app.gpu, its Vulkan flag (unless a capture pinned one) and the stored
 * detection. */
static void gpu_apply(App &app) {
    app.gpu = choose_gpu(app.gpu_job.get().adapters);
    app.vulkan_driver = vulkan_driver_after_probe(app.vulkan_driver, app.gpu_job.get());
    /* The stored detection is worked out again only for another card, driver or tier table. It is
     * saved with the file's next save (no write of its own: a first run writes nothing before the
     * wizard). */
    refresh_gpu_detection(app.file.settings.gpu, app.gpu, builtin_gpu_tiers());
    app.gpu_preset = app.file.settings.gpu.id.empty() ? preset_for_choice(app.gpu) : gpu_detected_preset(app.file.settings.gpu);
    app.gpu_probed = true;
}

bool app_gpu_ready(App &app) {
    if (app.gpu_probed) return true;
    app_gpu_start(app);
    if (app.gpu_job.ready()) gpu_apply(app);
    return app.gpu_probed;
}

void app_detect_gpu(App &app) {
    if (app.gpu_probed) return;
    app_gpu_start(app);
    app.gpu_job.wait();
    gpu_apply(app);
}

std::string gpu_detected_note(App &app) {
    if (!app_gpu_ready(app)) return tr(S::gpu_detecting);
    return gpu_detected_line(app.file.settings.gpu);
}

std::string auto_preset_note(const App &app, const Profile &p) {
    if (!app.gpu_probed || p.name != app.gpu_profile || detect_preset(p) != app.gpu_preset) return "";
    return gpu_reason(app.gpu, app.gpu_preset);
}

bool app_save(App &app) {
    app.dirty = false;
    if (app.read_only) return true;
    app.file.selected = app_profile(app)->name;
    app.file.settings.last_page = page_key(app.page);
    std::string err;
    /* Picked or typed paths inside the folder are saved relative (#9); the copy leaves the fields
     * being edited as they are. */
    ProfileFile out = app.file;
    for (Profile &p : out.profiles) make_paths_portable(p, WINDOWS_HOST);
    bool ok = save_ini(app.ini_path, out, &err);
    if (!ok) app.message = err;
    return ok;
}

Profile *app_profile(App &app) { return &app.file.profiles[app.selected]; }

int app_find(const App &app, const std::string &name) {
    for (size_t i = 0; i < app.file.profiles.size(); i++)
        if (app.file.profiles[i].name == name) return (int)i;
    return -1;
}

std::vector<std::string> launch_argv(const App &app, const Profile &p) {
    bool playstation = false;
    for (const PadView &v : app.pads) playstation |= v.playstation;
    return game_launch_argv(p, app.file.controllers, app.file.settings.gpu, playstation, path_dir(app.ini_path));
}

/* A profile name as a file name part. */
static std::string file_safe(const std::string &name) {
    std::string s;
    for (char c : name) s += (isalnum((unsigned char)c) || c == '-' || c == '_') ? c : '_';
    return s.empty() ? "profile" : s;
}

/* ---- Save backups ---- */

static std::string from_install(App &app, const std::string &path);

std::string app_save_dir(App &app) {
    const Profile &p = *app_profile(app);
    return save_folder(from_install(app, p.hdd.empty() ? "hdd" : p.hdd)); /* the runtime's default --hdd */
}

std::string app_backup_root(App &app) {
    std::string data = user_data_dir();
    return data.empty() ? "" : backup_root(data, app_save_dir(app));
}

std::string app_mods_backup_root(App &app) {
    const Profile &p = *app_profile(app);
    return mods_backup_root(from_install(app, p.hdd.empty() ? "hdd" : p.hdd));
}

/* Before PLAY: backs up the save (unless unchanged); the outcome goes to the Options page and a
 * line for the log. A failure never keeps the game from starting. */
static std::string backup_before_play(App &app) {
    BackupState &b = app.backups;
    std::string root = app_backup_root(app), made, err;
    b.listed = -1;
    if (root.empty()) return "# save backup: no user data folder\n";
    BackupResult r = backup_save(app_save_dir(app), root, timestamp(), app.file.settings.backup_count, "play", false, &made, &err);
    b.notice_warn = r == BackupResult::Failed;
    switch (r) {
    case BackupResult::Done:
        b.notice = trf(S::backup_done, backup_date(made.substr(made.find_last_of("/\\") + 1)).c_str());
        return "# save backup: made " + made.substr(made.find_last_of("/\\") + 1) + "\n";
    case BackupResult::Unchanged: b.notice = tr(S::backup_unchanged); return "# save backup: unchanged\n";
    case BackupResult::NoSave: b.notice.clear(); return "# save backup: no save yet\n";
    default: b.notice = trf(S::backup_failed, err.c_str()); return "# save backup: failed: " + err + "\n";
    }
}

/* The enabled mods' assets.ini builds due before this launch (mods.h): started on a worker (PLAY
 * shows the progress; app_draw starts the game when it is done), or built here with
 * mod_prep_sync. False when none is due: launch now. */
static bool start_mod_prep(App &app, bool bench) {
    const Profile &p = *app_profile(app);
    const std::string dir = mods_path(p);
    if (dir.empty() || !is_dir(dir)) return false;
    auto prep = std::make_unique<App::ModPrep>();
    prep->disc = from_install(app, p.disc);
    prep->hdd = from_install(app, p.hdd.empty() ? "hdd" : p.hdd);
    prep->jobs = mods_assets_due(mods_scan(dir), mods_enabled(p), dir, prep->disc, prep->hdd);
    if (prep->jobs.empty()) return false;
    prep->bench = bench;
    App::ModPrep *pp = prep.get();
    auto work = [pp](const std::atomic<bool> &cancel) {
        std::vector<ModAssetsResult> out;
        for (size_t i = 0; i < pp->jobs.size() && !cancel; i++) {
            pp->at = (int)i;
            out.push_back(mods_assets_build(pp->jobs[i], pp->disc, pp->hdd));
        }
        pp->at = (int)pp->jobs.size();
        return out;
    };
    if (app.mod_prep_sync) {
        std::atomic<bool> no(false);
        for (const ModAssetsResult &r : work(no)) {
            if (r.ok) app.mod_assets_errors.erase(r.id);
            else app.mod_assets_errors[r.id] = r.error, fprintf(stderr, "[modassets] %s: %s\n", r.id.c_str(), r.error.c_str());
        }
        return false;
    }
    app.mod_prep = std::move(prep);
    app.mod_prep->work.start(work);
    return true;
}

static std::string install_dir(App &app);

static bool app_launch(App &app, bool bench, std::string *err, bool no_mods = false, bool assets_ready = false) {
    if (app.child.running) {
        if (err) *err = tr(S::err_running);
        return false;
    }
    if (app.mod_prep) return true;   /* already preparing: the game starts when it is done */
    if (!no_mods && !assets_ready && start_mod_prep(app, bench)) return true;
    const Profile &p = *app_profile(app);
    std::vector<std::string> argv = launch_argv(app, p);
    if (no_mods) argv.push_back("--no-mods");   /* wins over --mod (runtime/src/hle_mods.h) */
    const bool relaunch = app.relaunch;
    app.relaunch = false;
    if (relaunch) add_skip_intro(argv);   /* the in-game "restart now": straight to the title */
    if (!make_dir(app.log_dir)) {
        if (err) *err = trf(S::err_cannot_create, app.log_dir.c_str());
        return false;
    }
    const std::string stamp = timestamp();
    if (bench) {
        app.bench_path = path_join(app.log_dir, bench_report_name(p.name, stamp));
        app.bench_text.clear();
        add_bench_args(argv, app.bench_path);
    }
    app.log_path = path_join(app.log_dir, file_safe(p.name) + "-" + stamp + ".log");
    std::string head = "# warriors-launcher: " + display_command(argv, WINDOWS_HOST) + "\n";
    if (app.file.settings.backup_saves) head += backup_before_play(app);
    /* the in-game settings menu (settings_sync.h): where its changes go, the presets, the language */
    const bool waits = !(app.file.settings.close_on_start && !bench);
    write_file(presets_path_for(app.ini_path), presets_text(install_dir(app)));
    apply_env(sync_env(app.ini_path, p.name, lang_key(ui_lang()), waits));
    if (relaunch) head += "# in-game settings: restart requested, relaunched with --skip-intro\n";
    write_file(app.log_path, head);
    /* the game inherits the lock, so it stays held after this launcher closes (platform.h GameLock);
     * another launcher's game holding it does not stop PLAY */
    game_lock_release(app.game_lock);
    game_lock_acquire(app.game_lock, game_lock_name());
    if (!child_spawn(app.child, argv, game_dir(p), app.log_path, err)) {
        game_lock_release(app.game_lock);
        return false;
    }
    game_lock_keep_private(app.game_lock);
    app.run_watch = true;
    app.run_start = sync_clock();
    app.launched = true;
    app.run_profile = p.name;
    app.file.settings.last_log = app.log_path;
    app.dirty = true;
    app.bench_pending = bench;
    if (app.file.settings.close_on_start && !bench) app.quit = true;   /* the benchmark's report is shown here */
    return true;
}

bool app_play(App &app, std::string *err) { return app_launch(app, false, err); }

void app_sync_startup(App &app) {
    if (app.read_only) return;
    std::string note;
    if (sync_merge_and_save(app.file, app.ini_path, &note) != SyncMerge::None) app.sync_note = note;
}

bool app_after_exit(App &app, std::string *err) {
    app.run_watch = false;
    game_lock_release(app.game_lock);
    const double ran = sync_clock() - app.run_start;
    app.sync_note.clear();
    for (Profile &p : app.file.profiles) make_paths_portable(p, WINDOWS_HOST);   /* saved relative, as app_save does */
    if (!app.read_only) sync_merge_and_save(app.file, app.ini_path, &app.sync_note);
    if (!app.restart.after_exit(app.child.exit_code, ran)) return false;
    const int i = app_find(app, app.run_profile);
    if (i < 0) return false;
    app.selected = i;
    app.relaunch = true;
    return app_play(app, err);
}
bool app_play_no_mods(App &app, std::string *err) { return app_launch(app, false, err, true); }
bool app_bench(App &app, std::string *err) { return app_launch(app, true, err); }

/* The install folder the presets look for packs in: next to the game executable (the data folder
 * in the AppImage). */
static std::string install_dir(App &app) {
    std::string xbrun = xbrun_path(*app_profile(app));
    return !data_dir_env().empty() || !xbrun.empty() ? game_dir(*app_profile(app)) : path_dir(app.ini_path);
}

/* A profile path as the game sees it: relative paths are relative to the game's folder. */
static std::string from_install(App &app, const std::string &path) {
    return is_absolute_path(path) ? path : path_join(install_dir(app), path);
}

/* ---- Plain-language status ---- */

static std::string xbe_plain(const XbeCheck &x) {
    switch (x.status) {
    case XbeStatus::Ok: return tr(S::xbe_found);
    case XbeStatus::Missing: return tr(S::xbe_missing);
    case XbeStatus::Unreadable: return tr(S::xbe_unreadable);
    case XbeStatus::NotXbe: return tr(S::xbe_not_xbe);
    case XbeStatus::WrongTitle: return trf(S::xbe_other, x.title.c_str());
    }
    return "";
}

/* What keeps the profile from playing: a short headline for Home and the sidebar, the detail
 * under it, and the button that opens the page that fixes it. Empty headline = ready. */
struct Problem {
    std::string headline, detail, action;
    Page page = Page::Game;
};

static Problem copy_problem(const CopyCheck &c) {
    const char *NOT_FOUND = tr(S::files_not_found), *INSTALL = tr(S::install_game), *FIX = tr(S::fix_game_page);
    if (c.xbrun_is_launcher) return {tr(S::exe_is_launcher_head), trf(S::exe_is_launcher, GAME_EXE_NAME), tr(S::choose_program), Page::Game};
    if (!c.xbrun_ok) return {NOT_FOUND, trf(S::cannot_find_exe, GAME_EXE_NAME), tr(S::choose_program), Page::Game};
    if (!c.disc_ok)
        return {NOT_FOUND, tr(S::install_detail), INSTALL, Page::Game};
    if (c.xbe.status != XbeStatus::Ok) return {NOT_FOUND, xbe_plain(c.xbe), INSTALL, Page::Game};
    if (!c.hdd_ok) return {tr(S::save_not_found), tr(S::save_not_exist), FIX, Page::Game};
    if (!c.texpack_ok) return {tr(S::texpack_not_found), tr(S::texpack_not_exist), FIX, Page::Game};
    if (!c.sndpack_ok) return {tr(S::sndpack_not_found), tr(S::sndpack_not_exist), FIX, Page::Game};
    if (!c.input_ok) return {tr(S::keymap_not_found), tr(S::keymap_not_exist), tr(S::fix_options), Page::Options};
    return {};
}

/* ---- Layout helpers ---- */

static const float LABEL_W = 236, CONTROL_W = 280;
static const float TAA_SHARPNESS_SHOWN = 0.5f; /* the TAA sharpness slider while the profile leaves it to the runtime (runtime/src/taa.h) */
/* The sidebar's width and the rows' label column: roomy at the default window, narrower when the
 * window is narrow in logical pixels (a small screen at a large interface size; app_draw, begin_rows). */
static float SIDEBAR_W = 240, ROW_LABEL_W = 330;

static ImU32 u32(const ImVec4 &c, float alpha = 1) { return ImGui::GetColorU32(ImVec4(c.x, c.y, c.z, c.w * alpha)); }

static void hint(const char *text, float indent = LABEL_W) {
    if (indent > 0) ImGui::SetCursorPosX(indent);
    ImGui::PushFont(fonts.hint);
    ImGui::PushStyleColor(ImGuiCol_Text, col::dim);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    ImGui::PopFont();
    if (indent > 0) ImGui::Dummy(ImVec2(0, 4)); /* a little air between form rows */
}

static void colored_line(const ImVec4 &c, const std::string &text, ImFont *font = nullptr) {
    if (font) ImGui::PushFont(font);
    ImGui::PushStyleColor(ImGuiCol_Text, c);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    if (font) ImGui::PopFont();
}

/* A field's label in the left column; the control follows on the same line. */
static void label(const char *text) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(text);
    ImGui::SameLine(LABEL_W);
}


/* Puts the next text (text) beside the last field, or under it at the fields' column when it would
 * be cut off at the window's edge (a small window). */
static void beside_field(const char *text) {
    const float tw = ImGui::CalcTextSize(text).x, sp = ImGui::GetStyle().ItemSpacing.x;
    const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    if (ImGui::GetItemRectMax().x + sp + tw <= right) ImGui::SameLine();
    else ImGui::SetCursorPosX(LABEL_W);
}

static void status_tag(bool ok, const std::string &good, const std::string &bad) {
    beside_field((ok ? good : bad).c_str());
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(ok ? col::good : col::bad, "%s", ok ? good.c_str() : bad.c_str());
}

/* The page's title as a subway station's name band (kit_station_band). */
static void page_title(const char *title, const char *subtitle) {
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = kit_station_band(ImGui::GetWindowDrawList(), a, w, title, subtitle);
    ImGui::Dummy(ImVec2(w, h));
    ImGui::Dummy(ImVec2(0, 8));
}

/* A card: a riveted steel panel (kit_steel_panel) sized to what it holds, with an optional title. */
static void begin_card(const char *id, const char *title, ImVec2 padding = ImVec2(24, 20)) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0)); /* the steel is drawn below */
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 5);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, padding);
    ImGui::BeginChild(id, ImVec2(0, 0), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
    const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize(); /* its size as last laid out */
    if (ws.y > 1) kit_steel_panel(ImGui::GetWindowDrawList(), wp, ImVec2(wp.x + ws.x, wp.y + ws.y));
    if (title) {
        ImGui::PushFont(fonts.nav);
        ImGui::PushStyleColor(ImGuiCol_Text, col::ink);
        ImGui::TextUnformatted(title);
        ImGui::PopStyleColor();
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0, 2));
    }
}

static void end_card() {
    ImGui::EndChild();
    ImGui::Dummy(ImVec2(0, 10));
}

/* choice_card's layout: the title at CARD_TITLE_Y, the description (hint font) CARD_DESC_GAP under
 * the title's line(s), both wrapped CARD_TEXT_X + CARD_PAD_R narrower than the card, and CARD_PAD_B
 * under it. Texts differ by language, window width and interface size, so they are measured. */
static const float CARD_TITLE_Y = 15, CARD_DESC_GAP = 29, CARD_TEXT_X = 44, CARD_PAD_R = 16, CARD_PAD_B = 16;

struct CardText {
    float wrap;       /* the description's width */
    float title_wrap; /* the title's wrap width (0: one line) */
    float title_size; /* the title's font size: below the nav font's for one word wider than a narrow card */
    float desc_y;     /* the description's top, from the card's top */
    float h;          /* the height the card needs */
};

static CardText card_text(const char *title, const char *desc, float w, bool badge) {
    CardText t;
    t.wrap = std::max(1.0f, w - CARD_TEXT_X - CARD_PAD_R);
    t.title_wrap = 0;
    ImFont *f = fonts.nav;
    t.title_size = f->FontSize;
    float one = f->CalcTextSizeA(f->FontSize, FLT_MAX, 0, title).x, room = std::max(1.0f, w - CARD_TEXT_X - 8);
    float title_h = f->FontSize;
    if (!badge && one > room) {
        if (!strchr(title, ' ')) {
            t.title_size = f->FontSize * std::max(0.8f, room / one); /* one long word: smaller */
        } else {
            t.title_wrap = room; /* several words: wrapped */
            title_h = f->CalcTextSizeA(f->FontSize, FLT_MAX, room, title).y;
        }
    }
    t.desc_y = CARD_TITLE_Y + title_h - f->FontSize + CARD_DESC_GAP;
    t.h = t.desc_y + fonts.hint->CalcTextSizeA(fonts.hint->FontSize, FLT_MAX, t.wrap, desc).y + CARD_PAD_B;
    return t;
}

/* The height a choice card of width w needs for its title and description (at least min_h). */
static float choice_card_height(const char *title, const char *desc, float w, float min_h) {
    float h = card_text(title, desc, w, false).h;
    return std::ceil(h > min_h ? h : min_h);
}

/* A clickable card with a title and a description; true when clicked. */
static bool choice_card(const char *id, const char *title, const char *desc, bool selected, ImVec2 size, const char *badge = nullptr) {
    ImVec2 pos = ImGui::GetCursorScreenPos();
    bool clicked = ImGui::InvisibleButton(id, size);
    bool hovered = ImGui::IsItemHovered(), focused = ImGui::IsItemFocused() && ImGui::GetIO().NavVisible;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 end(pos.x + size.x, pos.y + size.y);
    /* a steel plate with an indicator lamp that lights red when chosen (kit_choice_plate) */
    kit_choice_plate(dl, pos, end, ImVec2(pos.x + 24, pos.y + 27), selected, hovered, focused);
    float x = pos.x + CARD_TEXT_X;
    CardText t = card_text(title, desc, size.x, badge != nullptr);
    dl->AddText(fonts.nav, t.title_size, ImVec2(x, pos.y + CARD_TITLE_Y + (fonts.nav->FontSize - t.title_size) / 2), u32(col::text),
                title, nullptr, t.title_wrap);
    if (badge) {
        float w = fonts.nav->CalcTextSizeA(fonts.nav->FontSize, FLT_MAX, 0, title).x;
        ImVec2 b(x + w + 10, pos.y + 17);
        ImVec2 ts = fonts.hint->CalcTextSizeA(fonts.hint->FontSize, FLT_MAX, 0, badge);
        dl->AddRectFilled(b, ImVec2(b.x + ts.x + 14, b.y + ts.y + 4), u32(col::sodium), 9);   /* a sodium tag */
        dl->AddText(fonts.hint, fonts.hint->FontSize, ImVec2(b.x + 7, b.y + 2), IM_COL32(26, 18, 6, 255), badge);
    }
    dl->AddText(fonts.hint, fonts.hint->FontSize, ImVec2(x, pos.y + t.desc_y), u32(col::dim), desc, nullptr, t.wrap);
    return clicked;
}

static void spray_slab(App &app, ImVec2 size, bool running);
/* PLAY as a red spray slab (spray_slab); disabled during the first-run wizard, while the game copy
 * is not ready and while the game runs (play_enabled). */
static void play_button(App &app, ImVec2 size, bool running) {
    if (app.mod_prep) {   /* "Preparing mods": a bar per mod where PLAY was */
        const App::ModPrep &mp = *app.mod_prep;
        const int n = (int)mp.jobs.size(), at = mp.at < n ? (int)mp.at : n - 1;
        std::string label = trf(S::mods_preparing_n, at + 1, n);
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, col::accent);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10);
        ImGui::ProgressBar((at + 0.5f) / (n ? n : 1), size, label.c_str());
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        return;
    }
    spray_slab(app, size, running);
}

/* Whether the last path_field drawn may show its "not found" message: not while the player is
 * typing a path (Linux without zenity has no Browse button), only once the field loses focus or
 * after PATH_SETTLE_SECONDS without a keystroke (path_message_visible). */
static bool path_settled = true;
static bool path_message(bool ok) { return ok || path_settled; }
/* The empty line where a held-back message goes, so the page does not jump when it shows. */
static void hint_gap() { ImGui::Dummy(ImVec2(0, fonts.hint->FontSize + ImGui::GetStyle().ItemSpacing.y)); }

/* A path text field with a Browse button (when the system has a chooser). */
static bool path_picked; /* the last path_field's value came from Browse (not typed) */
static bool path_field(const char *id, std::string &value, const char *placeholder, bool folder, const char *dialog_title,
                       float width = 420, FileKind kind = FileKind::Program) {
    static std::map<ImGuiID, double> last_edit; /* per field: the time of its last keystroke */
    bool picker = can_pick_paths();
    path_picked = false;
    width = std::min(width, ImGui::GetContentRegionAvail().x); /* no wider than the card (smallest window) */
    ImGui::PushID(id);
    ImGui::SetNextItemWidth(picker ? width - 110 : width);
    bool ch = ImGui::InputTextWithHint("##path", placeholder, &value);
    kit_recess(ImGui::GetWindowDrawList(), ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::GetStyle().FrameRounding);
    double now = ImGui::GetTime();
    if (ch) last_edit[ImGui::GetItemID()] = now;
    auto it = last_edit.find(ImGui::GetItemID());
    path_settled = path_message_visible(ImGui::IsItemActive(), now, it == last_edit.end() ? -1e9 : it->second);
    if (picker) {
        ImGui::SameLine();
        if (ImGui::Button(tr(S::browse), ImVec2(98, 0))) {
            std::string start = folder ? value : path_dir(value), out;
            if (folder ? pick_folder(dialog_title, start, out) : pick_file(dialog_title, start, out, kind)) value = out, ch = path_picked = true;
        }
    }
    ImGui::PopID();
    return ch;
}

/* ---- Fields shared by the pages and the wizard ---- */

static bool field_game_exe(App &app, Profile &p, bool with_hint = true) {
    label(tr(S::game_program));
    bool ch = path_field("exe", p.xbrun, trf(S::path_to, GAME_EXE_NAME).c_str(), false, trf(S::choose_x, GAME_EXE_NAME).c_str());
    if (path_message(app.check.xbrun_ok))
        status_tag(app.check.xbrun_ok, tr(S::found),
                   p.xbrun.empty() ? tr(S::not_chosen) : app.check.xbrun_is_launcher ? tr(S::is_launcher) : tr(S::not_found));
    if (with_hint) hint(trf(S::exe_hint_wizard, GAME_EXE_NAME).c_str());
    return ch;
}

static bool field_disc(App &app, Profile &p, bool with_hint = true) {
    label(tr(S::your_game_copy));
    bool ch = path_field("disc", p.disc, tr(S::folder_with_xbe), true, tr(S::choose_copy_folder));
    bool ok = app.check.disc_ok && app.check.xbe.status == XbeStatus::Ok;
    bool shown = path_message(ok);
    if (shown) status_tag(ok, tr(S::found), p.disc.empty() ? tr(S::not_chosen) : tr(S::not_found));
    if (!p.disc.empty() && !shown) {
        hint_gap();
    } else if (!p.disc.empty()) {
        ImGui::SetCursorPosX(LABEL_W);
        colored_line(ok ? col::good : col::bad,
                     app.check.disc_ok ? xbe_plain(app.check.xbe) : std::string(tr(S::folder_not_exist)), fonts.hint);
    }
    if (with_hint) hint(tr(S::disc_hint_wizard));
    return ch;
}

/* ---- The game from a disc image ---- */

struct IsoJob {
    IsoImage img;
    std::string dest, err;
    IsoProgress progress;
    std::atomic<bool> done{false};
    IsoResult result = IsoResult::Failed;
    Thread thread;
    bool demo = false; /* --capture: no thread */
};

static void iso_worker(void *arg) {
    IsoJob *j = (IsoJob *)arg;
    j->result = iso_extract(j->img, j->dest, &j->progress, &j->err);
    j->done = true;
}

static std::string default_game_dir(App &app) { return path_join(install_dir(app), "game"); }
static std::string default_hdd_dir(App &app) { return path_join(install_dir(app), "hdd"); }

/* The nearest folder of path that exists (free space is asked of it). */
static std::string existing_parent(std::string path) {
    while (!path.empty() && !is_dir(path)) {
        std::string up = path_dir(path);
        if (up == path) break;
        path = up;
    }
    return path;
}

/* Reads the chosen image's folder tables and default.xbe (a moment, on the UI thread). */
static void iso_refresh(IsoSetup &s) {
    if (s.iso == s.opened) return;
    s.opened = s.iso;
    s.img_ok = false;
    s.img_err.clear();
    s.xbe = XbeCheck();
    s.space_for.clear();
    if (s.iso.empty()) return;
    if (!is_file(s.iso)) {
        s.img_err = tr(S::file_not_exist);
        return;
    }
    s.img_ok = iso_open(s.iso, s.img, &s.img_err);
    if (s.img_ok) s.xbe = iso_check_xbe(s.img);
}

static void iso_space(IsoSetup &s) {
    if (!s.img_ok || s.dest.empty() || s.space_for == s.dest) return;
    s.space_for = s.dest;
    s.need = iso_bytes_needed(s.img, s.dest);
    s.avail_known = free_space(existing_parent(s.dest), s.avail);
}

static bool iso_ready_to_extract(const IsoSetup &s) {
    return s.img_ok && s.xbe.status == XbeStatus::Ok && !s.dest.empty() && !s.job && (!s.avail_known || s.avail >= s.need);
}

static void iso_start(App &app) {
    IsoSetup &s = app.iso;
    IsoJob *j = new IsoJob;
    j->img = s.img;
    j->dest = s.dest;
    s.result.clear();
    if (!thread_start(j->thread, iso_worker, j)) {
        delete j;
        s.result = tr(S::extract_not_started);
        s.result_ok = false;
        return;
    }
    s.job = j;
}

/* A finished worker: joined, its outcome reported, and the profile pointed at the copy. */
static bool iso_poll(App &app, Profile &p) {
    IsoSetup &s = app.iso;
    if (!s.job || s.job->demo || !s.job->done) return false;
    thread_join(s.job->thread);
    IsoResult r = s.job->result;
    std::string err = s.job->err;
    delete s.job;
    s.job = nullptr;
    s.space_for.clear();
    s.result_ok = r == IsoResult::Ok;
    if (r == IsoResult::Cancelled) {
        s.result = tr(S::extract_stopped);
        return false;
    }
    if (r == IsoResult::Failed) {
        s.result = trf(S::extract_failed, err.c_str());
        return false;
    }
    s.result = trf(S::extract_done, s.dest.c_str());
    p.disc = s.dest;
    app.check_time = -1;
    return true;
}

void app_shutdown(App &app) {
    /* A probe inside the Vulkan loader cannot stop early: waited for (the window is hidden by now). */
    app.gpu_job.cancel();
    for (auto &kv : app.pack_jobs) kv.second->cancel();
    IsoJob *j = app.iso.job;
    if (!j) return;
    if (!j->demo) {
        j->progress.cancel = true;
        thread_join(j->thread);
    }
    delete j;
    app.iso.job = nullptr;
}

void app_capture_iso_demo(App &app, bool extracting) {
    IsoSetup &s = app.iso;
    s.use_folder = false;
    s.iso = s.opened = WINDOWS_HOST ? "D:\\Backups\\The Warriors.iso" : "/home/player/Backups/The Warriors.iso";
    s.dest = s.space_for = default_game_dir(app);
    s.img = IsoImage();
    s.img.total_bytes = 5620148362ull;
    s.img.files.resize(431);
    s.img_ok = true;
    s.xbe.status = XbeStatus::Ok;
    s.xbe.title = LAUNCHER_GAME_TITLE;
    s.need = s.img.total_bytes;
    s.avail = 46ull << 30;
    s.avail_known = true;
    if (extracting) {
        s.job = new IsoJob;
        s.job->demo = true;
        s.job->img = s.img;
        s.job->progress.files = 162;
        s.job->progress.bytes = s.img.total_bytes * 38 / 100;
    }
}

/* A red spray button (kit_red_slab): the slab is drawn first, the button's own fill is only a
 * hover tint over it. */
static bool accent_button(const char *text, ImVec2 size, bool enabled) {
    const ImGuiStyle &st = ImGui::GetStyle();
    const ImVec2 ts = ImGui::CalcTextSize(text, nullptr, true);
    const ImVec2 sz = ImGui::CalcItemSize(size, ts.x + st.FramePadding.x * 2, ts.y + st.FramePadding.y * 2);
    const ImVec2 a = ImGui::GetCursorScreenPos();
    kit_red_slab(ImGui::GetWindowDrawList(), a, ImVec2(a.x + sz.x, a.y + sz.y), enabled);
    ImGui::PushStyleVar(ImGuiStyleVar_DisabledAlpha, 1); /* the steel slab already says "disabled": keep its label readable */
    ImGui::BeginDisabled(!enabled);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1, 1, 1, enabled ? 0.10f : 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0, 0, 0, enabled ? 0.18f : 0));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Text, enabled ? col::on_accent : kitcol::slab_off_text);
    bool clicked = ImGui::Button(text, sz);
    ImGui::PopStyleColor(5);
    ImGui::EndDisabled();
    ImGui::PopStyleVar();
    return clicked;
}

/* Image, destination, free space, Extract / progress / Cancel. Returns true when the profile changed. */
static bool iso_panel(App &app, Profile &p) {
    IsoSetup &s = app.iso;
    bool running = s.job != nullptr;
    if (s.dest.empty()) s.dest = default_game_dir(app);
    iso_refresh(s);
    iso_space(s);

    ImGui::BeginDisabled(running);
    label(tr(S::disc_image));
    path_field("iso", s.iso, tr(S::your_disc_image), false, tr(S::choose_disc_image), 420, FileKind::DiscImage);
    bool iso_good = s.img_ok && s.xbe.status == XbeStatus::Ok;
    if (!s.iso.empty() && !path_message(iso_good)) {
        hint_gap();
    } else if (!s.iso.empty()) {
        ImGui::SetCursorPosX(LABEL_W);
        std::string line;
        bool good = false;
        if (!s.img_ok) line = s.img_err;
        else if (s.xbe.status == XbeStatus::Ok)
            line = trf(S::iso_summary, (int)s.img.files.size(), format_bytes(s.img.total_bytes).c_str()),
            good = true;
        else if (s.xbe.status == XbeStatus::WrongTitle)
            line = trf(S::iso_other, s.xbe.title.c_str());
        else if (s.xbe.status == XbeStatus::Missing)
            line = tr(S::iso_no_xbe);
        else
            line = tr(S::iso_xbe_unreadable);
        colored_line(good ? col::good : col::bad, line, fonts.hint);
    }
    label(tr(S::extract_to));
    float dflt_w = ImGui::CalcTextSize(tr(S::default_dir)).x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetStyle().ItemSpacing.x;
    if (path_field("dest", s.dest, tr(S::folder_for_files), true, tr(S::choose_dest),
                   std::min(420.0f, ImGui::GetContentRegionAvail().x - dflt_w)))
        s.space_for.clear();
    ImGui::SameLine();
    if (ImGui::Button(tr(S::default_dir))) s.dest = default_game_dir(app), s.space_for.clear();
    ImGui::EndDisabled();
    ImGui::Dummy(ImVec2(0, 2));
    ImGui::SetCursorPosX(LABEL_W);
    if (running) {
        const IsoProgress &pr = s.job->progress;
        uint64_t total = s.job->img.total_bytes, bytes = pr.bytes;
        float frac = total ? (float)((double)bytes / (double)total) : 1.0f;
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, col::accent);
        ImGui::ProgressBar(frac, ImVec2(420 - 110, 0), "");
        ImGui::PopStyleColor();
        ImGui::SameLine();
        if (ImGui::Button(tr(S::cancel), ImVec2(98, 0))) s.job->progress.cancel = true;
        ImGui::SetCursorPosX(LABEL_W);
        std::string text = s.job->progress.cancel ? std::string(tr(S::stopping))
                           : trf(S::iso_progress, (int)pr.files.load(), (int)s.job->img.files.size(), format_bytes(bytes).c_str(),
                                 format_bytes(total).c_str());
        hint(text.c_str(), 0);
        return false;
    }
    bool can = iso_ready_to_extract(s) && s.need > 0;
    if (accent_button(tr(S::extract_game), ImVec2(200, 0), can)) iso_start(app);
    if (s.img_ok && s.xbe.status == XbeStatus::Ok && !s.dest.empty()) {
        ImGui::SameLine(0, 16);
        ImGui::AlignTextToFramePadding();
        std::string free = s.avail_known ? trf(S::free_on_drive, format_bytes(s.avail).c_str()) : std::string(tr(S::free_unknown));
        if (s.need == 0)
            colored_line(col::good, tr(S::already_all), fonts.hint);
        else if (s.avail_known && s.avail < s.need)
            colored_line(col::bad, trf(S::not_enough_space, format_bytes(s.need).c_str(), free.c_str()), fonts.hint);
        else
            colored_line(col::dim, trf(S::needs_space, format_bytes(s.need).c_str(), free.c_str()), fonts.hint);
    }
    if (!s.result.empty()) {
        ImGui::SetCursorPosX(LABEL_W);
        colored_line(s.result_ok ? col::good : col::bad, s.result, fonts.hint);
    } else if (s.img_ok && s.need == 0 && p.disc != s.dest && s.xbe.status == XbeStatus::Ok) {
        ImGui::SetCursorPosX(LABEL_W);
        if (ImGui::Button(tr(S::use_this_folder))) {
            p.disc = s.dest;
            app.check_time = -1;
            return true;
        }
    }
    return false;
}

/* ---- Settings rows: label and description on the left, the control on the right ---- */

static float row_label_h; /* height of the current row's label column, to centre its control */
static float row_y0;      /* the current row's top (window coordinates), for plates on their own line */
static float rows_w;      /* the rows table's full width; 0 outside one (no own line for plates) */

/* A table of rows inside a card; call end_rows() only when this returns true. Columns are not
 * clipped: option plates may take the row's full width under its label (pills). */
static bool begin_rows(const char *id) {
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(0, 10));
    ImGui::PushStyleColor(ImGuiCol_TableBorderLight, kitcol::row_line);
    rows_w = ImGui::GetContentRegionAvail().x;
    float avail = rows_w * 0.45f;
    ROW_LABEL_W = avail > 330 ? 330 : avail < 200 ? 200 : avail;
    bool open = ImGui::BeginTable(id, 2, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_NoClip);
    if (!open) rows_w = 0;
    if (open) {
        ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthFixed, ROW_LABEL_W);
        ImGui::TableSetupColumn("control", ImGuiTableColumnFlags_WidthStretch);
    } else {
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
    }
    return open;
}

static void end_rows() {
    ImGui::EndTable();
    rows_w = 0;
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

/* The next row: its name, a short description and an optional warning (e.g. "Heavy on laptops");
 * the cursor is then in the control column. */
static void row(const char *name, const char *desc, const char *warn = nullptr) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    float y = row_y0 = ImGui::GetCursorPosY();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ROW_LABEL_W - 28); /* long names wrap in a narrow window */
    ImGui::PushFont(fonts.label);
    ImGui::TextUnformatted(name);
    ImGui::PopFont();
    ImGui::PushFont(fonts.hint);
    if (desc && *desc) ImGui::TextColored(col::dim, "%s", desc);
    if (warn) ImGui::TextColored(col::warn, "%s", warn);
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
    row_label_h = ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y - y;
    ImGui::TableSetColumnIndex(1);
}

/* Places a control of w x h at the right end of the control column, centred on the label. */
static void place(float w, float h) {
    float avail = ImGui::GetContentRegionAvail().x;
    if (w < avail) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail - w);
    if (row_label_h > h) ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (row_label_h - h) / 2);
}

static void focus_ring(ImDrawList *dl, ImVec2 a, ImVec2 b, float rounding) {
    if (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible)
        dl->AddRect(ImVec2(a.x - 2, a.y - 2), ImVec2(b.x + 2, b.y + 2), u32(col::sodium, 0.9f), rounding + 2, 0, 2);
}

/* Option plates (kit_plate): one steel plate per choice, the chosen one sprayed red, always on one
 * line (plate_layout): right-aligned beside the row's label when up to three fit there, else on
 * their own full-width line under the label (inside a rows table). sel is the selected index (-1:
 * none); true when another one was clicked. */
static bool pills(const char *id, int &sel, const char *const *labels, int n) {
    const float h = ImGui::GetFrameHeight();
    std::vector<float> text_w(n);
    for (int i = 0; i < n; i++) text_w[i] = ImGui::CalcTextSize(labels[i]).x;
    const bool in_row = rows_w > 0 && ImGui::TableGetColumnCount() == 2 && ImGui::TableGetColumnIndex() == 1;
    const PlateLayout l = plate_layout(text_w, ImGui::GetContentRegionAvail().x, in_row ? rows_w : 0);
    if (l.own_row) { /* back to the label's column, under the label, across the whole row */
        ImGui::TableSetColumnIndex(0);
        ImGui::SetCursorPosY(row_y0 + row_label_h + 8);
    } else {
        place(l.total, h);
    }
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    bool changed = false;
    float x = origin.x;
    ImGui::PushID(id);
    for (int i = 0; i < n; i++) {
        const ImVec2 p(x, origin.y), q(x + l.w[i], origin.y + h);
        ImGui::SetCursorScreenPos(p);
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##pill", ImVec2(l.w[i], h)) && sel != i) sel = i, changed = true;
        const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
        focus_ring(dl, p, q, 3);
        ImGui::PopID();
        kit_plate(dl, p, q, labels[i], l.scale, sel == i, hovered, held);
        x += l.w[i] + PlateMetrics().gap;
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + h + 2)); /* the plates' 2 px shadow */
    ImGui::Dummy(ImVec2(0, 0));
    return changed;
}

static bool pills_int(const char *id, int &value, const int *values, const char *const *labels, int n) {
    int sel = -1;
    for (int i = 0; i < n; i++)
        if (value == values[i]) sel = i;
    if (!pills(id, sel, labels, n)) return false;
    value = values[sel];
    return true;
}

static bool pills_str(const char *id, std::string &value, const char *const *values, const char *const *labels, int n) {
    int sel = -1;
    for (int i = 0; i < n; i++)
        if (value == values[i]) sel = i;
    if (!pills(id, sel, labels, n)) return false;
    value = values[sel];
    return true;
}

/* An on/off switch (kit_lamp_toggle: a sodium lamp when on), right-aligned; true when flipped. */
static bool toggle(const char *id, bool &v) {
    const float w = 48, h = 26;
    place(w, h);
    ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    bool clicked = ImGui::InvisibleButton(id, ImVec2(w, h));
    if (clicked) v = !v;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    kit_lamp_toggle(dl, a, b, v, ImGui::IsItemHovered());
    focus_ring(dl, a, b, h / 2);
    return clicked;
}

/* A toggle that cannot be used now (what it needs is missing or off): drawn off and dimmed, no click. */
static bool toggle_if(const char *id, bool &v, bool enabled) {
    if (enabled) return toggle(id, v);
    const float w = 48, h = 26;
    place(w, h);
    ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    ImGui::BeginDisabled();
    ImGui::InvisibleButton(id, ImVec2(w, h));
    ImGui::EndDisabled();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    kit_lamp_toggle(dl, a, b, false, false);
    dl->AddRectFilled(a, b, ImGui::GetColorU32(ImGuiCol_WindowBg, 0.45f), h / 2);
    return false;
}

static bool slider_int(const char *id, int &v, int lo, int hi, const char *fmt) {
    place(CONTROL_W, ImGui::GetFrameHeight());
    ImGui::SetNextItemWidth(CONTROL_W);
    return ImGui::SliderInt(id, &v, lo, hi, fmt, ImGuiSliderFlags_AlwaysClamp);
}

static bool text_input(const char *id, std::string &v, const char *placeholder) {
    place(ImGui::GetContentRegionAvail().x, ImGui::GetFrameHeight());
    ImGui::SetNextItemWidth(-FLT_MIN);
    bool ch = ImGui::InputTextWithHint(id, placeholder, &v);
    kit_recess(ImGui::GetWindowDrawList(), ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::GetStyle().FrameRounding);
    return ch;
}

/* A path field (with Browse) filling the control column, and its status under it. */
static bool path_row(const char *id, std::string &value, const char *placeholder, bool folder, const char *title,
                     int status = -1, const char *good = tr(S::found), const char *bad = tr(S::not_found)) {
    float h = ImGui::GetFrameHeight() + (status >= 0 ? ImGui::GetTextLineHeightWithSpacing() : 0);
    place(ImGui::GetContentRegionAvail().x, h);
    bool ch = path_field(id, value, placeholder, folder, title, ImGui::GetContentRegionAvail().x);
    if (status >= 0 && path_message(status != 0)) colored_line(status ? col::good : col::bad, status ? good : bad, fonts.hint);
    else if (status >= 0) hint_gap();
    return ch;
}

/* Between buttons in a row: the next one (labelled next) on the same line when it fits, else on
 * the next line at indent (the row wraps rather than running out of its card). */
static void button_flow(const char *next, float indent) {
    const ImGuiStyle &st = ImGui::GetStyle();
    const float w = ImGui::CalcTextSize(next, nullptr, true).x + st.FramePadding.x * 2;
    const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    if (ImGui::GetItemRectMax().x + st.ItemSpacing.x + w <= right) ImGui::SameLine();
    else ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent);
}

static bool right_button(const char *text) {
    float w = ImGui::CalcTextSize(text).x + ImGui::GetStyle().FramePadding.x * 2;
    place(w, ImGui::GetFrameHeight());
    return ImGui::Button(text);
}

static bool hud_slider(const char *name, const char *id, float &value, float dflt, float lo, float hi, const char *fmt,
                       const char *help) {
    row(name, help);
    float v = value < 0 ? dflt : value;
    place(CONTROL_W, ImGui::GetFrameHeight());
    ImGui::SetNextItemWidth(CONTROL_W);
    bool ch = ImGui::SliderFloat(id, &v, lo, hi, fmt, ImGuiSliderFlags_AlwaysClamp);
    if (ch) value = v;
    return ch;
}

/* ---- Presets (the Display page and the wizard) ---- */

/* In Preset order (profile.h: the saved files' order); the last one (Custom) only shows while the
 * settings match no preset. PRESET_SHOWN is the order the cards and pills show them in. */
static const S PRESET_TITLES[] = {S::preset_laptop, S::preset_balanced, S::preset_gaming, S::preset_ultra, S::preset_integrated,
                                  S::preset_custom};
static const S PRESET_DESCS[] = {S::preset_laptop_desc, S::preset_balanced_desc, S::preset_gaming_desc, S::preset_ultra_desc,
                                 S::preset_integrated_desc, S::preset_custom_desc};
static const char *const PRESET_KEYS[] = {"laptop", "balanced", "gaming", "ultra", "integrated", "custom"}; /* choice card ids */
static const int PRESET_PICKS = (int)Preset::Custom; /* the presets one can pick */
static const Preset PRESET_SHOWN[] = {Preset::Laptop, Preset::Integrated, Preset::Balanced, Preset::Gaming, Preset::Ultra, Preset::Custom};
static_assert(sizeof PRESET_SHOWN / sizeof PRESET_SHOWN[0] == PRESET_PICKS + 1, "every preset shown once");
static_assert(sizeof PRESET_TITLES / sizeof PRESET_TITLES[0] == PRESET_PICKS + 1 && sizeof PRESET_DESCS / sizeof PRESET_DESCS[0] == PRESET_PICKS + 1 &&
                  sizeof PRESET_KEYS / sizeof PRESET_KEYS[0] == PRESET_PICKS + 1, "one title, description and key per preset");

/* The preset cards side by side, all as tall as the longest description needs (at least min_h). */
/* The narrowest a preset card may be before the cards go one per line. */
static const float PRESET_CARD_MIN_W = 170;

static bool preset_cards(App &app, Profile &p, float min_h) {
    Preset cur = detect_preset(p);
    int n = cur == Preset::Custom ? PRESET_PICKS + 1 : PRESET_PICKS;
    const float gap = ImGui::GetStyle().ItemSpacing.x, avail = ImGui::GetContentRegionAvail().x;
    /* side by side while each card gets PRESET_CARD_MIN_W, else one per line (kit_layout.h) */
    const int cols = card_columns(n, avail, gap, PRESET_CARD_MIN_W);
    const float w = cols > 1 ? (avail - gap * (cols - 1)) / cols : avail;
    float height = cols > 1 ? min_h : 0;   /* one row: equal heights; stacked: each as tall as its text */
    for (int k = 0; k < n && cols > 1; k++) {
        int i = (int)PRESET_SHOWN[k];
        height = std::max(height, choice_card_height(tr(PRESET_TITLES[i]), tr(PRESET_DESCS[i]), w, min_h));
    }
    bool ch = false;
    for (int k = 0; k < n; k++) {
        int i = (int)PRESET_SHOWN[k];
        if (k && cols > 1) ImGui::SameLine();
        const float h = cols > 1 ? height : choice_card_height(tr(PRESET_TITLES[i]), tr(PRESET_DESCS[i]), w, 0);
        if (choice_card(PRESET_KEYS[i], tr(PRESET_TITLES[i]), tr(PRESET_DESCS[i]), (int)cur == i, ImVec2(w, h)) && i < PRESET_PICKS) {
            apply_preset(p, (Preset)i, install_dir(app));
            ch = true;
        }
    }
    return ch;
}

static void profile_popups(App &app) {
    static std::string rename_buf;
    if (ImGui::BeginPopupModal(tr(S::rename_profile), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (ImGui::IsWindowAppearing()) {
            rename_buf = app_profile(app)->name;
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(320);
        bool enter = ImGui::InputText("##name", &rename_buf, ImGuiInputTextFlags_EnterReturnsTrue);
        std::string name = rename_buf;
        name.erase(0, name.find_first_not_of(' '));
        name.erase(name.find_last_not_of(' ') + 1);
        int other = app_find(app, name);
        bool valid = !name.empty() && name.find(']') == std::string::npos && (other < 0 || other == app.selected);
        if (!valid) ImGui::TextColored(col::bad, "%s", tr(S::name_invalid));
        ImGui::BeginDisabled(!valid);
        if (ImGui::Button(tr(S::rename), ImVec2(120, 0)) || (enter && valid)) {
            app_profile(app)->name = name;
            app.dirty = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(tr(S::cancel), ImVec2(120, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopupModal(tr(S::delete_profile), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(trf(S::delete_profile_q, app_profile(app)->name.c_str()).c_str());
        if (ImGui::Button(tr(S::delete_btn), ImVec2(120, 0))) {
            app.file.profiles.erase(app.file.profiles.begin() + app.selected);
            if (app.selected >= (int)app.file.profiles.size()) app.selected--;
            app.check_time = -1;
            app.dirty = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(tr(S::cancel), ImVec2(120, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

/* ---- Home ---- */

static const char *const LANG_VALUES[] = {"en", "es", "fr", "de", "it"};
static const char *const LANG_LABELS[] = {"English", "Español", "Français", "Deutsch", "Italiano"};

/* "1920 × 1080", or the original size and its render scale. */
static std::string res_text(const Profile &p) {
    if (p.resolution.empty())
        return p.render_scale > 1 ? "640 × 480 × " + std::to_string(p.render_scale) : std::string("640 × 480");
    std::string s = p.resolution;
    size_t x = s.find('x');
    return x == std::string::npos ? s : s.substr(0, x) + " × " + s.substr(x + 1);
}

/* Opens the page that fixes a problem (the disc image fold-out when the game files are missing). */
static void go_fix(App &app, const Problem &pr) {
    if (pr.page == Page::Options) app.file.settings.show_advanced = true;
    if (pr.page == Page::Game && app.check.xbrun_ok && !(app.check.disc_ok && app.check.xbe.status == XbeStatus::Ok))
        app.iso.setup_open = true;
    app.page = pr.page;
    app.dirty = true;
}

/* A status line: a coloured dot and the text in the label font. */
static void status_line(const ImVec4 &c, const std::string &text) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 pos = ImGui::GetCursorScreenPos();
    float line = fonts.label->FontSize;
    dl->AddCircleFilled(ImVec2(pos.x + 6, pos.y + line * 0.5f + 1), 6, u32(c));
    dl->AddCircle(ImVec2(pos.x + 6, pos.y + line * 0.5f + 1), 10, u32(c, 0.25f), 0, 2);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 24);
    colored_line(c, text, fonts.label);
}

/* A clickable summary card that opens its page, as an enamel subway sign: a dark plate inside a
 * thin light ring, a coloured route bullet, the caption, the value (wrapped) and the detail. */
struct SignCard {
    const char *id, *caption;
    std::string value, detail, bullet;
    ImU32 bullet_bg, bullet_ink;
    Page page;
};
static const float SIGN_PAD_L = 58, SIGN_PAD_R = 16;

static float sign_card_height(const SignCard &c, float w) {
    float vw = w - SIGN_PAD_L - SIGN_PAD_R;
    float vh = fonts.heading->CalcTextSizeA(fonts.heading->FontSize, FLT_MAX, vw, c.value.c_str()).y;
    float dh = fonts.hint->CalcTextSizeA(fonts.hint->FontSize, FLT_MAX, vw, c.detail.c_str()).y;
    return 14 + fonts.caps->FontSize + 4 + vh + 4 + dh + 16;
}

static void summary_card(App &app, const SignCard &c, float w, float h) {
    ImVec2 a = ImGui::GetCursorScreenPos(), size(w, h);
    if (ImGui::InvisibleButton(c.id, size)) app.page = c.page, app.dirty = true;
    const bool hovered = ImGui::IsItemHovered();
    if (hovered) a.y -= 2; /* lifts a little under the mouse */
    ImVec2 b(a.x + w, a.y + h);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(a.x + 1, a.y + 5), ImVec2(b.x + 1, b.y + 7), IM_COL32(0, 0, 0, 90), 6); /* drop shadow */
    dl->AddRectFilled(a, b, IM_COL32(18, 18, 20, 255), 5);
    dl->AddRect(ImVec2(a.x + 2.75f, a.y + 2.75f), ImVec2(b.x - 2.75f, b.y - 2.75f), hovered ? IM_COL32(255, 255, 255, 255) : IM_COL32(217, 215, 208, 255),
                3.5f, 0, 1.5f);
    focus_ring(dl, a, b, 5);
    const float br = 16; /* the route bullet */
    ImVec2 bc(a.x + 14 + br, a.y + 14 + br);
    dl->AddCircleFilled(bc, br, c.bullet_bg);
    ImFont *bf = fonts.label;
    ImVec2 bs = bf->CalcTextSizeA(bf->FontSize, FLT_MAX, 0, c.bullet.c_str());
    dl->AddText(bf, bf->FontSize, ImVec2(bc.x - bs.x / 2, bc.y - bs.y / 2), c.bullet_ink, c.bullet.c_str());
    const float x = a.x + SIGN_PAD_L, vw = w - SIGN_PAD_L - SIGN_PAD_R;
    float y = a.y + 14;
    dl->AddText(fonts.caps, fonts.caps->FontSize, ImVec2(x, y), u32(col::dim), c.caption);
    y += fonts.caps->FontSize + 4;
    dl->AddText(fonts.heading, fonts.heading->FontSize, ImVec2(x, y), u32(col::ink), c.value.c_str(), nullptr, vw);
    y += fonts.heading->CalcTextSizeA(fonts.heading->FontSize, FLT_MAX, vw, c.value.c_str()).y + 4;
    dl->AddText(fonts.hint, fonts.hint->FontSize, ImVec2(x, y), u32(col::dim), c.detail.c_str(), nullptr, vw);
}

/* ---- The Home scene: a window onto Coney Island at night (home_scene.h) ---- */

static double g_now = 0; /* app_draw's clock, for the page's motions */
static bool g_char_maps = false; /* char-maps (or char-maps-all) next to the game (install folder), see find_char_maps */

static ImU32 rgba(int r, int g, int b, float a = 1) { return IM_COL32(r, g, b, (int)(a * 255 + 0.5f)); }
static ImTextureID tid(uint64_t t) { return (ImTextureID)t; }

/* A soft round light of radii (rx, ry) centred on c (HomeArt::soft or soft_add tinted). */
static void soft_light(ImDrawList *dl, uint64_t tex, ImVec2 c, float rx, float ry, ImU32 colour) {
    if (tex) dl->AddImage(tid(tex), ImVec2(c.x - rx, c.y - ry), ImVec2(c.x + rx, c.y + ry), ImVec2(0, 0), ImVec2(1, 1), colour);
}

/* A texture as a square of half side h centred on c, turned by deg (counter-clockwise on screen). */
static void turned_image(ImDrawList *dl, uint64_t tex, ImVec2 c, float h, float deg, ImU32 colour) {
    const float a = -deg * 3.14159265f / 180, ca = cosf(a) * h, sa = sinf(a) * h;
    auto at = [&](float x, float y) { return ImVec2(c.x + x * ca - y * sa, c.y + x * sa + y * ca); };
    dl->AddImageQuad(tid(tex), at(-1, -1), at(1, -1), at(1, 1), at(-1, 1), ImVec2(0, 0), ImVec2(1, 0), ImVec2(1, 1), ImVec2(0, 1), colour);
}

/* The scene's fixed scenery in the prototype's 786 x 318 view (the same random sequence, so the
 * same stars and skyline): a few faint stars and the dark skyline with rare lit windows. */
struct Scenery {
    struct Star { float x, y, r, a; };
    struct Block { float x, top, w; bool lit; float wx, wy; };
    std::vector<Star> stars;
    std::vector<Block> blocks;
};
static const float VIEW_W = 786, VIEW_H = 318, WHEEL_X = 580, WHEEL_Y = 134, WHEEL_R = 118;

static const Scenery &scenery() {
    static Scenery sc;
    if (!sc.stars.empty()) return sc;
    int64_t seed = 11;
    auto rnd = [&]() { return (double)(seed = seed * 16807 % 2147483647) / 2147483647; };
    for (int i = 0; i < 28; i++) {
        Scenery::Star st;
        st.x = (float)(rnd() * VIEW_W), st.y = (float)(rnd() * 140), st.r = (float)(0.3 + rnd() * 0.6), st.a = (float)(0.1 + rnd() * 0.25);
        sc.stars.push_back(st);
    }
    for (float x = 0; x < VIEW_W;) {
        Scenery::Block b{};
        float w = (float)(18 + rnd() * 40), h = (float)(16 + rnd() * 50);
        b.x = x, b.w = w, b.top = 292 - h;
        if ((b.lit = rnd() > 0.8)) {
            b.wx = (float)(x + 4 + rnd() * (w - 8));
            b.wy = (float)(292 - h + 6 + rnd() * (h - 12));
        }
        sc.blocks.push_back(b);
        x += w;
    }
    return sc;
}

/* The scene panel from a to b: sky, stars, magenta haze, skyline, the game's wheel turning with its
 * neons, rim-cart bulbs and the sign (when the game's art is in), the boardwalk and the rain. */
static void home_scene(ImDrawList *dl, ImVec2 a, ImVec2 b, const HomeArt &art) {
    const double t = art.still ? 0 : g_now;
    const float W = b.x - a.x, H = b.y - a.y;
    dl->PushClipRect(a, b, true);
    static const struct { float p; ImU32 c; } SKY[] = {{0, IM_COL32(3, 3, 6, 255)}, {0.45f, IM_COL32(10, 8, 16, 255)},
                                                       {0.8f, IM_COL32(21, 13, 23, 255)}, {1, IM_COL32(29, 18, 25, 255)}};
    for (int i = 0; i < 3; i++)
        dl->AddRectFilledMultiColor(ImVec2(a.x, a.y + H * SKY[i].p), ImVec2(b.x, a.y + H * SKY[i + 1].p), SKY[i].c, SKY[i].c, SKY[i + 1].c, SKY[i + 1].c);
    /* the view is scaled to cover the panel, anchored at the bottom centre (xMidYMax slice) */
    const float s = W / VIEW_W > H / VIEW_H ? W / VIEW_W : H / VIEW_H, ox = a.x + (W - VIEW_W * s) / 2, oy = b.y - VIEW_H * s;
    auto at = [&](float x, float y) { return ImVec2(ox + x * s, oy + y * s); };
    const Scenery &sc = scenery();
    for (size_t i = 0; i < sc.stars.size(); i++) {
        const Scenery::Star &st = sc.stars[i];
        float tw = art.still ? 1 : 0.75f + 0.25f * sinf((float)t * 0.9f + i * 1.7f);
        dl->AddCircleFilled(at(st.x, st.y), st.r * s < 0.6f ? 0.6f : st.r * s, rgba(207, 211, 255, st.a * tw), 8);
    }
    dl->PushClipRect(at(0, 140), b, true); /* the haze rectangle */
    soft_light(dl, art.soft, at(550, 318), 353.7f * s, 80.1f * s, rgba(176, 48, 106, 0.16f));
    dl->PopClipRect();
    for (const Scenery::Block &bl : sc.blocks) {
        dl->AddRectFilled(at(bl.x, bl.top), at(bl.x + bl.w + 1, 322), rgba(10, 8, 13));
        if (bl.lit) dl->AddRectFilled(at(bl.wx, bl.wy), at(bl.wx + 2, bl.wy + 3), rgba(176, 122, 60, 0.35f));
    }
    if (art.wheel) {
        const ImU32 leg = rgba(23, 18, 27); /* its legs: two dark lines and a crossbar */
        dl->AddLine(at(WHEEL_X, WHEEL_Y), at(WHEEL_X - 60, 300), leg, 5 * s);
        dl->AddLine(at(WHEEL_X, WHEEL_Y), at(WHEEL_X + 60, 300), leg, 5 * s);
        dl->AddLine(at(WHEEL_X - 40, 236), at(WHEEL_X + 40, 236), leg, 3 * s);
        const Scene &scene = art.scene;
        float f;
        int loop;
        scene_clock(scene, t, f, loop);
        const float turn = wheel_turn_deg(scene, t), half = WHEEL_R * HOME_ART_EXTENT * s;
        const ImVec2 hub = at(WHEEL_X, WHEEL_Y);
        turned_image(dl, art.wheel, hub, half, turn, rgba(255, 255, 255, 0.55f));
        static const int NEON_ORDER[4] = {3, 0, 1, 2}; /* neon_d (the outer ring) first, as the prototype */
        for (int j = 0; j < 4; j++) {
            const int i = NEON_ORDER[j], slot = CONEY_SLOT_NEON + i;
            if (!art.neon[i]) continue;
            const bool on = art.still || slot >= (int)scene.nodes.size() || neon_on(scene.nodes[slot], f);
            const float glow = art.still ? 1 : 0.88f + 0.12f * sinf((float)t * 9 + j);
            turned_image(dl, art.neon[i], hub, half, turn, rgba(255, 255, 255, on ? glow : 0.06f));
        }
        for (int k = 0; k < CONEY_RIM_CARTS; k++) { /* the rim carts' corner bulbs only */
            float bulb[CART_BULBS * 2];
            if (!cart_bulbs(scene, k, t, bulb)) continue;
            for (int q = 0; q < CART_BULBS; q++) {
                ImVec2 p = at(WHEEL_X + bulb[q * 2] * WHEEL_R, WHEEL_Y + bulb[q * 2 + 1] * WHEEL_R);
                soft_light(dl, art.soft_add, p, 3.4f * s, 3.4f * s, rgba(255, 216, 144, 0.5f));
                dl->AddCircleFilled(p, 1.05f * s, rgba(255, 216, 144), 8);
            }
        }
        if (art.sign) { /* WONDER WHEEL on the hub, buzzing now and then */
            float buzz = 1;
            if (!art.still && sinf((float)t * 0.7f) > 0.97f) buzz = ((uint32_t)(t * 30) * 2654435761u >> 31) ? 0.25f : 1;
            const float sw = WHEEL_R * 9 / CONEY_WHEEL_RADIUS / 2, sh = WHEEL_R * 5 / CONEY_WHEEL_RADIUS / 2;
            dl->AddImage(tid(art.sign), at(WHEEL_X - sw, WHEEL_Y - sh), at(WHEEL_X + sw, WHEEL_Y + sh), ImVec2(0, 0), ImVec2(1, 1),
                         rgba(255, 255, 255, 0.55f * buzz)); /* dimmer than the tubes, as in the prototype */
        }
    }
    dl->AddRectFilled(at(0, 298), at(VIEW_W, 328), rgba(6, 5, 7)); /* the boardwalk, its posts and dim lamps */
    for (int i = 0; i < (int)VIEW_W; i += 96) {
        if (fabsf(i - WHEEL_X) < 60) continue;
        dl->AddRectFilled(at((float)i, 268), at(i + 3.0f, 300), rgba(6, 5, 7));
        soft_light(dl, art.soft_add, at(i + 1.5f, 266), 7 * s, 7 * s, rgba(201, 138, 69, 0.18f));
        dl->AddCircleFilled(at(i + 1.5f, 266), 2.4f * s, rgba(201, 138, 69, 0.6f), 10);
    }
    for (int i = 0; i < RAIN_DROPS; i++) { /* light diagonal rain */
        float x, y, len;
        rain_drop(i, t, W, H, x, y, len);
        dl->AddLine(ImVec2(a.x + x, a.y + y), ImVec2(a.x + x - len * 0.28f, a.y + y + len), rgba(170, 180, 210, 0.16f), 1);
    }
    dl->PopClipRect();
    dl->AddRect(a, b, rgba(44, 42, 49), 6);
}

/* The scene's notice: a sodium (or green) bar, the headline and the detail on a dark fade. */
static void home_notice(const ImVec4 &c, const std::string &head, const std::string &detail, float w) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float tw = w - 15;
    ImFont *hf = fonts.label, *df = fonts.hint;
    ImVec2 hs = hf->CalcTextSizeA(hf->FontSize, FLT_MAX, tw, head.c_str());
    ImVec2 ds = detail.empty() ? ImVec2(0, 0) : df->CalcTextSizeA(df->FontSize, FLT_MAX, tw, detail.c_str());
    const float h = 3 + hs.y + (detail.empty() ? 0 : 2 + ds.y) + 3;
    dl->AddRectFilledMultiColor(p, ImVec2(p.x + w, p.y + h), rgba(12, 11, 16, 0.75f), rgba(12, 11, 16, 0), rgba(12, 11, 16, 0), rgba(12, 11, 16, 0.75f));
    dl->AddRectFilled(p, ImVec2(p.x + 3, p.y + h), u32(c));
    dl->AddText(hf, hf->FontSize, ImVec2(p.x + 15, p.y + 3), u32(c), head.c_str(), nullptr, tw);
    if (!detail.empty()) dl->AddText(df, df->FontSize, ImVec2(p.x + 15, p.y + 5 + hs.y), rgba(201, 198, 192), detail.c_str(), nullptr, tw);
    ImGui::Dummy(ImVec2(w, h));
}

/* The scene's light button: ink on a black edge with a hard shadow. */
static bool ink_button(const char *text) {
    ImFont *f = fonts.label;
    ImVec2 ts = f->CalcTextSizeA(f->FontSize, FLT_MAX, 0, text), size(ts.x + 32, ts.y + 18), p = ImGui::GetCursorScreenPos();
    bool clicked = ImGui::InvisibleButton(text, ImVec2(size.x + 3, size.y + 3));
    const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 o = held ? ImVec2(p.x + 2, p.y + 2) : p, e(o.x + size.x, o.y + size.y);
    dl->AddRectFilled(ImVec2(p.x + 3, p.y + 3), ImVec2(p.x + size.x + 3, p.y + size.y + 3), rgba(0, 0, 0), 3);
    dl->AddRectFilled(o, e, hovered ? rgba(255, 255, 255) : u32(col::ink), 3);
    dl->AddRect(o, e, rgba(11, 11, 11), 3, 0, 2);
    dl->AddText(f, f->FontSize, ImVec2(o.x + 16, o.y + 9), rgba(17, 17, 17), text);
    focus_ring(dl, o, e, 3);
    return clicked;
}

static void log_view_card(App &app, const std::string &path);

/* After a crash with mods on (the last log's crash dump lists them, mods.h crash_mods): which mods,
 * Play once without mods (--no-mods) and Dismiss; either answer hides it for that log. */
static std::vector<std::string> crash_mods_of(const std::string &log) {
    std::vector<std::string> tail;
    return !log.empty() && read_log_tail(log, 400, tail) ? crash_mods(tail) : std::vector<std::string>();
}

bool app_autostart_checks_ok(App &app) {
    AutostartChecks c;
    c.wizard = app.wizard;
    c.ready = app.check.ready();
    const LauncherSettings &st = app.file.settings;
    c.crash_notice = crash_notice_due(false, st.last_log, st.crash_seen, crash_mods_of(st.last_log));
    c.load_problem = !app.message.empty() || !app.warnings.empty();
    c.game_running = game_lock_taken(game_lock_name());
    return autostart_checks_ok(c);
}

static void crash_notice_card(App &app, bool running) {
    LauncherSettings &st = app.file.settings;
    const std::string &last = app.log_path.empty() ? st.last_log : app.log_path;
    if (last != app.crash_log || running != app.crash_running) {
        app.crash_log = last, app.crash_running = running;
        app.crash_list = running ? std::vector<std::string>() : crash_mods_of(last);
        std::string dir = mods_path(*app_profile(app));
        if (!app.crash_list.empty() && dir != app.mods_dir)   /* the mods' names (the Mods page rescans on its own) */
            app.mods = mods_scan(dir), app.mods_dir = dir, app.mods_time = ImGui::GetTime();
    }
    if (!crash_notice_due(running, last, st.crash_seen, app.crash_list)) return;
    const bool es = ui_lang() == Lang::Es;
    std::string names;
    for (const std::string &id : app.crash_list) {
        std::string shown = id;
        for (const ModInfo &m : app.mods.mods)
            if (id == m.id) shown = es && m.name_es[0] ? m.name_es : m.name;
        names += (names.empty() ? "" : ", ") + shown;
    }
    begin_card("crash-mods", nullptr);
    colored_line(col::warn, trf(S::crash_mods, names.c_str()), fonts.label);
    colored_line(col::dim, tr(S::crash_mods_desc), fonts.hint);
    ImGui::Dummy(ImVec2(0, 6));
    std::string seen = last;
    if (accent_button(tr(S::play_no_mods), ImVec2(0, 0), true)) {
        std::string err;
        st.crash_seen = seen, app.dirty = true;
        app.message = app_play_no_mods(app, &err) ? std::string() : trf(S::could_not_start, err.c_str());
    }
    ImGui::SameLine();
    if (ImGui::Button(tr(S::dismiss))) st.crash_seen = seen, app.dirty = true;
    end_card();
}

static void page_home(App &app, bool running) {
    Profile &p = *app_profile(app);
    Problem pr = copy_problem(app.check);
    bool ok = pr.headline.empty();

    ImDrawList *dl = ImGui::GetWindowDrawList(); /* the night behind it is app_draw's (kit_night) */

    /* the scene panel with the title, the copy's status and its fix button over it: the copy is
     * laid out first (channel 1) so the panel (channel 0) grows to hold it */
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const float pw = ImGui::GetContentRegionAvail().x, copy_w = pw * 0.56f < 440 ? pw * 0.56f : 440;
    dl->ChannelsSplit(2);
    dl->ChannelsSetCurrent(1);
    ImGui::SetCursorScreenPos(ImVec2(a.x + 26, a.y + 24));
    ImGui::BeginGroup();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, -4));
    ImGui::PushFont(fonts.hero);
    for (const char *line : {"The Warriors", "Reborn"}) {
        ImVec2 tp = ImGui::GetCursorScreenPos();
        dl->AddText(fonts.hero, fonts.hero->FontSize, ImVec2(tp.x, tp.y + 4), rgba(0, 0, 0, 0.6f), line);
        ImGui::PushStyleColor(ImGuiCol_Text, col::ink);
        ImGui::TextUnformatted(line);
        ImGui::PopStyleColor();
    }
    ImGui::PopFont();
    ImGui::PopStyleVar();
    ImGui::Dummy(ImVec2(0, 10));
    if (running) home_notice(col::good, tr(S::game_running), "", copy_w);
    else if (ok) home_notice(col::good, tr(S::ready), "", copy_w);
    else {
        home_notice(col::sodium, pr.headline, pr.detail, copy_w);
        ImGui::Dummy(ImVec2(0, 4));
        if (ink_button(pr.action.c_str())) go_fix(app, pr);
    }
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + copy_w);
    /* frames the game cannot draw: no 32-bit Vulkan driver, or the renderer set to None (Play still
     * works). The driver is known once the GPU probe's worker is done (never waited for here). */
    app_gpu_ready(app);
    if (RendererWarning w = renderer_warning(app.vulkan_driver, p.renderer, app.file.settings.show_advanced); w != RendererWarning::None) {
        ImGui::Dummy(ImVec2(0, 4));
        ImGui::PushFont(fonts.hint);
        ImGui::PushStyleColor(ImGuiCol_Text, col::warn);
        ImGui::TextWrapped("%s", tr(renderer_warning_text(w)));
        ImGui::PopStyleColor();
        ImGui::PopFont();
        if (w == RendererWarning::RendererNone && ImGui::Button(tr(S::use_vulkan))) p.renderer = "vulkan", app.dirty = true;
    }
    auto note = [](const std::string &text) {
        ImGui::PushFont(fonts.hint);
        ImGui::PushStyleColor(ImGuiCol_Text, col::dim);
        ImGui::TextWrapped("%s", text.c_str());
        ImGui::PopStyleColor();
        ImGui::PopFont();
    };
    /* why the first run picked this preset, while the profile still has it */
    if (std::string why = auto_preset_note(app, p); !why.empty() && (running || ok)) note(why);
    if (app.hd_models >= 0) /* read-only: the folder decides, see launch_argv */
        note(app.hd_models > 0 ? trf(S::hd_chars_on, app.hd_models) : tr(S::hd_chars_empty));
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    float scene_h = ImGui::GetItemRectMax().y - a.y + 26;
    if (scene_h < 318) scene_h = 318;
    dl->ChannelsSetCurrent(0);
    home_scene(dl, a, ImVec2(a.x + pw, a.y + scene_h), app.home);
    dl->ChannelsMerge();
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + scene_h));
    ImGui::Dummy(ImVec2(pw, 8));

    crash_notice_card(app, running);

    /* summaries, as enamel subway signs */
    float gap = 14, w = (ImGui::GetContentRegionAvail().x - gap * 2) / 3;
    std::string lang = p.language, code = p.language;
    for (int i = 0; i < 5; i++)
        if (p.language == LANG_VALUES[i]) lang = LANG_LABELS[i];
    for (char &ch : code) ch = (char)toupper((unsigned char)ch);
    const SignCard cards[3] = {
        {"sum-display", tr(S::sum_display), p.fullscreen ? tr(S::fullscreen) : tr(S::windowed), res_text(p) + (p.widescreen ? "  ·  16:9" : "  ·  4:3"),
         std::string(1, (char)toupper((unsigned char)tr(S::sum_display)[0])), u32(col::spray), rgba(255, 255, 255), Page::Display},
        {"sum-perf", tr(S::sum_perf), p.sim60 ? "60 FPS" : "30 FPS", tr(p.present == "immediate" ? S::vsync_off : S::vsync_on), p.sim60 ? "60" : "30",
         u32(col::sodium), rgba(26, 18, 6), Page::Display},
        {"sum-lang", tr(S::sum_lang), lang, tr(S::voices_english), code.substr(0, 2), rgba(47, 98, 200), rgba(255, 255, 255), Page::Game}};
    float card_h = 0;
    for (const SignCard &c : cards) card_h = std::max(card_h, sign_card_height(c, w));
    for (int i = 0; i < 3; i++) {
        if (i) ImGui::SameLine(0, gap);
        summary_card(app, cards[i], w, card_h);
    }
    ImGui::Dummy(ImVec2(0, 8));

    begin_card("last", tr(S::last_session));
    std::string last_log = app.log_path.empty() ? app.file.settings.last_log : app.log_path;
    if (begin_rows("last-rows")) {
        if (running) row(tr(S::running), trf(S::running_profile, app.run_profile.c_str()).c_str());
        else if (app.launched && app.child.exit_code == 0) row(tr(S::closed_ok), tr(S::closed_ok_desc));
        else if (app.launched)
            row(tr(S::stopped_error), nullptr,
                trf(S::exit_code, app.child.exit_code).c_str());
        else row(tr(S::no_game_yet), last_log.empty() ? tr(S::no_game_started) : tr(S::no_game_since));
        ImGui::BeginDisabled(last_log.empty() || !is_file(last_log));
        LogViewState &lv = app.log_view;
        const char *view = lv.open ? tr(S::hide_log) : tr(S::view_log), *open = tr(S::open_last_log);
        const ImGuiStyle &st = ImGui::GetStyle();
        place(ImGui::CalcTextSize(view).x + ImGui::CalcTextSize(open).x + st.FramePadding.x * 4 + st.ItemSpacing.x, ImGui::GetFrameHeight());
        if (ImGui::Button(view)) lv.open = !lv.open, lv.read = -1, lv.to_end = true;
        ImGui::SameLine();
        if (ImGui::Button(open) && !open_with_desktop(last_log)) app.message = trf(S::cannot_open, last_log.c_str());
        ImGui::EndDisabled();
        row(tr(S::close_on_play), tr(S::close_on_play_desc));
        if (toggle("##close", app.file.settings.close_on_start)) app.dirty = true;
        end_rows();
    }
    end_card();
    if (app.log_view.open && !last_log.empty() && is_file(last_log)) log_view_card(app, last_log);
}

/* The sodium street lamp over the page's top right corner, flickering now and then (over the
 * page's cards too); every page but the wizard. */
static void street_lamp(const App &app) {
    const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    const float lamp = app.home.still ? 1 : lamp_flicker(g_now);
    ImDrawList *top = ImGui::GetForegroundDrawList();
    top->PushClipRect(wp, ImVec2(wp.x + ws.x, wp.y + ws.y), true);
    soft_light(top, app.home.soft, ImVec2(wp.x + ws.x - 150, wp.y + 100), 210, 180, rgba(255, 168, 60, 0.16f * lamp));
    top->PopClipRect();
}

/* ---- Log viewer and bug report ---- */

static const int LOG_VIEW_LINES = 2000;

#ifndef LAUNCHER_VERSION
#define LAUNCHER_VERSION "unknown"
#endif

/* The report's scrubber: the profile's game paths (as typed and as the game sees them) become
 * labels, then the home folder, user and machine names. */
static std::vector<ScrubRule> report_rules(App &app) {
    const Profile &p = *app_profile(app);
    std::vector<std::pair<std::string, std::string>> paths;
    auto both = [&](const std::string &v, const char *label) {
        if (v.empty()) return;
        if (is_absolute_path(v)) paths.push_back({v, label});   /* a relative "disc" is not private, and the word stays */
        paths.push_back({from_install(app, v), label});
    };
    both(p.disc, "<game>");
    both(p.hdd.empty() ? std::string("hdd") : p.hdd, "<save-folder>");
    both(p.texture_pack, "<texture-pack>");
    both(p.sound_pack, "<sound-pack>");
    both(p.glyph_packs, "<glyph-packs>");
    both(p.icon_pack, "<icon-pack>");
    both(p.input_config, "<key-map>");
    paths.push_back({install_dir(app), "<game-program-folder>"});
    paths.push_back({app.log_dir, "<launcher-logs>"});
    paths.push_back({path_dir(app.ini_path), "<launcher-folder>"});
    return scrub_rules(paths, home_dir(), user_name(), host_name());
}

std::string app_bug_report(App &app, const std::string &log_path) {
    ReportInfo info;
    info.launcher_version = LAUNCHER_VERSION;
    info.os = os_description();
    info.command = display_command(launch_argv(app, *app_profile(app)), WINDOWS_HOST);
    read_log_head(log_path, 64 * 1024, info.head);
    read_log_tail(log_path, REPORT_LOG_LINES, info.log);
    info.renderer = app_profile(app)->renderer;
    info.vulkan_driver = app.vulkan_driver;
    return bug_report(info, report_rules(app));
}

/* Re-reads the log when it is new, changed size (the game is writing it) or on Refresh. */
static void log_view_sync(LogViewState &lv, const std::string &path, double now, bool force) {
    uint64_t size = 0;
    file_size(path, size);
    if (!force && path == lv.path && size == lv.size && lv.read >= 0) return;
    if (!force && path == lv.path && lv.read >= 0 && now - lv.read < 1.0) return;
    bool grew = path == lv.path && size != lv.size;
    lv.path = path, lv.size = size, lv.read = now;
    read_log_tail(path, LOG_VIEW_LINES, lv.lines);
    lv.levels.clear();
    for (const std::string &l : lv.lines) lv.levels.push_back(log_level(l));
    lv.to_end |= grew;
}

static void log_view_card(App &app, const std::string &path) {
    LogViewState &lv = app.log_view;
    bool refresh = false;
    begin_card("log", tr(S::game_log));
    log_view_sync(lv, path, ImGui::GetTime(), false);
    std::string name = path.substr(path.find_last_of("/\\") + 1);
    colored_line(col::dim, trf(S::log_of, (int)lv.lines.size(), name.c_str()), fonts.hint);
    ImGui::Dummy(ImVec2(0, 4));
    const char *const filters[] = {tr(S::log_all), tr(S::log_warn), tr(S::log_err)};
    if (ImGui::Button(tr(S::refresh))) refresh = true;
    ImGui::SameLine();
    if (accent_button(tr(S::copy_report), ImVec2(0, 0), true)) {
        ImGui::SetClipboardText(app_bug_report(app, path).c_str());
        lv.notice = tr(S::report_copied);
    }
    ImGui::SameLine(); /* the level filter right-aligned on the buttons' line (or under them) */
    row_label_h = 0;
    if (pills("log-level", lv.filter, filters, 3)) lv.to_end = true;
    if (!lv.notice.empty()) colored_line(col::good, lv.notice, fonts.hint);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, col::well);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 8));
    ImGui::BeginChild("log-lines", ImVec2(0, 340), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PopStyleVar();
    std::vector<int> shown;
    for (size_t i = 0; i < lv.lines.size(); i++)
        if ((int)lv.levels[i] >= lv.filter) shown.push_back((int)i);
    ImGui::PushFont(fonts.hint);
    if (shown.empty()) ImGui::TextColored(col::dim, "%s", tr(S::log_none_level));
    ImGuiListClipper clip;
    clip.Begin((int)shown.size());
    while (clip.Step())
        for (int k = clip.DisplayStart; k < clip.DisplayEnd; k++) {
            int i = shown[k];
            const ImVec4 &c = lv.levels[i] == LogLevel::Error ? col::bad : lv.levels[i] == LogLevel::Warn ? col::warn : col::text;
            ImGui::TextColored(c, "%s", lv.lines[i].c_str());
        }
    ImGui::PopFont();
    if (lv.to_end) ImGui::SetScrollHereY(1.0f), lv.to_end = false;
    ImGui::EndChild();
    ImGui::PopStyleColor();
    end_card();
    if (refresh) log_view_sync(lv, path, ImGui::GetTime(), true);
}

/* ---- Display ---- */

/* The device bytes of a pack folder (vram.h pack_device_bytes), read once per folder and run on a
 * worker: a pack has thousands of files (each open scanned by an antivirus), and the meter is
 * drawn every frame. False while the scan runs. */
static bool pack_bytes_cached(App &app, const std::string &dir, bool bc, uint64_t &bytes) {
    bytes = 0;
    if (dir.empty()) return true;
    std::unique_ptr<Async<uint64_t>> &job = app.pack_jobs[dir + (bc ? "|bc" : "|png")];
    if (!job) {
        job.reset(new Async<uint64_t>);
        job->start([dir, bc](const std::atomic<bool> &cancel) { return pack_device_bytes(dir, bc, &cancel); });
        if (app.sync_jobs) job->wait();
    }
    if (!job->ready()) return false;
    bytes = job->get();
    return true;
}

/* The video-memory meter: the estimate of these settings against the card's memory (its budget
 * when the driver reports one), green / yellow above 80% / red above 100%, with the categories in
 * the tooltip. */
static void vram_card(App &app, const Profile &p) {
    /* The card and the packs are read on workers: a short note until both are in. */
    S waiting = S::gpu_detecting;
    VramEnv env;
    if (app_gpu_ready(app)) {
        waiting = S::Count;
        const bool bc = app.gpu.adapter.bc != 0;
        for (const std::string &dir : {p.icon_pack, glyph_pack_dir(p), p.texture_pack, p.neon_glow ? p.neon_masks : std::string()}) {
            if (dir.empty()) continue;
            env.pack = true;
            uint64_t bytes;
            if (pack_bytes_cached(app, from_install(app, dir), bc, bytes)) env.pack_bytes += bytes;
            else waiting = S::vram_measuring_packs; /* the others keep scanning meanwhile */
        }
    }
    if (waiting != S::Count) {
        begin_card("vram", tr(S::vram_title));
        colored_line(col::dim, tr(waiting), fonts.hint);
        end_card();
        return;
    }
    const GpuAdapter &a = app.gpu.adapter;
    const bool known = app.gpu.found && a.vram > 0;
    parse_resolution(app.desktop_res, env.desktop_w, env.desktop_h);
    env.hd_models = app.hd_models > 0 ? app.hd_models : 0;
    const VramEstimate e = estimate_vram(p, env);
    const uint64_t used = e.total(), avail = known ? (a.budget ? a.budget : a.vram) : 0;
    const bool comma = ui_lang() == Lang::Es;
    const VramLevel level = vram_level(used, avail);
    static const ImVec4 red(0.92f, 0.20f, 0.22f, 1); /* col::bad is the theme's orange: over the memory is red */
    const ImVec4 &c = level == VramLevel::Over ? red : level == VramLevel::High ? col::warn : col::good;

    begin_card("vram", tr(S::vram_title));
    std::string line = known ? trf(S::vram_used, format_vram_gb(used, comma).c_str(), format_vram_gb(avail, comma).c_str())
                             : trf(S::vram_used_only, format_vram_gb(used, comma).c_str());
    ImGui::TextUnformatted(line.c_str());
    /* The bar: the used share of the available memory, full (and red) when over it. */
    const float w = ImGui::GetContentRegionAvail().x, h = 14;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##vram-bar", ImVec2(w, h));
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(at, ImVec2(at.x + w, at.y + h), u32(col::well), h / 2);
    float frac = avail ? (float)((double)used / (double)avail) : 0;
    if (frac > 1) frac = 1;
    if (frac > 0) dl->AddRectFilled(at, ImVec2(at.x + (w * frac > h ? w * frac : h), at.y + h), u32(c), h / 2);
    if (hovered) {
        ImGui::BeginTooltip();
        const S names[] = {S::vram_cat_screen, S::vram_cat_shadows, S::vram_cat_textures, S::vram_cat_characters, S::vram_cat_other};
        if (ImGui::BeginTable("vram-cats", 2)) {
            for (int i = 0; i < (int)VramCat::Count; i++) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(tr(names[i]));
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(format_vram_gb(e.bytes[i], comma).c_str());
            }
            ImGui::EndTable();
        }
        ImGui::PushStyleColor(ImGuiCol_Text, col::dim);
        ImGui::TextUnformatted(tr(S::vram_estimate_note));
        ImGui::PopStyleColor();
        ImGui::EndTooltip();
    }
    ImGui::Dummy(ImVec2(0, 2));
    if (!known) colored_line(col::dim, tr(S::vram_probe_failed), fonts.hint);
    else if (gpu_kind(a) == GpuKind::Integrated) colored_line(col::dim, tr(S::vram_shared), fonts.hint);
    if (level == VramLevel::Over) colored_line(red, tr(S::vram_over), fonts.hint);
    end_card();
}

/* The on-screen counter's rows (the Display page's card and the wizard's graphics step): the master
 * switch (Display only), then, when on, what it shows and its corner. The last item cannot be
 * turned off (the switch above does that). */
static bool perf_overlay_rows(Profile &p, bool with_master) {
    bool ch = false;
    if (with_master) {
        row(tr(S::perf_overlay_show), tr(S::perf_overlay_show_desc));
        bool on = p.fps_overlay;
        if (toggle("##fps-overlay", on)) {
            if (on) enable_fps_overlay(p);
            else p.fps_overlay = false;
            ch = true;
        }
    }
    if (!p.fps_overlay) return ch;
    static const S names[] = {S::perf_overlay_fps, S::perf_overlay_ms, S::perf_overlay_cpu, S::perf_overlay_gpu};
    static const S descs[] = {S::perf_overlay_fps_desc, S::perf_overlay_ms_desc, S::perf_overlay_cpu_desc, S::perf_overlay_gpu_desc};
    const int mask = fps_overlay_mask(p);
    for (int i = 0; i < 4; i++) {
        row(tr(names[i]), tr(descs[i]));
        bool v = mask & 1 << i;
        const bool last = v && !(mask & ~(1 << i));
        ImGui::PushID(i);
        ImGui::BeginDisabled(last);
        if (toggle("##fps-overlay-item", v)) set_fps_overlay_mask(p, v ? mask | 1 << i : mask & ~(1 << i)), ch = true;
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    static const char *const corners[] = {"tl", "tr", "bl", "br"};
    const char *const corner_labels[] = {tr(S::corner_tl), tr(S::corner_tr), tr(S::corner_bl), tr(S::corner_br)};
    row(tr(S::perf_overlay_corner), nullptr);
    std::string corner = p.fps_overlay_corner.empty() ? "tl" : p.fps_overlay_corner;
    if (pills_str("fps-overlay-corner", corner, corners, corner_labels, 4)) p.fps_overlay_corner = corner, ch = true;
    return ch;
}

/* The Display page's groups, closed until opened; remembered for this launcher run only (they are
 * not settings: the profiles and the launcher's file never see them). */
enum DisplayGroup { GROUP_IMAGE, GROUP_LIGHTING, GROUP_SHADOWS, GROUP_EFFECTS, GROUP_INTERFACE, GROUP_COUNT };
static bool display_groups[GROUP_COUNT];

/* A collapsible group's card: its header (an arrow, the title and what it holds) opens and closes
 * it. True while open: the caller then draws its rows and calls end_card(); a closed group's card
 * is already ended. */
static bool begin_group(const char *id, S title, S hint, bool &open) {
    begin_card(id, nullptr, ImVec2(24, 16));
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, h = fonts.nav->FontSize + 8;
    if (ImGui::InvisibleButton("##group-header", ImVec2(w, h))) open = !open;
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    focus_ring(dl, ImVec2(a.x - 8, a.y - 4), ImVec2(a.x + w + 8, a.y + h + 4), 8);
    const ImU32 ink = u32(hovered ? col::sodium : col::dim);
    const float s = 5, cx = a.x + s + 1, cy = a.y + h / 2;
    if (open) dl->AddTriangleFilled(ImVec2(cx - s, cy - s / 2), ImVec2(cx + s, cy - s / 2), ImVec2(cx, cy + s / 2 + 1), ink);
    else dl->AddTriangleFilled(ImVec2(cx - s / 2, cy - s), ImVec2(cx - s / 2, cy + s), ImVec2(cx + s / 2 + 1, cy), ink);
    const char *t = tr(title), *d = tr(hint);
    const float tx = a.x + 2 * s + 14, tw = fonts.nav->CalcTextSizeA(fonts.nav->FontSize, FLT_MAX, 0, t).x;
    dl->PushClipRect(a, ImVec2(a.x + w, a.y + h), true); /* a narrow window cuts the hint, never the card */
    dl->AddText(fonts.nav, fonts.nav->FontSize, ImVec2(tx, a.y + (h - fonts.nav->FontSize) / 2), u32(col::text), t);
    dl->AddText(fonts.hint, fonts.hint->FontSize, ImVec2(tx + tw + 12, a.y + (h - fonts.hint->FontSize) / 2), u32(col::dim), d);
    dl->PopClipRect();
    if (!open) {
        end_card();
        return false;
    }
    ImGui::Dummy(ImVec2(0, 2));
    return true;
}

static bool page_display(App &app, Profile &p) {
    page_title(tr(S::page_display), tr(S::display_sub));
    bool ch = false;
    static bool scroll_to_counter = false;
    if (app.sync_jobs) /* --capture draws every row of the page */
        for (bool &open : display_groups) open = true;

    if (perf_overlay_offer(app.file, p)) {   /* asked once: the profile was there before the counter */
        begin_card("perf-overlay-new", tr(S::perf_overlay_new));
        colored_line(col::dim, tr(S::perf_overlay_new_desc), fonts.hint);
        ImGui::Dummy(ImVec2(0, 4));
        if (ImGui::Button(tr(S::perf_overlay_configure))) {
            enable_fps_overlay(p);
            app.file.settings.perf_overlay_asked = true;
            scroll_to_counter = ch = true;
        }
        ImGui::SameLine();
        if (ImGui::Button(tr(S::perf_overlay_no_thanks))) {
            app.file.settings.perf_overlay_asked = true;
            app.dirty = true;
        }
        end_card();
    }

    begin_card("essentials", nullptr);
    if (begin_rows("preset-rows")) {
        const char *preset_labels[PRESET_PICKS + 1];
        int sel = 0;
        Preset cur = detect_preset(p);
        for (int k = 0; k <= PRESET_PICKS; k++) {
            preset_labels[k] = tr(PRESET_TITLES[(int)PRESET_SHOWN[k]]);
            if (PRESET_SHOWN[k] == cur) sel = k;
        }
        row(tr(S::preset), cur == Preset::Custom ? tr(S::preset_custom_desc)
                      : tr(PRESET_DESCS[(int)cur]));
        if (pills("preset", sel, preset_labels, cur == Preset::Custom ? PRESET_PICKS + 1 : PRESET_PICKS) && PRESET_SHOWN[sel] != Preset::Custom) {
            apply_preset(p, PRESET_SHOWN[sel], install_dir(app));
            ch = true;
        }
        end_rows();
    }
    colored_line(col::dim, gpu_detected_note(app), fonts.hint); /* the recommendation; any preset can be picked */
    if (begin_rows("essential-rows")) {
        const char *const mode_labels[] = {tr(S::windowed), tr(S::fullscreen)};
        row(tr(S::window_mode), tr(S::window_mode_desc));
        int mode = p.fullscreen;
        if (pills("mode", mode, mode_labels, 2)) p.fullscreen = mode == 1, ch = true;
        if (p.fullscreen) { /* --no-refresh-match: only fullscreen switches the screen's rate */
            row(tr(S::refresh_match), tr(S::refresh_match_desc));
            ch |= toggle("##refresh_match", p.refresh_match);
        }
        if (app.display_hz_max >= 119 || p.frame_gen) { /* --frame-gen: only a 120 Hz class screen shows its frames */
            row(tr(S::frame_gen), tr(S::frame_gen_desc));
            ch |= toggle("##frame_gen", p.frame_gen);
        }

        static const char *const fixed_values[] = {"1280x720", "1600x900", "1920x1080", "2560x1440", "3840x2160", ""};
        const char *const fixed_labels[] = {"720p", "900p", "1080p", "1440p", "4K", tr(S::original)};
        std::vector<std::string> values, labels;
        bool screen_fixed = false;
        for (const char *v : fixed_values) screen_fixed |= app.desktop_res == v;
        if (!app.desktop_res.empty() && !screen_fixed) values.push_back(app.desktop_res), labels.push_back(tr(S::res_screen_pill));
        for (int i = 0; i < 6; i++) values.push_back(fixed_values[i]), labels.push_back(fixed_labels[i]);
        bool known = false;
        for (const std::string &v : values) known |= p.resolution == v;
        if (!known) values.push_back(p.resolution), labels.push_back(res_text(p));
        std::string desc = trf(!app.desktop_res.empty() && p.resolution == app.desktop_res ? S::res_desc_screen : S::res_desc,
                               res_text(p).c_str());
        row(tr(S::resolution), desc.c_str(), p.resolution == "3840x2160" ? tr(S::heavy) : nullptr);
        std::vector<const char *> lp;
        for (const std::string &l : labels) lp.push_back(l.c_str());
        int sel = -1;
        for (size_t i = 0; i < values.size(); i++)
            if (p.resolution == values[i]) sel = (int)i;
        if (pills("res", sel, lp.data(), (int)lp.size())) p.resolution = values[sel], ch = true;

        if (p.resolution.empty()) {
            static const int scale_values[] = {1, 2, 3, 4, 6, 8};
            static const char *const scale_labels[] = {"1x", "2x", "3x", "4x", "6x", "8x"};
            row(tr(S::render_scale), tr(S::render_scale_desc));
            ch |= pills_int("scale", p.render_scale, scale_values, scale_labels, 6);
        }
        static const char *const fps_labels[] = {"30", "60"};
        row(tr(S::frame_rate), tr(p.sim60 ? S::frame_rate_60_desc : S::frame_rate_30_desc));
        int fps = p.sim60;
        if (pills("fps", fps, fps_labels, 2)) p.sim60 = fps == 1, ch = true;
        row(tr(S::anim_interp), tr(S::anim_interp_desc));
        ch |= toggle("##anim_interp", p.anim_interp);
        row("V-Sync", tr(S::vsync_desc));
        bool vsync = p.present != "immediate";
        if (toggle("##vsync", vsync)) p.present = vsync ? "auto" : "immediate", ch = true;
        row(tr(S::gamma_ramp), tr(S::gamma_ramp_desc));
        ch |= toggle("##gamma_ramp", p.gamma_ramp);
        row(tr(S::bench), tr(S::bench_desc));
        if (app.bench_pending && app.child.running) {
            ImGui::TextColored(col::dim, "%s", tr(S::bench_running));
        } else {
            ImGui::BeginDisabled(app.child.running);
            if (ImGui::Button(tr(S::bench_run))) {
                std::string err;
                if (!app_bench(app, &err)) app.message = err;
            }
            ImGui::EndDisabled();
            if (!app.bench_path.empty() && !app.bench_pending) {
                if (app.bench_text.empty()) {
                    ImGui::TextColored(col::warn, "%s", tr(S::bench_missing));
                } else {
                    ImGui::SameLine();
                    if (ImGui::Button(tr(S::bench_copy))) ImGui::SetClipboardText(app.bench_text.c_str());
                    ImGui::PushFont(fonts.hint);
                    ImGui::TextColored(col::dim, "%s", trf(S::bench_report, app.bench_path.c_str()).c_str());
                    ImGui::PushTextWrapPos(0);
                    ImGui::TextUnformatted(app.bench_text.c_str());
                    ImGui::PopTextWrapPos();
                    ImGui::PopFont();
                }
            }
        }
        end_rows();
    }
    end_card();
    vram_card(app, p);

    /* The rest in groups, closed until opened. A setting a preset covers that differs from it shows
     * the Custom preset above (detect_preset), whichever group it is in. */
    const char *heavy = tr(S::heavy);
    if (begin_group("group-image", S::group_image, S::group_image_hint, display_groups[GROUP_IMAGE])) {
        if (begin_rows("image-rows")) {
            static const int aa_values[] = {0, 2, 4, 8}, ss_values[] = {1, 2, 4}, aniso_values[] = {0, 2, 4, 8, 16};
            const char *const aa_labels[] = {tr(S::off), "2x", "4x", "8x"}, *const ss_labels[] = {tr(S::off), "2x", "4x"};
            const char *const aniso_labels[] = {tr(S::off), "2x", "4x", "8x", "16x"};
            row(tr(S::widescreen), tr(S::widescreen_desc));
            ch |= toggle("##widescreen", p.widescreen);
            row(tr(S::msaa), tr(S::msaa_desc), p.msaa >= 4 ? heavy : nullptr);
            ch |= pills_int("msaa", p.msaa, aa_values, aa_labels, 4);
            row(tr(S::taa), tr(S::taa_desc));
            ch |= toggle("##taa", p.taa);
            row(tr(S::supersampling), tr(S::supersampling_desc), p.supersample >= 2 ? heavy : nullptr);
            ch |= pills_int("ss", p.supersample, ss_values, ss_labels, 3);
            static const char *const fsr_values[] = {"off", "ultra", "quality", "balanced", "performance"};
            const char *const fsr_labels[] = {tr(S::off), tr(S::fsr_ultra), tr(S::fsr_quality), tr(S::fsr_balanced), tr(S::fsr_performance)};
            row(tr(S::fsr), tr(S::fsr_desc));
            std::string fsr = p.fsr;
            if (pills_str("fsr", fsr, fsr_values, fsr_labels, 5)) choose_fsr(p, fsr), ch = true;   /* one upscaler at a time */
            /* native: the full resolution, anti-aliasing only */
            static const char *const tup_values[] = {"off", "native", "ultra", "quality", "balanced", "performance"};
            const char *const tup_labels[] = {tr(S::off), tr(S::taa_upscale_native), tr(S::fsr_ultra), tr(S::fsr_quality), tr(S::fsr_balanced),
                                              tr(S::fsr_performance)};
            row(tr(S::taa_upscale), tr(S::taa_upscale_desc), p.taa_upscale == "native" ? heavy : nullptr);
            std::string tup = p.taa_upscale;
            if (pills_str("taa-upscale", tup, tup_values, tup_labels, 6)) choose_taa_upscale(p, tup), ch = true;
            /* AMD FSR 3.1 always on offer (not only under temporal upscaling): picking it turns that on */
            static const char *const ups_values[] = {"taa", "fsr3"};
            const char *const ups_labels[] = {tr(S::upscaler_taa), tr(S::upscaler_fsr3)};
            row(tr(S::upscaler), tr(S::upscaler_desc));
            std::string ups = upscaler_shown(p);
            if (pills_str("upscaler", ups, ups_values, ups_labels, 2)) choose_upscaler(p, ups), ch = true;
            if (p.taa_upscale != "off") {
                row(tr(S::dynres), tr(S::dynres_desc));
                ch |= toggle("##dynres", p.dynres);
            }
            if (p.taa || p.taa_upscale != "off") /* runtime/src/taa.h TAA_SHARPNESS_DEFAULT */
                ch |= hud_slider(tr(S::taa_sharpness), "##taa-sharpness", p.taa_sharpness, TAA_SHARPNESS_SHOWN, 0.0f, 1.0f, "%.2f", tr(S::taa_sharpness_desc));
            row(tr(S::vrs), tr(S::vrs_desc));
            ch |= toggle("##vrs", p.vrs);
            ch |= hud_slider(tr(S::saturation), "##saturation", p.saturation, 1.0f, 0.5f, 2.0f, "%.2f", tr(S::saturation_desc));
            ch |= hud_slider(tr(S::camera_shake), "##camera-shake", p.camera_shake, 1.0f, 0.0f, 2.0f, "%.2f", tr(S::camera_shake_desc));
            static const char *const hdr_values[] = {"off", "auto", "on"};
            const char *const hdr_labels[] = {tr(S::off), tr(S::hdr_auto), tr(S::hdr_on)};
            row(tr(S::hdr), tr(S::hdr_desc));
            ch |= pills_str("hdr", p.hdr, hdr_values, hdr_labels, 3);
            if (p.hdr != "off") {
                row(tr(S::hdr_peak), tr(S::hdr_peak_desc));
                ch |= slider_int("##hdr-peak", p.hdr_peak, 400, 10000, "%d nits");
                row(tr(S::hdr_paper_white), tr(S::hdr_paper_white_desc));
                ch |= slider_int("##hdr-paper-white", p.hdr_paper_white, 80, 500, "%d nits");
            }
            row(tr(S::texfilter), tr(S::texfilter_desc));
            ch |= pills_int("aniso", p.aniso, aniso_values, aniso_labels, 5);
            static const int sharp_values[] = {0, 25, 50, 75, 100};
            const char *const sharp_labels[] = {tr(S::off), "25", "50", "75", "100"};
            row(tr(S::sharpness), tr(S::sharpness_desc));
            ch |= pills_int("sharpen", p.sharpen, sharp_values, sharp_labels, 5);
            static const int draw_values[] = {1, 2, 3, 4};
            const char *const draw_labels[] = {tr(S::draw_original), tr(S::draw_far), tr(S::draw_farther), tr(S::draw_max)};
            row(tr(S::draw_distance), tr(S::draw_distance_desc), p.draw_distance >= 4 ? heavy : nullptr);
            ch |= pills_int("draw-distance", p.draw_distance, draw_values, draw_labels, 4);
            row(tr(S::sharp_faces), tr(S::sharp_faces_desc));
            ch |= toggle("##sharp-faces", p.sharp_faces);
            if (sharp_faces_over_pack_offered(p)) {
                row(tr(S::sharp_faces_over_pack), tr(S::sharp_faces_over_pack_desc));
                ch |= toggle("##sharp-faces-over-pack", p.sharp_faces_over_pack);
            }
            row(tr(S::movie_hd), tr(S::movie_hd_desc));
            ch |= toggle("##movie_hd", p.movie_hd);
            static const int fif_values[] = {0, 1, 2, 3};
            const char *const fif_labels[] = {tr(S::auto_mode), "1", "2", "3"};
            row(tr(S::fif), tr(S::fif_desc));
            ch |= pills_int("fif", p.frames_in_flight, fif_values, fif_labels, 4);
            end_rows();
        }
        end_card();
    }
    if (begin_group("group-lighting", S::group_lighting, S::group_lighting_hint, display_groups[GROUP_LIGHTING])) {
        if (begin_rows("lighting-rows")) {
            row(tr(S::lamp_lights), tr(S::lamp_lights_desc));
            ch |= toggle("##lamp-lights", p.lamp_lights);
            if (p.lamp_lights)
                ch |= hud_slider(tr(S::lamp_lights_strength), "##lamp-lights-strength", p.lamp_lights_strength, 1.0f, 0.1f, 3, "%.1f",
                                 tr(S::lamp_lights_strength_desc));
            row(tr(S::lamp_flicker), tr(S::lamp_flicker_desc));
            ch |= toggle("##lamp-flicker", p.lamp_flicker);
            /* Bounce lighting: rides on GTAO's passes, so it says so when that is off. */
            row(tr(S::ssgi), tr(S::ssgi_desc), p.ssgi && !ssgi_used(p) ? tr(S::ssgi_needs_gtao) : nullptr);
            ch |= toggle("##ssgi", p.ssgi);
            if (p.ssgi) {
                static const char *const sq_values[] = {"low", "medium", "high"};
                const char *const sq_labels[] = {tr(S::gtao_low), tr(S::gtao_medium), tr(S::gtao_high)};
                row(tr(S::ssgi_quality), tr(S::ssgi_quality_desc));
                ch |= pills_str("ssgi-quality", p.ssgi_quality, sq_values, sq_labels, 3);
                ch |= hud_slider(tr(S::ssgi_strength), "##ssgi-strength", p.ssgi_strength, 1.0f, 0.1f, 3, "%.1f", tr(S::ssgi_strength_desc));
            }
            row(tr(S::level_lights), tr(S::level_lights_desc));
            ch |= toggle("##level-lights", p.level_lights);
            if (p.level_lights) {
                row(tr(S::level_lights_cheap), tr(S::level_lights_cheap_desc));
                ch |= toggle("##level-lights-cheap", p.level_lights_cheap);
            }
            row(tr(S::fire_light), tr(S::fire_light_desc));
            ch |= toggle("##fire-light", p.fire_light);
            row(tr(S::fight_fx), tr(S::fight_fx_desc));
            ch |= toggle("##fight-fx", p.fight_fx);
            row(tr(S::hit_impact), tr(S::hit_impact_desc));
            ch |= toggle("##hit-impact", p.hit_impact);
            row(tr(S::fire_smoke), tr(S::fire_smoke_desc));
            ch |= toggle("##fire-smoke", p.fire_smoke);
            row(tr(S::fresh_paint), tr(S::fresh_paint_desc));
            ch |= toggle("##fresh-paint", p.fresh_paint);
            row(tr(S::broken_glass), tr(S::broken_glass_desc));
            ch |= toggle("##broken-glass", p.broken_glass);
            row(tr(S::neon_glow), tr(S::neon_glow_desc));
            ch |= toggle("##neon-glow", p.neon_glow);
            if (p.neon_glow)
                ch |= hud_slider(tr(S::neon_glow_strength), "##neon-glow-strength", p.neon_glow_strength, 1.25f, 0.1f, 3, "%.2f",
                                 tr(S::neon_glow_strength_desc));
            row(tr(S::char_lighting), tr(S::char_lighting_desc));
            ch |= toggle("##char-lighting", p.char_lighting);
            if (p.char_lighting) {
                row(tr(S::hair), tr(S::hair_desc));
                ch |= toggle("##hair", p.hair);
                row(tr(S::skin), tr(S::skin_desc));
                ch |= toggle("##skin", p.skin);
                row(tr(S::eyes), tr(S::eyes_desc));
                ch |= toggle("##eyes", p.eyes);
                row(tr(S::cloth), tr(S::cloth_desc));
                ch |= toggle("##cloth", p.cloth);
                row(tr(S::wet_chars), tr(S::wet_chars_desc));
                ch |= toggle("##wet-chars", p.wet_chars);
                row(tr(S::fight_sweat), tr(S::fight_sweat_desc));
                ch |= toggle_if("##fight-sweat", p.fight_sweat, p.skin);
                /* realistic lighting needs the char-maps folder next to the game (add_char_maps_pack) */
                row(tr(S::char_pbr), tr(S::char_pbr_desc), g_char_maps ? nullptr : tr(S::char_maps_missing));
                ch |= toggle_if("##char-pbr", p.char_pbr, g_char_maps);
                row(tr(S::char_hair), tr(S::char_hair_desc));
                ch |= toggle_if("##char-hair", p.char_hair, g_char_maps && p.char_pbr);
            }
            row(tr(S::world_lighting), tr(S::world_lighting_desc));
            ch |= toggle("##world-lighting", p.world_lighting);
            row(tr(S::normal_maps), tr(S::normal_maps_desc), p.normal_maps && !app.relief_pack ? tr(S::relief_pack_missing) : nullptr);
            ch |= toggle("##normal-maps", p.normal_maps);
            if (p.normal_maps) {
                row(tr(S::dry_highlights), tr(S::dry_highlights_desc));
                ch |= toggle("##dry-highlights", p.dry_highlights);
                row(tr(S::parallax), tr(S::parallax_desc));
                ch |= toggle("##parallax", p.parallax);
            }
            row(tr(S::light_shafts), tr(S::light_shafts_desc));
            ch |= toggle("##light-shafts", p.light_shafts);
            if (p.light_shafts) {
                row(tr(S::light_shafts_cheap), tr(S::light_shafts_cheap_desc));
                ch |= toggle("##light-shafts-cheap", p.light_shafts_cheap);
            }
            row(tr(S::volfog), tr(S::volfog_desc));
            ch |= toggle("##volfog", p.volfog);
            if (p.volfog) {
                static const char *const vf_values[] = {"low", "medium", "high"};
                const char *const vf_labels[] = {tr(S::volfog_low), tr(S::volfog_medium), tr(S::volfog_high)};
                row(tr(S::volfog_quality), tr(S::volfog_quality_desc));
                std::string q = p.volfog_quality.empty() ? "high" : p.volfog_quality;
                if (pills_str("volfog-quality", q, vf_values, vf_labels, 3)) p.volfog_quality = q == "high" ? "" : q, ch = true;
                row(tr(S::interior_smoke), tr(S::interior_smoke_desc));
                ch |= toggle("##interior-smoke", p.interior_smoke);
            }
            end_rows();
        }
        end_card();
    }
    if (begin_group("group-shadows", S::group_shadows, S::group_shadows_hint, display_groups[GROUP_SHADOWS])) {
        if (begin_rows("shadow-rows")) {
            static const int shadow_values[] = {1, 2, 4};
            const char *const shadow_labels[] = {tr(S::shadow_normal), tr(S::shadow_high), tr(S::shadow_ultra)};
            row(tr(S::shadow_quality), tr(S::shadow_quality_desc), p.shadow_scale >= 4 ? heavy : nullptr);
            ch |= pills_int("shadow", p.shadow_scale, shadow_values, shadow_labels, 3);
            row(tr(S::soft_shadows), tr(S::soft_shadows_desc));
            ch |= toggle("##soft", p.shadow_soft);
            row(tr(S::shadow_range), tr(S::shadow_range_desc));
            ch |= toggle("##shadow-range", p.shadow_range);
            row(tr(S::contact_shadows), tr(S::contact_shadows_desc));
            ch |= toggle("##contact-shadows", p.contact_shadows);
            row(tr(S::ssao), tr(S::ssao_desc));
            ch |= toggle("##ssao", p.ssao);
            if (p.ssao) {
                ch |= hud_slider(tr(S::ssao_strength), "##ssao-strength", p.ssao_strength, 0.8f, 0.1f, 2, "%.1f", tr(S::ssao_strength_desc));
                static const char *const mode_values[] = {"classic", "gtao"};
                const char *const mode_labels[] = {tr(S::ssao_classic), tr(S::ssao_gtao)};
                row(tr(S::ssao_mode), tr(S::ssao_mode_desc));
                ch |= pills_str("ssao-mode", p.ssao_mode, mode_values, mode_labels, 2);
                if (p.ssao_mode == "gtao") {
                    static const char *const q_values[] = {"low", "medium", "high"};
                    const char *const q_labels[] = {tr(S::gtao_low), tr(S::gtao_medium), tr(S::gtao_high)};
                    row(tr(S::gtao_quality), tr(S::gtao_quality_desc));
                    ch |= pills_str("gtao-quality", p.gtao_quality, q_values, q_labels, 3);
                }
            }
            row(tr(S::lamp_shadows), tr(S::lamp_shadows_desc));
            ch |= toggle("##lamp-shadows", p.lamp_shadows);
            if (p.lamp_shadows) {
                row(tr(S::rt_shadows), tr(S::rt_shadows_desc), p.render64 ? nullptr : tr(S::rt_shadows_needs_render64));
                ch |= toggle_if("##rt-shadows", p.rt_shadows, p.render64);
                if (p.rt_shadows && p.render64) {
                    row(tr(S::rt_world_shadows), tr(S::rt_world_shadows_desc));
                    ch |= toggle("##rt-world-shadows", p.rt_world_shadows);
                    const bool refl = rt_reflections_offered(p);
                    row(tr(S::rt_reflections), tr(S::rt_reflections_desc), refl ? nullptr : tr(S::rt_reflections_needs_sssr));
                    ch |= toggle_if("##rt-reflections", p.rt_reflections, refl);
                }
            }
            row(tr(S::world_shadows), tr(S::world_shadows_desc));
            ch |= toggle("##world-shadows", p.world_shadows);
            if (p.world_shadows) {
                row(tr(S::world_shadows_low), tr(S::world_shadows_low_desc));
                ch |= toggle("##world-shadows-low", p.world_shadows_low);
            }
            if (p.lamp_shadows || p.world_shadows) {
                row(tr(S::shadow_pcss), tr(S::shadow_pcss_desc));
                ch |= toggle("##shadow-pcss", p.shadow_pcss);
            }
            end_rows();
        }
        end_card();
    }
    if (begin_group("group-effects", S::group_effects, S::group_effects_hint, display_groups[GROUP_EFFECTS])) {
        if (begin_rows("effect-rows")) {
            row(tr(S::rain_hd), tr(S::rain_hd_desc));
            ch |= toggle("##rain-hd", p.rain_hd);
            if (p.rain_hd) {
                row(tr(S::rain_puddles), tr(S::rain_puddles_desc));
                ch |= toggle("##rain-puddles", p.rain_puddles);
                row(tr(S::wet_light_streaks), tr(S::wet_light_streaks_desc));
                ch |= toggle("##wet-light-streaks", p.wet_light_streaks);
                row(tr(S::rain_water), tr(S::rain_water_desc));
                ch |= toggle("##rain-water", p.rain_water);
                if (p.rain_puddles) {
                    row(tr(S::wet_footprints), tr(S::wet_footprints_desc));
                    ch |= toggle("##wet-footprints", p.wet_footprints);
                }
                row(tr(S::materials), tr(S::materials_desc));
                ch |= toggle("##materials", p.materials);
            }
            row(tr(S::damp_streets), tr(S::damp_streets_desc));
            ch |= toggle("##damp-streets", p.damp_streets);
            if (p.rain_hd || p.damp_streets) {
                static const char *const refl_values[] = {"classic", "sssr"};
                const char *const refl_labels[] = {tr(S::reflections_classic), tr(S::reflections_sssr)};
                row(tr(S::reflections), tr(S::reflections_desc));
                ch |= pills_str("reflections", p.reflections, refl_values, refl_labels, 2);
            }
            if (p.neon_glow) {
                row(tr(S::neon_reflections), tr(S::neon_reflections_desc));
                ch |= toggle("##neon-reflections", p.neon_reflections);
            }
            row(tr(S::bloom), tr(S::bloom_desc));
            ch |= toggle("##bloom", p.bloom);
            if (p.bloom)
                ch |= hud_slider(tr(S::bloom_strength), "##bloom-strength", p.bloom_strength, 0.6f, 0.1f, 3, "%.1f", tr(S::bloom_strength_desc));
            row(tr(S::lens_flares), tr(S::lens_flares_desc));
            ch |= toggle("##lens-flares", p.lens_flares);
            row(tr(S::filmic), tr(S::filmic_desc));
            ch |= toggle("##filmic", p.filmic);
            row(tr(S::auto_exposure), tr(S::auto_exposure_desc));
            ch |= toggle("##auto-exposure", p.auto_exposure);
            row(tr(S::cutscene_dof), tr(S::cutscene_dof_desc));
            ch |= toggle("##cutscene-dof", p.cutscene_dof);
            row(tr(S::motion_blur), tr(S::motion_blur_desc));
            ch |= toggle("##motion-blur", p.motion_blur);
            row(tr(S::sky_hd), tr(S::sky_hd_desc));
            ch |= toggle("##sky-hd", p.sky_hd);
            row(tr(S::skyline_3d), tr(S::skyline_3d_desc), p.sky_hd ? nullptr : tr(S::skyline_3d_needs_sky));
            ch |= toggle_if("##skyline-3d", p.skyline_3d, p.sky_hd);
            row(tr(S::soft_particles), tr(S::soft_particles_desc));
            ch |= toggle("##soft-particles", p.soft_particles);
            static const int fx_values[] = {1, 2, 4};
            const char *const fx_labels[] = {tr(S::fx_normal), tr(S::fx_more), tr(S::fx_max)};
            row(tr(S::fx_scale), tr(S::fx_scale_desc));
            ch |= pills_int("fx", p.fx_scale, fx_values, fx_labels, 3);
            end_rows();
        }
        end_card();
    }
    if (scroll_to_counter) display_groups[GROUP_INTERFACE] = true;
    if (begin_group("group-interface", S::group_interface, S::group_interface_hint, display_groups[GROUP_INTERFACE])) {
        if (begin_rows("hud-rows")) {
            static const char *const values[] = {"original", "hd", "hd-glass", "glass"};
            const char *const titles[] = {tr(S::original), "HD", tr(S::hud_hdglass), tr(S::hud_glass)};
            const char *const descs[] = {
                tr(S::hud_original_desc),
                tr(S::hud_hd_desc),
                tr(S::hud_hdglass_desc),
                tr(S::hud_glass_desc),
            };
            int sel = -1;
            for (int i = 0; i < 4; i++)
                if (p.hud_style == values[i]) sel = i;
            row(tr(S::health_bars), sel >= 0 ? descs[sel] : tr(S::health_bars_desc));
            if (pills("hud", sel, titles, 4)) p.hud_style = values[sel], ch = true;
            bool hd = p.hud_style == "hd" || p.hud_style == "hd-glass", glass = p.hud_style == "hd-glass";
            if (hd) {
                row(tr(S::customize_bars), tr(S::customize_bars_desc));
                toggle("##customize", app.hud_customize);
            }
            if (hd && app.hud_customize) {
                ch |= hud_slider(tr(S::empty_opacity), "##track", p.hud_track_opacity, glass ? 0.25f : 1, 0, 1, "%.2f",
                                 tr(S::empty_opacity_desc));
                ch |= hud_slider(tr(S::fill_opacity), "##fill", p.hud_fill_opacity, glass ? 0.6f : 1, 0, 1, "%.2f",
                                 tr(S::fill_opacity_desc));
                ch |= hud_slider(tr(S::frost), "##frost", p.hud_frost, glass ? 4 : 0, 0, 32, "%.1f", tr(S::frost_desc));
                ch |= hud_slider(tr(S::height), "##height", p.hud_height, 1, 0.5f, 4, "%.2fx", tr(S::height_desc));
                row(tr(S::reset), tr(S::reset_desc));
                if (right_button(tr(S::reset_bars))) {
                    p.hud_track_opacity = p.hud_fill_opacity = p.hud_frost = p.hud_height = -1;
                    ch = true;
                }
            }
            row(tr(S::sharp_fonts), tr(S::sharp_fonts_desc));
            ch |= toggle("##sharp-fonts", p.sharp_fonts);
            end_rows();
        }
        ImGui::Dummy(ImVec2(0, 6));
        ImGui::PushFont(fonts.label);
        ImGui::TextUnformatted(tr(S::perf_overlay_section));
        ImGui::PopFont();
        if (scroll_to_counter) ImGui::SetScrollHereY(0.0f), scroll_to_counter = false;
        if (begin_rows("counter-rows")) {
            ch |= perf_overlay_rows(p, true);
            end_rows();
        }
        end_card();
    }
    return ch;
}

/* ---- Game ---- */

static bool page_game(App &app, Profile &p) {
    page_title(tr(S::page_game), tr(S::game_sub));
    bool ch = false;

    begin_card("files", tr(S::game_files));
    Problem pr = copy_problem(app.check);
    bool copy_ok = app.check.disc_ok && app.check.xbe.status == XbeStatus::Ok;
    if (copy_ok) status_line(col::good, tr(S::installed));
    else status_line(col::bad, pr.headline.empty() ? tr(S::files_not_found) : pr.headline);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 24);
    colored_line(col::dim, copy_ok ? from_install(app, p.disc) : tr(S::no_game_files), fonts.hint);
    ImGui::Dummy(ImVec2(0, 4));
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 24);
    const char *iso_label = app.iso.setup_open ? tr(S::hide_iso) : tr(S::install_iso);
    if (copy_ok ? ImGui::Button(iso_label) : accent_button(iso_label, ImVec2(0, 0), true)) app.iso.setup_open = !app.iso.setup_open;
    button_flow(tr(S::open_folder), 24);
    ImGui::BeginDisabled(!copy_ok);
    if (ImGui::Button(tr(S::open_folder)) && !open_with_desktop(from_install(app, p.disc)))
        app.message = trf(S::cannot_open, from_install(app, p.disc).c_str());
    ImGui::EndDisabled();
    button_flow(tr(S::run_wizard), 24);
    if (ImGui::Button(tr(S::run_wizard))) {
        app.wizard = true;
        app.wizard_step = 0;
    }
    if (app.iso.setup_open || app.iso.job) {
        ImGui::Dummy(ImVec2(0, 8));
        ch |= iso_panel(app, p);
    }
    ImGui::Dummy(ImVec2(0, 4));
    if (begin_rows("files-rows")) {
        row(tr(S::game_program), trf(S::exe_desc, GAME_EXE_NAME).c_str());
        ch |= path_row("exe", p.xbrun, trf(S::path_to, GAME_EXE_NAME).c_str(), false, trf(S::choose_x, GAME_EXE_NAME).c_str(),
                       app.check.xbrun_ok, tr(S::found),
                       p.xbrun.empty() ? tr(S::not_chosen) : tr(S::not_found));
        row(tr(S::game_folder), tr(S::game_folder_desc));
        std::string disc_state = p.disc.empty() ? tr(S::not_chosen) : app.check.disc_ok ? xbe_plain(app.check.xbe) : tr(S::folder_not_exist);
        ch |= path_row("disc", p.disc, tr(S::folder_with_xbe), true, tr(S::choose_copy_folder), copy_ok,
                       disc_state.c_str(), disc_state.c_str());
        row(tr(S::save_folder), tr(S::save_folder_desc));
        ch |= path_row("hdd", p.hdd, tr(S::save_default_hint), true, tr(S::choose_save), app.check.hdd_ok,
                       p.hdd.empty() ? tr(S::default_dir) : tr(S::found), tr(S::not_found));
        end_rows();
    }
    end_card();

    begin_card("text", tr(S::lang_text));
    if (begin_rows("text-rows")) {
        row(tr(S::game_language), tr(S::game_language_desc));
        ch |= pills_str("lang", p.language, LANG_VALUES, LANG_LABELS, 5);
        row(tr(S::fix_typos), tr(S::fix_typos_desc));
        ch |= toggle("##typos", p.text_fixes);
        row(tr(S::spray), tr(S::spray_desc));
        ch |= slider_int("##spray", p.spray_time, SPRAY_TIME_MIN, SPRAY_TIME_MAX, "%d%%");
        row(tr(S::skip_intro), tr(S::skip_intro_desc));
        ch |= toggle("##skip-intro", p.skip_intro);
        end_rows();
    }
    end_card();

    begin_card("gameplay", tr(S::gameplay_card));
    if (begin_rows("gameplay-rows")) {
        row(tr(S::script_fixes), tr(S::script_fixes_desc));
        ch |= toggle("##script-fixes", p.script_fixes);
        row(tr(S::smart_allies), tr(S::smart_allies_desc));
        ch |= toggle("##smart-allies", p.smart_allies);
        row(tr(S::enemy_tactics), tr(S::enemy_tactics_desc));
        ch |= toggle("##enemy-tactics", p.enemy_tactics);
        end_rows();
    }
    end_card();

    begin_card("sound", tr(S::sound_card));
    if (begin_rows("sound-rows")) {
        row(tr(S::dialogue_volume), tr(S::dialogue_volume_desc));
        ch |= slider_int("##dialogue-volume", p.dialogue_volume, AUDIO_VOLUME_MIN_DB, AUDIO_VOLUME_MAX_DB, "%+d dB");
        row(tr(S::music_volume), tr(S::music_volume_desc));
        ch |= slider_int("##music-volume", p.music_volume, AUDIO_VOLUME_MIN_DB, AUDIO_VOLUME_MAX_DB, "%+d dB");
        row(tr(S::sfx_volume), tr(S::sfx_volume_desc));
        ch |= slider_int("##sfx-volume", p.sfx_volume, AUDIO_VOLUME_MIN_DB, AUDIO_VOLUME_MAX_DB, "%+d dB");
        row(tr(S::audio_hrtf), tr(S::audio_hrtf_desc));
        ch |= toggle("##audio-hrtf", p.audio_hrtf);
        row(tr(S::audio_occlusion), tr(S::audio_occlusion_desc));
        ch |= toggle("##audio-occlusion", p.audio_occlusion);
        row(tr(S::audio_reverb_geo), tr(S::audio_reverb_geo_desc));
        ch |= toggle("##audio-reverb-geo", p.audio_reverb_geo);
        row(tr(S::audio_pathing), tr(S::audio_pathing_desc));
        ch |= toggle("##audio-pathing", p.audio_pathing);
        row(tr(S::audio_air), tr(S::audio_air_desc));
        ch |= toggle("##audio-air", p.audio_air);
        end_rows();
    }
    end_card();

    begin_card("addons", tr(S::addons));
    if (begin_rows("addon-rows")) {
        row(tr(S::texture_pack), tr(S::pack_optional));
        ch |= path_row("texpack", p.texture_pack, tr(S::no_texture_pack), true, tr(S::choose_texpack),
                       p.texture_pack.empty() ? -1 : app.check.texpack_ok);
        row(tr(S::sound_pack), tr(S::pack_optional));
        ch |= path_row("sndpack", p.sound_pack, tr(S::no_sound_pack), true, tr(S::choose_sndpack),
                       p.sound_pack.empty() ? -1 : app.check.sndpack_ok);
        row(tr(S::extra_args), tr(S::extra_args_desc));
        ch |= text_input("##extra", p.extra_args, tr(S::extra_args_hint));
        end_rows();
    }
    end_card();
    return ch;
}

/* ---- Controls ---- */

/* The actions the page lists, in groups (a group starts where `group` is set). */
static const struct { int control; S name; S group; bool starts; } ACTIONS[] = {
    {CTL_LS_UP, S::act_ls_up, S::group_move, true}, {CTL_LS_DOWN, S::act_ls_down, S::group_move, false},
    {CTL_LS_LEFT, S::act_ls_left, S::group_move, false}, {CTL_LS_RIGHT, S::act_ls_right, S::group_move, false},
    {CTL_X, S::act_x, S::group_actions, true}, {CTL_A, S::act_a, S::group_actions, false},
    {CTL_B, S::act_b, S::group_actions, false}, {CTL_Y, S::act_y, S::group_actions, false},
    {CTL_LT, S::act_lt, S::group_actions, false}, {CTL_RT, S::act_rt, S::group_actions, false},
    {CTL_BLACK, S::act_black, S::group_actions, false}, {CTL_WHITE, S::act_white, S::group_actions, false},
    {CTL_LTHUMB, S::act_lthumb, S::group_actions, false}, {CTL_RTHUMB, S::act_rthumb, S::group_actions, false},
    {CTL_SPIN, S::act_spin, S::group_actions, false}, {CTL_MASH, S::act_mash, S::group_actions, false},
    {CTL_RS_UP, S::act_rs_up, S::group_camera, true}, {CTL_RS_DOWN, S::act_rs_down, S::group_camera, false},
    {CTL_RS_LEFT, S::act_rs_left, S::group_camera, false}, {CTL_RS_RIGHT, S::act_rs_right, S::group_camera, false},
    {CTL_START, S::act_start, S::group_menus, true}, {CTL_BACK, S::act_back, S::group_menus, false},
    {CTL_UP, S::act_up, S::group_menus, false}, {CTL_DOWN, S::act_down, S::group_menus, false},
    {CTL_LEFT, S::act_left, S::group_menus, false}, {CTL_RIGHT, S::act_right, S::group_menus, false},
};

static const char *action_name(int control) {
    for (const auto &a : ACTIONS)
        if (a.control == control) return tr(a.name);
    return "?";
}

/* ImGui key -> runtime key code. */
static const struct { ImGuiKey imgui; int key; } KEYS[] = {
    {ImGuiKey_Space, ' '}, {ImGuiKey_Enter, '\r'}, {ImGuiKey_KeypadEnter, '\r'}, {ImGuiKey_Backspace, '\b'},
    {ImGuiKey_Tab, '\t'}, {ImGuiKey_UpArrow, KEY_UP}, {ImGuiKey_DownArrow, KEY_DOWN}, {ImGuiKey_LeftArrow, KEY_LEFT},
    {ImGuiKey_RightArrow, KEY_RIGHT}, {ImGuiKey_LeftShift, KEY_LSHIFT}, {ImGuiKey_RightShift, KEY_RSHIFT},
    {ImGuiKey_LeftCtrl, KEY_LCTRL}, {ImGuiKey_RightCtrl, KEY_RCTRL}, {ImGuiKey_LeftAlt, KEY_LALT}, {ImGuiKey_RightAlt, KEY_RALT},
    {ImGuiKey_Minus, '-'}, {ImGuiKey_Equal, '='}, {ImGuiKey_LeftBracket, '['}, {ImGuiKey_RightBracket, ']'},
    {ImGuiKey_Backslash, '\\'}, {ImGuiKey_Semicolon, ';'}, {ImGuiKey_Apostrophe, '\''}, {ImGuiKey_GraveAccent, '`'},
    {ImGuiKey_Comma, ','}, {ImGuiKey_Period, '.'}, {ImGuiKey_Slash, '/'}, {ImGuiKey_Escape, KEY_ESCAPE},
};

/* The key or mouse button pressed this frame (runtime code), or -1. */
static int pressed_key() {
    for (int i = 0; i < 26; i++)
        if (ImGui::IsKeyPressed((ImGuiKey)(ImGuiKey_A + i), false)) return 'a' + i;
    for (int i = 0; i < 10; i++)
        if (ImGui::IsKeyPressed((ImGuiKey)(ImGuiKey_0 + i), false)) return '0' + i;
    for (int i = 0; i < 12; i++)
        if (ImGui::IsKeyPressed((ImGuiKey)(ImGuiKey_F1 + i), false)) return KEY_F1 + i;
    for (const auto &k : KEYS)
        if (ImGui::IsKeyPressed(k.imgui, false)) return k.key;
    static const int mouse[5] = {MOUSE_LEFT, MOUSE_RIGHT, MOUSE_MIDDLE, MOUSE_X1, MOUSE_X2};
    for (int b = 0; b < 5; b++)
        if (ImGui::IsMouseClicked(b)) return mouse[b];
    if (ImGui::GetIO().MouseWheel != 0) return MOUSE_WHEEL;
    return -1;
}

/* A key's name in the UI language (letters, digits and symbols as they are). */
static std::string key_label(int key) {
    static const struct { int key; S name; } named[] = {
        {' ', S::key_space}, {'\r', S::key_enter}, {'\b', S::key_backspace}, {KEY_UP, S::key_up}, {KEY_DOWN, S::key_down},
        {KEY_LEFT, S::key_left}, {KEY_RIGHT, S::key_right}, {KEY_LSHIFT, S::key_shift}, {KEY_RSHIFT, S::key_rshift},
        {KEY_RCTRL, S::key_rctrl}, {KEY_RALT, S::key_ralt},
    };
    for (const auto &n : named)
        if (n.key == key) return tr(n.name);
    return key_display_name(key);
}

/* The in-game key cap symbols (runtime kbm_glyphs.c, same strokes): polylines of "xy" points on an
 * 8 x 8 grid, for the keys whose names are long; nullptr for the others. */
static const char *key_symbol_strokes(int key) {
    switch (key) {
    case KEY_LSHIFT: case KEY_RSHIFT: return "4084646828240440";
    case '\r': return "717515 331537";
    case '\t': return "0464 426446 8187";
    case '\b': return "042181872704 4365 6345";
    case ' ': return "13167673";
    default: return nullptr;
    }
}
static void draw_key_symbol(ImDrawList *dl, const char *strokes, ImVec2 o, float w, float h, ImU32 ink) {
    for (const char *g = strokes; *g;) {
        if (*g == ' ') { g++; continue; }
        ImVec2 pts[12];
        int n = 0;
        for (; g[0] && g[0] != ' ' && n < 12; g += 2) pts[n++] = ImVec2(o.x + (g[0] - '0') * w / 8, o.y + (g[1] - '0') * h / 8);
        dl->AddPolyline(pts, n, ink, ImDrawFlags_None, 1.5f);
    }
}

/* Key cap and mouse body (no white border, as in game): a raised grey over a darker lower lip. */
static const ImU32 KEY_BODY = IM_COL32(74, 76, 82, 255), KEY_LIP = IM_COL32(26, 27, 30, 255); /* kit_keycap's */

/* A small mouse with the bound button in Warriors red, w x h at p; no outline, dark button seams. */
static void draw_mouse(ImDrawList *dl, ImVec2 p, float w, float h, int key, ImU32 ink) {
    float r = w * 0.48f, split = p.y + h * 0.44f, cx = p.x + w / 2;
    ImU32 red = u32(col::accent);
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), KEY_BODY, r);
    if (key == MOUSE_LEFT) dl->AddRectFilled(p, ImVec2(cx, split), red, r, ImDrawFlags_RoundCornersTopLeft);
    if (key == MOUSE_RIGHT) dl->AddRectFilled(ImVec2(cx, p.y), ImVec2(p.x + w, split), red, r, ImDrawFlags_RoundCornersTopRight);
    dl->AddLine(ImVec2(cx, p.y), ImVec2(cx, split), KEY_LIP, 1.4f);
    dl->AddLine(ImVec2(p.x, split), ImVec2(p.x + w, split), KEY_LIP, 1.4f);
    ImVec2 wa(cx - w * 0.1f, p.y + h * 0.12f), wb(cx + w * 0.1f, p.y + h * 0.3f);
    dl->AddRectFilled(ImVec2(wa.x - 1, wa.y - 1), ImVec2(wb.x + 1, wb.y + 1), KEY_LIP, w * 0.1f + 1);
    dl->AddRectFilled(wa, wb, key == MOUSE_MIDDLE || key == MOUSE_WHEEL ? red : ink, w * 0.1f);
    if (key == MOUSE_X1 || key == MOUSE_X2) {
        float y = key == MOUSE_X2 ? split + h * 0.08f : split + h * 0.26f;
        dl->AddRectFilled(ImVec2(p.x - 2, y), ImVec2(p.x + 3, y + h * 0.13f), red, 2);
    }
}

/* A binding as a key cap or a mouse drawing, centred in a slot of size; returns nothing. */
static void draw_binding(ImDrawList *dl, ImVec2 a, ImVec2 size, int key, bool dim) {
    ImU32 ink = u32(dim ? col::dim : kitcol::key_ink);
    float h = 26, cy = a.y + size.y / 2 - 1;
    if (key_is_mouse(key)) {
        static const S names[] = {S::mouse_left, S::mouse_middle, S::mouse_right, S::mouse_back, S::mouse_forward, S::mouse_wheel};
        const char *label = tr(names[key - MOUSE_LEFT]);
        ImVec2 ts = ImGui::CalcTextSize(label);
        float total = 16 + 8 + ts.x, x = a.x + (size.x - total) / 2;
        draw_mouse(dl, ImVec2(x, cy - 12), 16, 24, key, ink);
        dl->AddText(ImVec2(x + 24, cy - ts.y / 2), ink, label);
        return;
    }
    std::string label = key_label(key);
    ImVec2 ts = ImGui::CalcTextSize(label.c_str());
    const char *sym = key_symbol_strokes(key);
    float sw = sym ? (key == ' ' ? 18.0f : 12.0f) : 0, gap = sym ? 5.0f : 0;
    float w = ts.x + sw + gap + 18 < h ? h : ts.x + sw + gap + 18;
    ImVec2 p(a.x + (size.x - w) / 2, cy - h / 2), q(p.x + w, p.y + h);
    kit_keycap(dl, p, q);
    float tx = p.x + (w - ts.x - sw - gap) / 2;
    if (sym) draw_key_symbol(dl, sym, ImVec2(tx, cy - 6), sw, 12, ink);
    dl->AddText(ImVec2(tx + sw + gap, p.y + (h - ts.y) / 2), ink, label.c_str());
}

/* The controller remap list: the 16 remappable actions, in the keyboard list's order and names. */
static const int PAD_ACTIONS[PAD_BUTTONS] = {CTL_X, CTL_A, CTL_B, CTL_Y, CTL_LT, CTL_RT, CTL_BLACK, CTL_WHITE, CTL_LTHUMB,
                                             CTL_RTHUMB, CTL_START, CTL_BACK, CTL_UP, CTL_DOWN, CTL_LEFT, CTL_RIGHT};

/* A controller input as printed on today's pads (Black and White are RB and LB). */
static std::string pad_button_label(int control) {
    switch (control) {
    case CTL_A: return "A";
    case CTL_B: return "B";
    case CTL_X: return "X";
    case CTL_Y: return "Y";
    case CTL_BLACK: return "RB";
    case CTL_WHITE: return "LB";
    case CTL_LT: return "LT";
    case CTL_RT: return "RT";
    case CTL_LTHUMB: return "L3";
    case CTL_RTHUMB: return "R3";
    case CTL_START: return "Start";
    case CTL_BACK: return "Back";
    case CTL_UP: return tr(S::act_up);
    case CTL_DOWN: return tr(S::act_down);
    case CTL_LEFT: return tr(S::act_left);
    case CTL_RIGHT: return tr(S::act_right);
    default: return "?";
    }
}

static void controls_notice(ControlsState &c, const std::string &text, bool warn) {
    c.notice = text;
    c.notice_warn = warn;
}

static void controls_save(App &app) {
    ControlsState &c = app.controls;
    if (app.read_only || c.path.empty()) return;
    std::string err;
    if (save_keymap(c.path, c.map, &err)) c.file_exists = true;
    else controls_notice(c, trf(S::save_failed, err.c_str()), true);
}

/* (Re)loads the key map when the profile's key map file changed. */
static void controls_sync(App &app, const Profile &p) {
    ControlsState &c = app.controls;
    std::string path = keymap_path(p);
    if (c.loaded && path == c.path) return;
    c = ControlsState();
    c.path = path;
    c.loaded = true;
    std::vector<std::string> warnings;
    c.file_exists = !path.empty() && load_keymap(path, c.map, &warnings);
    c.ignored = (int)warnings.size();
}

/* Controller button `button` now does `control` (the button that did it takes button's action). */
static void controls_pad_assign(App &app, int control, int button) {
    ControlsState &c = app.controls;
    c.pad_capture = -1;
    int other = c.map.pad_button_for(control);
    int prev = c.map.pad_assign(control, button);
    if (prev == -2) return;
    if (other >= 0 && other != button && prev >= 0)
        c.pad_notice = trf(S::pad_swapped, pad_button_label(button).c_str(), action_name(control), pad_button_label(other).c_str(), action_name(prev));
    else c.pad_notice = trf(S::pad_assigned, pad_button_label(button).c_str(), action_name(control));
    c.pad_notice_warn = false;
    controls_save(app);
}

/* The Controller buttons card: each action's controller button, chosen by a press or from a list. */
static void pad_remap_card(App &app) {
    ControlsState &c = app.controls;
    ImGuiIO &io = ImGui::GetIO();
    begin_card("padremap", tr(S::padremap_card));
    colored_line(col::dim, tr(S::padremap_help), fonts.hint);
    if (!c.pad_notice.empty()) colored_line(c.pad_notice_warn ? col::warn : col::good, c.pad_notice);
    if (ImGui::Button((std::string(tr(S::reset_defaults)) + "##pad").c_str())) {
        c.map.pad_reset();
        c.pad_capture = -1;
        c.pad_notice = tr(S::padremap_reset_done);
        c.pad_notice_warn = false;
        controls_save(app);
    }
    if (begin_rows("padremap-rows")) {
        row(tr(S::swap_sticks), tr(S::swap_sticks_desc));
        if (toggle("##swap-sticks", c.map.swap_sticks)) controls_save(app);
        end_rows();
    }
    ImGui::Dummy(ImVec2(0, 4));
    const float slot_w = 150, slot_h = 34;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    bool picking = false;
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(0, 3));
    if (ImGui::BeginTable("pad-actions", 2, ImGuiTableFlags_None)) {
        ImGui::TableSetupColumn("action", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("button", ImGuiTableColumnFlags_WidthFixed, slot_w + 8);
        for (int control : PAD_ACTIONS) {
            int button = c.map.pad_button_for(control);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            float y = ImGui::GetCursorPosY();
            ImGui::SetCursorPosY(y + (slot_h - ImGui::GetTextLineHeight()) / 2);
            ImGui::TextUnformatted(action_name(control));
            if (button < 0) {
                ImGui::SameLine(0, 10);
                ImGui::TextColored(col::warn, "%s", tr(S::not_bound));
            }
            ImGui::TableSetColumnIndex(1);
            ImGui::PushID(control);
            ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + slot_w, a.y + slot_h);
            if (ImGui::InvisibleButton("##padslot", ImVec2(slot_w, slot_h))) {
                c.pad_capture = control;
                c.pad_armed = false;
                ImGui::OpenPopup("##padpick");
            }
            bool hovered = ImGui::IsItemHovered(), open = c.pad_capture == control;
            focus_ring(dl, a, b, 8);
            dl->AddRectFilled(a, b, u32(open ? col::accent : hovered ? col::hover : col::well, open ? 0.35f : 1), 8);
            if (button >= 0) {
                std::string label = pad_button_label(button);
                ImVec2 ts = ImGui::CalcTextSize(label.c_str());
                float w = ts.x + 20 < 30 ? 30 : ts.x + 20, h = 26, cy = a.y + slot_h / 2;
                ImVec2 p(a.x + (slot_w - w) / 2, cy - h / 2), q(p.x + w, p.y + h);
                ImU32 ink = u32(button != control ? col::accent_text : col::text);
                dl->AddRectFilled(p, q, u32(col::sidebar_solid), h / 2);
                dl->AddRect(p, q, ink, h / 2, 0, 1.4f);
                dl->AddText(ImVec2(p.x + (w - ts.x) / 2, p.y + (h - ts.y) / 2), ink, label.c_str());
            }
            if (ImGui::BeginPopup("##padpick")) {
                picking = true;
                ImGui::TextUnformatted(trf(S::padremap_press, action_name(control)).c_str());
                if (!app.pad.connected) colored_line(col::dim, tr(S::padremap_no_pad), fonts.hint);
                int pressed = app.pad.connected ? pad_input_pressed(app.pad.button, app.pad.axis) : -1;
                if (pressed < 0) c.pad_armed = true;   /* a press counts only after everything was let go */
                else if (c.pad_armed) {
                    controls_pad_assign(app, control, pressed);
                    ImGui::CloseCurrentPopup();
                }
                for (int pick : PAD_ACTIONS)
                    if (c.pad_capture == control && ImGui::Selectable(pad_button_label(pick).c_str(), pick == button)) {
                        controls_pad_assign(app, control, pick);
                        ImGui::CloseCurrentPopup();
                    }
                ImGui::EndPopup();
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::PopStyleVar();
    if (!picking) c.pad_capture = -1;
    /* the pad press must not also drive the launcher's gamepad navigation */
    if (c.pad_capture >= 0) io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableGamepad;
    else if (!app.padmap.active) io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    end_card();
}

/* Applies a captured key to the action being captured. */
static void controls_bind(App &app, int key) {
    ControlsState &c = app.controls;
    int control = c.capture_control;
    c.capture_control = -1;
    if (key == KEY_ESCAPE) return;
    if (key_reserved(key)) return controls_notice(c, tr(S::key_reserved), true);
    if (key == MOUSE_WHEEL && control == CTL_SPIN) return controls_notice(c, tr(S::wheel_no_spin), true);
    std::vector<int> keys = c.map.keys_for(control);
    if (c.capture_slot < (int)keys.size() && keys[c.capture_slot] != key) c.map.unbind(keys[c.capture_slot]);
    int prev = c.map.bind(key, control);
    if (prev >= 0 && prev != control)
        controls_notice(c, trf(S::key_moved, key_label(key).c_str(), action_name(prev), action_name(control)), true);
    else c.notice.clear();
    controls_save(app);
}

/* ---- the controller preview and set-up (padmap.h) ---- */

static const float PAD_W = 360, PAD_H = 200;

/* The pad drawing, an Xbox-style controller (no marks): the live state of pad, and a pulsing ring
 * on part (PadTarget::part, -1 none; 100 + an axis: that stick with an arrow in the asked
 * direction). Buttons: 0 A, 1 B, 2 X, 3 Y, 4 Back (View), 5 Guide, 6 Start (Menu), 7/8 stick
 * clicks, 9/10 LB/RB, 11-14 D-pad up, down, left, right; axes 0-3 sticks, 4/5 LT/RT. It fits in
 * PAD_W x (PAD_H - 40). */
static void draw_pad(ImDrawList *dl, ImVec2 o, const PadView &pad, int part) {
    float W = PAD_W, cx = o.x + W / 2;
    /* body: an opaque theme colour, so the overlapping shapes of the outline pass do not show */
    ImU32 ink = u32(col::dim), on = u32(col::accent), body = u32(col::sidebar_solid);
    ImU32 cap = IM_COL32(40, 43, 50, 255), cap_top = IM_COL32(84, 88, 98, 255);
    float pulse = 0.55f + 0.45f * std::sin((float)ImGui::GetTime() * 6);
    ImU32 hl = u32(col::accent_text, pulse);
    auto at = [&](float x, float y) { return ImVec2(o.x + x, o.y + y); };
    auto ring = [&](ImVec2 c0, float r) { dl->AddCircle(c0, r + 5, hl, 0, 3); };
    auto ring_rect = [&](ImVec2 a, ImVec2 b) { dl->AddRect(ImVec2(a.x - 4, a.y - 4), ImVec2(b.x + 4, b.y + 4), hl, 6, 0, 3); };
    ImFont *font = ImGui::GetFont();
    float small = ImGui::GetFontSize() * 0.78f;
    /* A small label at pad coordinates: right-aligned at x (align 1) or left-aligned (0), centred on y. */
    auto label = [&](const char *t, float x, float y, float align, bool lit) {
        ImVec2 ts = font->CalcTextSizeA(small, FLT_MAX, 0, t);
        dl->AddText(font, small, ImVec2(o.x + x - ts.x * align, o.y + y - ts.y / 2), lit ? u32(col::accent_text) : ink, t);
    };

    /* Triggers (behind the body, above the bumpers), with LT/RT. */
    for (int s = 0; s < 2; s++) {
        float t = pad.axis[4 + s], m = s ? -1.0f : 1.0f, edge = s ? W : 0;
        float tx0 = edge + m * 72, tx1 = edge + m * 120;
        ImVec2 ta = at(std::min(tx0, tx1), 0), tb = at(std::max(tx0, tx1), 22);
        dl->AddRectFilled(ta, tb, body, 8, ImDrawFlags_RoundCornersTop);
        if (t > 0.02f) dl->AddRectFilled(ta, ImVec2(tb.x, ta.y + (tb.y - ta.y) * std::min(t, 1.0f)), on, 8, ImDrawFlags_RoundCornersTop);
        dl->AddRect(ta, tb, ink, 8, ImDrawFlags_RoundCornersTop, 1.5f);
        if (part == 104 + s) ring_rect(ta, tb);
        label(s ? "RT" : "LT", edge + m * 66, 9, s ? 0.0f : 1.0f, t > 0.02f);
    }

    /* Body: the upper shell and two grips, outlined as one shape (ink grown by the line width
     * first, then the fill). */
    for (int pass = 0; pass < 2; pass++) {
        float g = pass ? 0 : 1.5f;
        ImU32 c = pass ? body : ink;
        dl->AddRectFilled(at(30 - g, 26 - g), at(W - 30 + g, 112 + g), c, 38 + g);
        dl->AddEllipseFilled(at(70, 110), ImVec2(32 + g, 45 + g), c, 0.5f);
        dl->AddEllipseFilled(at(W - 70, 110), ImVec2(32 + g, 45 + g), c, -0.5f);
        dl->AddEllipseFilled(at(W / 2, 106), ImVec2(100 + g, 20 + g), c);
    }

    /* Bumpers: wide bars on the top edge, with LB/RB. */
    for (int s = 0; s < 2; s++) {
        float m = s ? -1.0f : 1.0f, edge = s ? W : 0, bx0 = edge + m * 50, bx1 = edge + m * 138;
        ImVec2 sa = at(std::min(bx0, bx1), 18), sb = at(std::max(bx0, bx1), 31);
        dl->AddRectFilled(sa, sb, pad.button[9 + s] ? on : body, 6.5f);
        dl->AddRect(sa, sb, ink, 6.5f, 0, 1.5f);
        if (part == 9 + s) ring_rect(sa, sb);
        label(s ? "RB" : "LB", edge + m * 44, 25, s ? 0.0f : 1.0f, pad.button[9 + s]);
    }

    auto stick = [&](ImVec2 c0, float ax, float ay, bool click, int button, int axis) {
        dl->AddCircleFilled(c0, 20, cap);
        dl->AddCircle(c0, 20, ink, 0, 1.5f);
        ImVec2 top(c0.x + ax * 9, c0.y + ay * 9);
        dl->AddCircleFilled(top, 13, click ? on : cap_top);
        dl->AddCircle(top, 13, IM_COL32(0, 0, 0, 120), 0, 1.5f);
        if (part == button) ring(c0, 20);
        if (part == 100 + axis || part == 101 + axis) {   /* the asked direction: right, or up */
            ring(c0, 20);
            ImVec2 d = part == 100 + axis ? ImVec2(1, 0) : ImVec2(0, -1), n(-d.y, d.x);
            ImVec2 tip(c0.x + d.x * 40, c0.y + d.y * 40), base(c0.x + d.x * 30, c0.y + d.y * 30);
            dl->AddTriangleFilled(tip, ImVec2(base.x + n.x * 7, base.y + n.y * 7), ImVec2(base.x - n.x * 7, base.y - n.y * 7), hl);
        }
    };
    stick(at(94, 62), pad.axis[0], pad.axis[1], pad.button[7], 7, 0);        /* left stick: upper left */
    stick(at(W - 134, 104), pad.axis[2], pad.axis[3], pad.button[8], 8, 2);  /* right stick: lower right */

    /* D-pad (lower left): a cross whose arms light up. */
    ImVec2 d = at(134, 104);
    const ImVec2 dirs[4] = {ImVec2(0, -1), ImVec2(0, 1), ImVec2(-1, 0), ImVec2(1, 0)};
    auto arm = [&](int i, float grow) {
        ImVec2 a(d.x + dirs[i].x * 15, d.y + dirs[i].y * 15), w(dirs[i].y ? 5.5f : 0, dirs[i].x ? 5.5f : 0);
        ImVec2 lo(std::min(d.x, a.x) - w.x - grow, std::min(d.y, a.y) - w.y - grow);
        ImVec2 hi(std::max(d.x, a.x) + w.x + grow, std::max(d.y, a.y) + w.y + grow);
        return std::make_pair(lo, hi);
    };
    for (int i = 0; i < 4; i++) dl->AddRectFilled(arm(i, 1.5f).first, arm(i, 1.5f).second, ink, 3);
    for (int i = 0; i < 4; i++) dl->AddRectFilled(arm(i, 0).first, arm(i, 0).second, cap, 2);
    for (int i = 0; i < 4; i++) {
        ImVec2 a(d.x + dirs[i].x * 9.5f, d.y + dirs[i].y * 9.5f);
        if (pad.button[11 + i]) dl->AddRectFilled(ImVec2(a.x - 5, a.y - 5), ImVec2(a.x + 5, a.y + 5), on, 2);
        if (part == 11 + i) ring_rect(ImVec2(a.x - 6, a.y - 6), ImVec2(a.x + 6, a.y + 6));
    }

    /* Face buttons (upper right): coloured letters on dark caps, filled with the colour when lit. */
    static const struct { int b; float dx, dy; const char *l; ImVec4 c; } face[] = {
        {0, 0, 17, "A", ImVec4(0.38f, 0.75f, 0.30f, 1)}, {1, 17, 0, "B", ImVec4(0.88f, 0.27f, 0.25f, 1)},
        {2, -17, 0, "X", ImVec4(0.27f, 0.50f, 0.95f, 1)}, {3, 0, -17, "Y", ImVec4(0.95f, 0.80f, 0.22f, 1)},
    };
    ImVec2 f = at(W - 94, 62);
    for (const auto &fb : face) {
        ImVec2 c0(f.x + fb.dx, f.y + fb.dy);
        ImU32 fc = ImGui::GetColorU32(fb.c);
        dl->AddCircleFilled(c0, 9.5f, pad.button[fb.b] ? fc : cap);
        dl->AddCircle(c0, 9.5f, ink, 0, 1.2f);
        ImVec2 ts = font->CalcTextSizeA(small, FLT_MAX, 0, fb.l);
        dl->AddText(font, small, ImVec2(c0.x - ts.x / 2, c0.y - ts.y / 2), pad.button[fb.b] ? cap : fc, fb.l);
        if (part == fb.b) ring(c0, 9.5f);
    }

    /* View (Back) and Menu (Start), then the guide button: a plain circle. */
    for (int i = 0; i < 2; i++) {
        int b = i ? 6 : 4;
        ImVec2 c0(cx + (i ? 24 : -24), o.y + 66);
        dl->AddCircleFilled(c0, 7, pad.button[b] ? on : cap);
        dl->AddCircle(c0, 7, ink, 0, 1.2f);
        ImU32 mark = pad.button[b] ? cap : ink;
        if (i) {   /* Menu: three lines */
            for (int k = -1; k <= 1; k++) dl->AddLine(ImVec2(c0.x - 3, c0.y + k * 2.2f), ImVec2(c0.x + 3, c0.y + k * 2.2f), mark, 1);
        } else {   /* View: two overlapping windows */
            dl->AddRect(ImVec2(c0.x - 3.5f, c0.y - 2.5f), ImVec2(c0.x + 1, c0.y + 1.5f), mark);
            dl->AddRect(ImVec2(c0.x - 1, c0.y - 0.5f), ImVec2(c0.x + 3.5f, c0.y + 3.5f), mark);
        }
        if (part == b) ring(c0, 7);
    }
    ImVec2 g = at(W / 2, 42);
    dl->AddCircleFilled(g, 11, pad.button[5] ? on : cap);
    dl->AddCircle(g, 11, ink, 0, 1.5f);
    if (part == 5) ring(g, 11);
}

/* The prompt and the short name of each PAD_TARGETS step. */
static const S PADMAP_PROMPT[PAD_TARGET_COUNT] = {
    S::pm_a, S::pm_b, S::pm_x, S::pm_y, S::pm_lb, S::pm_rb, S::pm_lt, S::pm_rt, S::pm_back, S::pm_start, S::pm_guide,
    S::pm_l3, S::pm_r3, S::pm_up, S::pm_down, S::pm_left, S::pm_right, S::pm_lx, S::pm_ly, S::pm_rx, S::pm_ry,
};
static std::string padmap_short(int step) {
    static const char *const fixed[] = {"A", "B", "X", "Y", "LB", "RB", "LT", "RT", "Back", "Start", nullptr, "L3", "R3"};
    if (step < 13 && fixed[step]) return fixed[step];
    static const S named[] = {S::pm_guide_short, S::act_up, S::act_down, S::act_left, S::act_right,
                              S::pm_lx_short, S::pm_ly_short, S::pm_rx_short, S::pm_ry_short};
    return tr(named[step == 10 ? 0 : step - 12]);
}
static std::string padmap_describe(const PadBinding &b) {
    std::string kind = b.kind == PadBinding::Button ? trf(S::padmap_raw_button, b.index)
                       : b.kind == PadBinding::Hat  ? trf(S::padmap_raw_hat, b.index)
                                                    : trf(S::padmap_raw_axis, b.index);
    return kind + " (" + b.str() + ")";
}

static void padmap_begin(App &app) {
    PadMapState &m = app.padmap;
    m = PadMapState();
    m.active = true;
    m.guid = app.pad.guid;
    m.name = app.pad.name;
    m.capture.start(app.pad.raw);
}

static void padmap_end(App &app, const std::string &notice, bool warn) {
    PadMapState &m = app.padmap;
    m.active = false;
    m.notice = notice;
    m.notice_warn = warn;
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
}

/* Writes the mapping line into gamecontrollerdb.txt (replacing this controller's line) and asks
 * main.cpp to use it at once. */
static void padmap_save(App &app) {
    PadMapState &m = app.padmap;
    Profile *p = app_profile(app);
    std::string path = p ? pad_db_path(*p) : "", db, err;
    std::string line = pad_mapping_line(m.guid, m.name, m.binds, pad_platform());
    if (app.read_only) return padmap_end(app, trf(S::padmap_saved, m.name.c_str()), false);
    read_file(path, db, 4 << 20);   /* a missing file starts empty */
    if (path.empty() || !write_file(path, pad_db_merge(db, m.guid, pad_platform(), line)))
        return padmap_end(app, trf(S::save_failed, path.c_str()), true);
    m.apply = line;
    padmap_end(app, trf(S::padmap_saved, m.name.c_str()), false);
}

/* Reset to default: this controller's line removed from the file; main.cpp re-adds SDL's own. */
static void padmap_reset(App &app, const std::string &path) {
    PadMapState &m = app.padmap;
    std::string db;
    if (app.read_only || !read_file(path, db, 4 << 20)) return;
    if (!write_file(path, pad_db_merge(db, app.pad.guid, pad_platform(), ""))) {
        m.notice = trf(S::save_failed, path.c_str());
        m.notice_warn = true;
        return;
    }
    m.guid = app.pad.guid;
    m.reset_guid = app.pad.guid;
}

/* The set-up's steps in the Controller card: one input at a time from the raw joystick, Skip,
 * Back, Cancel (and Esc); gamepad navigation is off meanwhile so the pad only answers the steps. */
static void padmap_card(App &app) {
    PadMapState &m = app.padmap;
    const PadView &pad = app.pad;
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableGamepad;
    if (!app.read_only && (!pad.connected || pad.guid != m.guid)) return padmap_end(app, tr(S::padmap_lost), true);
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) return padmap_end(app, "", false);
    if (m.step < PAD_TARGET_COUNT) {
        PadBinding b;
        if (m.capture.feed(pad.raw, PAD_TARGETS[m.step].kind, b)) {
            int dup = -1;
            for (int i = 0; i < PAD_TARGET_COUNT && dup < 0; i++)
                if (i != m.step && pad_same_input(m.binds[i], b)) dup = i;
            if (dup >= 0) {
                m.notice = trf(S::padmap_dup, padmap_short(dup).c_str());
                m.notice_warn = true;
            } else {
                m.binds[m.step] = b;
                m.last = trf(S::padmap_last, padmap_short(m.step).c_str(), padmap_describe(b).c_str());
                m.notice.clear();
                m.step++;
            }
        }
    }
    colored_line(col::good, trf(S::padmap_title, m.name.c_str()));
    bool done = m.step >= PAD_TARGET_COUNT;
    colored_line(col::dim, done ? std::string(tr(S::padmap_done_desc)) : trf(S::padmap_step, m.step + 1, PAD_TARGET_COUNT), fonts.hint);
    ImGui::Dummy(ImVec2(0, 4));
    ImGui::PushFont(fonts.heading);
    ImGui::TextUnformatted(done ? tr(S::padmap_done) : tr(PADMAP_PROMPT[m.step]));
    ImGui::PopFont();
    if (!m.notice.empty()) colored_line(m.notice_warn ? col::warn : col::good, m.notice, fonts.hint);
    else if (!done && m.capture.waiting_release()) colored_line(col::dim, tr(S::padmap_release), fonts.hint);
    else if (!m.last.empty()) colored_line(col::dim, m.last, fonts.hint);
    else ImGui::Dummy(ImVec2(0, ImGui::GetTextLineHeightWithSpacing()));
    ImGui::Dummy(ImVec2(0, 6));
    draw_pad(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), PadView(), done ? -1 : PAD_TARGETS[m.step].part);
    ImGui::Dummy(ImVec2(PAD_W, PAD_H - 40));
    bool any = false;
    for (const PadBinding &b : m.binds) any |= b.kind != PadBinding::None;
    if (done) {
        if (accent_button(tr(S::padmap_save), ImVec2(0, 0), any)) return padmap_save(app);
        ImGui::SameLine(0, 12);
    } else {
        if (ImGui::Button(tr(S::padmap_skip))) m.binds[m.step] = PadBinding(), m.step++, m.notice.clear(), m.capture.restart();
        ImGui::SameLine(0, 12);
    }
    ImGui::BeginDisabled(m.step == 0);
    if (ImGui::Button(tr(S::back))) {
        m.step--;
        m.binds[m.step] = PadBinding();
        m.notice.clear();
        m.last.clear();
        m.capture.restart();
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0, 12);
    if (ImGui::Button(tr(S::cancel))) return padmap_end(app, "", false);
    ImGui::SameLine(0, 16);
    colored_line(col::dim, tr(S::padmap_esc), fonts.hint);
}

/* A controller's name: the one given in the Controllers card, else SDL's. */
static std::string pad_display_name(const App &app, const PadView &pad) {
    const ControllerPref *c = find_controller(app.file, pad.key);
    return c && !c->name.empty() ? c->name : pad.name;
}

/* The Controllers card: every attached controller, and one that has a player but is not attached,
 * with its name (editable), short ID, player (Auto or 1-4, ControllerPref), Set up buttons and
 * Test (both show it in the Controller card below). Identical controllers share a GUID and so
 * one button set-up, which their rows say. */
static bool controllers_card(App &app) {
    bool ch = false;
    begin_card("pads", tr(S::pads_card));
    colored_line(col::dim, tr(S::pads_desc), fonts.hint);
    ImGui::Dummy(ImVec2(0, 4));
    std::vector<std::string> keys;
    for (const PadView &v : app.pads) keys.push_back(v.key);
    for (const ControllerPref &c : app.file.controllers)
        if (c.player && std::find(keys.begin(), keys.end(), c.key) == keys.end()) keys.push_back(c.key);
    if (keys.empty()) colored_line(col::dim, tr(S::pad_none), fonts.hint);
    std::string players[5] = {tr(S::pad_player_auto)};
    for (int n = 1; n <= 4; n++) players[n] = trf(S::pad_player_n, n);
    const float player_w = 150;
    for (size_t i = 0; i < keys.size(); i++) {
        const std::string &key = keys[i];
        const PadView *pad = i < app.pads.size() ? &app.pads[i] : nullptr;
        const ControllerPref *pref = find_controller(app.file, key);
        ImGui::PushID(key.c_str());
        if (i) ImGui::Separator();
        std::string name = pref ? pref->name : "";
        std::string sdl_name = pad ? pad->name : key;
        float buttons_w = ImGui::CalcTextSize(tr(S::pad_setup)).x + ImGui::CalcTextSize(tr(S::pad_test)).x +
                          ImGui::GetStyle().FramePadding.x * 4 + ImGui::GetStyle().ItemSpacing.x * 3;
        ImGui::SetNextItemWidth(std::max(160.0f, ImGui::GetContentRegionAvail().x - player_w - buttons_w - 8));
        if (ImGui::InputTextWithHint("##name", sdl_name.c_str(), &name)) {
            if (name.size() > 60) name.resize(60);
            controller_pref(app.file, key).name = name;
            ch = true;
        }
        ImGui::SameLine();
        int player = pref ? pref->player : 0;
        ImGui::SetNextItemWidth(player_w);
        if (ImGui::BeginCombo("##player", players[player].c_str())) {
            for (int n = 0; n <= 4; n++)
                if (ImGui::Selectable(players[n].c_str(), n == player)) {
                    set_controller_player(app.file, key, n);
                    ch = true;
                }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!pad || app.padmap.active || pad_db_path(*app_profile(app)).empty());
        if (ImGui::Button(tr(S::pad_setup))) {
            app.pad_selected = key;
            app.pad = *pad;
            app.pad_scroll = true;
            padmap_begin(app);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!pad || app.padmap.active || app.pad.key == key);
        if (ImGui::Button(tr(S::pad_test))) {
            app.pad_selected = key;
            app.pad = *pad;
            app.pad_scroll = true;
        }
        ImGui::EndDisabled();
        std::string info = pad ? pad_guid_short(pad->guid) : std::string(tr(S::pad_absent));
        if (pad && pad->custom) info += "  \xc2\xb7  " + std::string(tr(S::padmap_custom));
        if (pad && !pad->is_controller) info += "  \xc2\xb7  " + std::string(tr(S::pad_not_controller));
        if (pad && app.pad.key == key && app.pads.size() > 1) info += "  \xc2\xb7  " + std::string(tr(S::pad_shown_below));
        colored_line(col::dim, info, fonts.hint);
        for (const PadView &other : app.pads)   /* the first other controller of the same model */
            if (pad && other.key != key && other.guid == pad->guid) {
                colored_line(col::dim, trf(S::pad_same_model, pad_display_name(app, other).c_str()), fonts.hint);
                break;
            }
        ImGui::PopID();
    }
    ImGui::Dummy(ImVec2(0, 4));
    colored_line(col::dim, tr(S::pads_note), fonts.hint);
    end_card();
    return ch;
}

static bool page_controls(App &app, Profile &p) {
    page_title(tr(S::page_controls), tr(S::controls_sub));
    bool ch = false;
    ControlsState &c = app.controls;
    controls_sync(app, p);
    ImGuiIO &io = ImGui::GetIO();
    if (c.capture_control >= 0) {   /* no keyboard navigation while a key is being captured */
        io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
        int key = ++c.capture_frames > 1 ? pressed_key() : -1;
        if (key >= 0) controls_bind(app, key);
    } else io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    begin_card("kbm", tr(S::kbm_card));
    colored_line(col::dim, tr(S::kbm_help), fonts.hint);
    std::string where = c.path.empty() ? tr(S::key_file_none)
                        : c.file_exists ? trf(S::key_file, c.path.c_str())
                                        : trf(S::key_file_new, c.path.c_str());
    colored_line(c.path.empty() ? col::warn : col::dim, where, fonts.hint);
    if (c.ignored) colored_line(col::warn, trf(S::key_file_warn, c.ignored), fonts.hint);
    if (c.capture_control >= 0) colored_line(col::accent_text, trf(S::press_key, action_name(c.capture_control)));
    else if (!c.notice.empty()) colored_line(c.notice_warn ? col::warn : col::good, c.notice);
    if (ImGui::Button(tr(S::reset_defaults))) {
        c.map.reset_keys();
        c.capture_control = -1;
        controls_notice(c, tr(S::reset_done), false);
        controls_save(app);
    }
    ImGui::Dummy(ImVec2(0, 6));
    const float slot_w = 150, slot_h = 34;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(0, 3));
    if (ImGui::BeginTable("actions", 3, ImGuiTableFlags_None)) {
        ImGui::TableSetupColumn("action", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("key1", ImGuiTableColumnFlags_WidthFixed, slot_w + 8);
        ImGui::TableSetupColumn("key2", ImGuiTableColumnFlags_WidthFixed, slot_w + 8);
        for (const auto &act : ACTIONS) {
            if (act.starts) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::Dummy(ImVec2(0, 6));
                ImGui::PushFont(fonts.caps);
                ImGui::TextColored(kitcol::brass, "%s", tr(act.group));
                ImGui::PopFont();
            }
            std::vector<int> keys = c.map.keys_for(act.control);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            float y = ImGui::GetCursorPosY();
            ImGui::SetCursorPosY(y + (slot_h - ImGui::GetTextLineHeight()) / 2);
            ImGui::TextUnformatted(tr(act.name));
            if (keys.empty()) {
                ImGui::SameLine(0, 10);
                ImGui::TextColored(col::warn, "%s", tr(S::not_bound));
            }
            for (int slot = 0; slot < 2; slot++) {
                ImGui::TableSetColumnIndex(1 + slot);
                ImGui::PushID(act.control * 4 + slot);
                ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + slot_w, a.y + slot_h);
                bool clicked = ImGui::InvisibleButton("##slot", ImVec2(slot_w, slot_h));
                bool hovered = ImGui::IsItemHovered();
                bool capturing = c.capture_control == act.control && c.capture_slot == slot;
                if (clicked && c.capture_control < 0) {
                    c.capture_control = act.control;
                    c.capture_slot = slot < (int)keys.size() ? slot : (int)keys.size();
                    c.capture_frames = 0;
                }
                if (hovered && c.capture_control < 0 && slot < (int)keys.size() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                    controls_notice(c, trf(S::key_cleared, key_label(keys[slot]).c_str()), false);
                    c.map.unbind(keys[slot]);
                    controls_save(app);
                }
                focus_ring(dl, a, b, 4);
                kit_key_well(dl, a, b, hovered, capturing);
                if (capturing) {
                    ImVec2 ts = ImGui::CalcTextSize(tr(S::press_short));
                    dl->AddText(ImVec2(a.x + (slot_w - ts.x) / 2, a.y + (slot_h - ts.y) / 2), u32(col::text), tr(S::press_short));
                } else if (slot < (int)keys.size()) {
                    draw_binding(dl, a, ImVec2(slot_w, slot_h), keys[slot], false);
                    if (slot == 1 && keys.size() > 2) dl->AddText(ImVec2(b.x - 22, a.y + 2), u32(col::dim), ("+" + std::to_string(keys.size() - 2)).c_str());
                } else {
                    ImVec2 ts = ImGui::CalcTextSize("+");
                    dl->AddText(ImVec2(a.x + (slot_w - ts.x) / 2, a.y + (slot_h - ts.y) / 2), u32(kitcol::key_empty), "+");
                }
                ImGui::PopID();
            }
        }
        ImGui::EndTable();
    }
    ImGui::PopStyleVar();
    /* Issue #7: per-axis mouse sensitivity (mouse.sensitivity_x / _y, runtime/src/input_map.h).
     * A zero falls back to the shared mouse.sensitivity. */
    {
        /* An axis without its own value shows the shared mouse.sensitivity it falls back to. */
        float shared = strtof(c.map.get("mouse.sensitivity").c_str(), nullptr);
        if (!(shared >= 0.01f && shared <= 100)) shared = 2.0f;
        auto axis_setting = [&c](const char *name, float dflt) -> float {
            std::string v = c.map.get(name);
            float out = v.empty() ? dflt : strtof(v.c_str(), nullptr);
            if (!(out >= 0.01f && out <= 100)) out = dflt;
            return out;
        };
        ImGui::Dummy(ImVec2(0, 6));
        if (begin_rows("mouse-axis-rows")) {   /* row() needs a rows table: none is open after the bindings table */
        {   float x = axis_setting("mouse.sensitivity_x", shared);
            row(tr(S::mouse_sens_x), tr(S::mouse_sens_x_desc));
            place(CONTROL_W, ImGui::GetFrameHeight());
            ImGui::SetNextItemWidth(CONTROL_W);
            if (ImGui::SliderFloat("##mouse_sens_x", &x, 0.01f, 100, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
                c.map.set("mouse.sensitivity_x", std::to_string(x)); ch = true;
            }
        }
        {   float y = axis_setting("mouse.sensitivity_y", shared);
            row(tr(S::mouse_sens_y), tr(S::mouse_sens_y_desc));
            place(CONTROL_W, ImGui::GetFrameHeight());
            ImGui::SetNextItemWidth(CONTROL_W);
            if (ImGui::SliderFloat("##mouse_sens_y", &y, 0.01f, 100, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
                c.map.set("mouse.sensitivity_y", std::to_string(y)); ch = true;
            }
        }
        end_rows();
        }
    }
    end_card();

    pad_remap_card(app);
    ch |= controllers_card(app);
    if (app.pad_scroll) ImGui::SetScrollHereY(0.1f);   /* Set up buttons or Test in the Controllers card */
    app.pad_scroll = false;
    begin_card("pad", tr(S::pad_card));
    const PadView &pad = app.pad;
    PadMapState &m = app.padmap;
    if (m.active) padmap_card(app);
    else if (!pad.connected) colored_line(col::dim, tr(S::pad_none), fonts.hint);
    else {
        colored_line(col::good, pad_display_name(app, pad));
        if (pad.custom) {
            ImGui::SameLine(0, 12);
            colored_line(col::accent_text, tr(S::padmap_custom), fonts.hint);
        }
        colored_line(pad.is_controller ? col::dim : col::warn, tr(pad.is_controller ? S::pad_live : S::padmap_unknown), fonts.hint);
        ImGui::Dummy(ImVec2(0, 6));
        draw_pad(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), pad, -1); /* this card's list (dl is the keyboard card's) */
        ImGui::Dummy(ImVec2(PAD_W, PAD_H - 40));
    }
    if (!m.active && begin_rows("pad-rows")) {
        row(tr(S::vibration), tr(S::vibration_desc));
        float tw = ImGui::CalcTextSize(tr(S::test_vibration)).x + ImGui::GetStyle().FramePadding.x * 2;
        place(48 + 12 + tw, 26);
        ImGui::BeginDisabled(!pad.connected || !pad.can_rumble || !p.rumble);
        if (ImGui::Button(tr(S::test_vibration))) app.rumble_test = true;
        ImGui::EndDisabled();
        ImGui::SameLine(0, 12);
        ch |= toggle("##rumble", p.rumble);
        end_rows();
    }
    if (!m.active) {
        if (!m.notice.empty()) colored_line(m.notice_warn ? col::warn : col::good, m.notice);
        colored_line(col::dim, tr(S::pad_remap_note), fonts.hint);
        std::string db = pad_db_path(p);
        if (db.empty()) colored_line(col::warn, tr(S::padmap_no_program), fonts.hint);
        ImGui::BeginDisabled(!pad.connected || db.empty());
        if (ImGui::Button(tr(S::padmap_start))) padmap_begin(app);
        ImGui::EndDisabled();
        if (pad.connected && pad.custom) {
            ImGui::SameLine(0, 12);
            if (ImGui::Button(tr(S::padmap_reset))) padmap_reset(app, db);
        }
    }
    end_card();

    begin_card("icons", tr(S::icons_card));
    if (begin_rows("icon-rows")) {
        static const char *const icon_values[] = {"auto", "xbox", "ps-color", "ps-black", "ps-white", "kbm"};
        const char *const icon_labels[] = {tr(S::icons_auto), "Xbox", tr(S::ps_color), tr(S::ps_black), tr(S::ps_white), tr(S::icons_kbm)};
        bool ps = is_ps_icons(p.button_icons);
        row(tr(S::button_icons), tr(S::button_icons_desc), ps && !app.check.glyphs_ok ? tr(S::icons_pack_not_found) : nullptr);
        ch |= pills_str("icons", p.button_icons, icon_values, icon_labels, 6);
        if (p.button_icons == "auto") colored_line(col::dim, tr(S::icons_auto_ps_note), fonts.hint);
        else if (!p.glyph_packs.empty() && app.check.glyph_folder_ok && !ps) colored_line(col::dim, tr(S::icons_pick_ps_note), fonts.hint);
        row(tr(S::glyph_pack), tr(S::pack_optional));
        if (path_row("glyphs", p.glyph_packs, tr(S::glyph_pack_hint), true, tr(S::choose_glyphs),
                     p.glyph_packs.empty() ? -1 : ps ? app.check.glyphs_ok : app.check.glyph_folder_ok)) {
            ch = true;
            /* A ps-* folder or the folder holding glyph-packs picked with Browse: keep the one holding
             * the packs (typed paths are left as typed; the launch resolves them). A pack picked with
             * the Xbox icons asks for the PlayStation ones (ps-black); auto keeps following the device
             * (a PlayStation pad gets them at launch). */
            std::string found = path_picked ? find_glyph_packs(p) : "";
            if (!found.empty()) {
                p.glyph_packs = found;
                if (p.button_icons == "xbox") p.button_icons = "ps-black";
            }
        }
        /* The user's own icon atlas (tools/glyphs/make_button_icons.py): the first --texture-pack, any style. */
        row(tr(S::icon_pack), tr(S::pack_optional), app.check.icon_pack_ok ? nullptr : tr(S::pack_not_found));
        ch |= path_row("iconpack", p.icon_pack, tr(S::icon_pack_hint), true, tr(S::choose_icon_pack),
                       p.icon_pack.empty() ? -1 : app.check.icon_pack_ok);
        end_rows();
    }
    colored_line(col::dim, tr(S::icons_kbm_note), fonts.hint);
    end_card();
    return ch;
}

/* ---- Options ---- */

/* The Save backups card: the setting, how many to keep, the backups with Restore, the folder. */
static void backups_card(App &app, bool running) {
    BackupState &b = app.backups;
    LauncherSettings &st = app.file.settings;
    std::string save = app_save_dir(app), root = app_backup_root(app);
    double now = ImGui::GetTime();
    if (b.listed < 0 || now - b.listed > CHECK_PERIOD || save != b.save || root != b.root) {
        b.save = save, b.root = root, b.listed = now;
        b.list = root.empty() ? std::vector<BackupInfo>() : list_backups(root);
    }
    begin_card("backups", tr(S::backups));
    if (begin_rows("backup-rows")) {
        row(tr(S::backup_on), tr(S::backup_on_desc));
        if (toggle("##backup", st.backup_saves)) app.dirty = true;
        row(tr(S::backup_count), tr(S::backup_count_desc));
        if (slider_int("##backup-count", st.backup_count, BACKUP_COUNT_MIN, BACKUP_COUNT_MAX, "%d")) app.dirty = true;
        if (root.empty()) row(tr(S::backup_folder), nullptr, tr(S::backup_unavailable));
        else {
            row(tr(S::backup_folder), tr(S::backup_folder_desc));
            ImGui::BeginDisabled(!is_dir(root));
            if (right_button(tr(S::open_folder)) && !open_with_desktop(root)) app.message = trf(S::cannot_open, root.c_str());
            ImGui::EndDisabled();
        }
        row(tr(S::backup_list), b.list.empty() ? tr(S::backup_none) : tr(S::backup_list_desc));
        for (size_t i = 0; i < b.list.size(); i++) {
            const BackupInfo &e = b.list[i];
            std::string date = backup_date(e.name), detail = trf(S::backup_detail, format_bytes(e.bytes).c_str(), e.files);
            if (e.kind == "restore") detail = std::string(tr(S::backup_before_restore)) + "  ·  " + detail;
            row(date.c_str(), detail.c_str());
            ImGui::PushID((int)i);
            ImGui::BeginDisabled(running);
            if (right_button(tr(S::restore))) {
                b.confirm = (int)i;
                ImGui::OpenPopup(tr(S::restore_title));
            }
            ImGui::EndDisabled();
            if (running && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tr(S::restore_running));
            if (b.confirm == (int)i && ImGui::BeginPopupModal(tr(S::restore_title), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                ImGui::TextUnformatted(trf(S::restore_q, date.c_str()).c_str());
                colored_line(col::dim, tr(S::restore_note), fonts.hint);
                ImGui::Dummy(ImVec2(0, 4));
                if (accent_button(tr(S::restore), ImVec2(140, 0), !running)) {
                    std::string undo, err;
                    BackupInfo pick = e; /* the list is re-read below */
                    if (restore_backup(save, root, pick, timestamp(), &undo, &err)) b.notice = trf(S::restore_done, date.c_str()), b.notice_warn = false;
                    else b.notice = trf(S::restore_failed, err.c_str()), b.notice_warn = true;
                    b.listed = -1;
                    b.confirm = -1;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (ImGui::Button(tr(S::cancel), ImVec2(140, 0))) b.confirm = -1, ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            ImGui::PopID();
        }
        end_rows();
    }
    if (!b.notice.empty()) colored_line(b.notice_warn ? col::warn : col::dim, b.notice, fonts.hint);
    end_card();
}

static bool page_options(App &app, Profile &p, bool running) {
    page_title(tr(S::page_options), tr(S::options_sub));
    bool ch = false;

    begin_card("profiles", tr(S::profiles));
    if (begin_rows("profile-rows")) {
        row(tr(S::profile), tr(S::profile_desc));
        place(260, ImGui::GetFrameHeight());
        ImGui::SetNextItemWidth(260);
        ImGui::BeginDisabled(running);
        if (ImGui::BeginCombo("##profile", p.name.c_str())) {
            for (size_t i = 0; i < app.file.profiles.size(); i++) {
                ImGui::PushID((int)i);
                if (ImGui::Selectable(app.file.profiles[i].name.c_str(), app.selected == (int)i)) {
                    app.selected = (int)i;
                    app.check_time = -1;
                    app.dirty = true;
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        row(tr(S::manage), tr(S::manage_desc));
        const char *names[] = {tr(S::new_btn), tr(S::duplicate), tr(S::rename), tr(S::delete_btn)};
        float w = -ImGui::GetStyle().ItemSpacing.x;
        for (const char *n : names) w += ImGui::CalcTextSize(n).x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetStyle().ItemSpacing.x;
        const bool wrap = w > ImGui::GetContentRegionAvail().x; /* a narrow window: two per line */
        if (!wrap) place(w, ImGui::GetFrameHeight());
        if (ImGui::Button(tr(S::new_btn))) {
            /* Keep the game copy, reset the options to the recommended ones (packs next to the game). */
            app_detect_gpu(app);
            Profile n = recommended_profile(install_dir(app), app.gpu_preset);
            n.xbrun = p.xbrun;
            n.disc = p.disc;
            n.hdd = p.hdd;
            n.name = unique_profile_name(app.file, "new");
            app.gpu_profile = n.name;
            app.file.profiles.push_back(n);
            app.selected = (int)app.file.profiles.size() - 1;
            app.check_time = -1;
            app.dirty = true;
        }
        ImGui::SameLine();
        if (ImGui::Button(tr(S::duplicate))) {
            Profile d = p;
            d.name = unique_profile_name(app.file, p.name);
            app.file.profiles.push_back(d);
            app.selected = (int)app.file.profiles.size() - 1;
            app.dirty = true;
        }
        if (!wrap) ImGui::SameLine();
        if (ImGui::Button(tr(S::rename))) ImGui::OpenPopup(tr(S::rename_profile));
        ImGui::SameLine();
        ImGui::BeginDisabled(app.file.profiles.size() < 2);
        if (ImGui::Button(tr(S::delete_btn))) ImGui::OpenPopup(tr(S::delete_profile));
        ImGui::EndDisabled();
        profile_popups(app);
        end_rows();
    }
    end_card();
    Profile &cur = *app_profile(app); /* New, Duplicate or Delete may have changed the selection */

    begin_card("launcher", tr(S::launcher));
    if (begin_rows("launcher-rows")) {
        row(tr(S::ui_language), tr(S::ui_language_desc));
        int lang = (int)ui_lang();
        if (pills("ui-lang", lang, LANG_LABELS, 2)) { /* LANG_LABELS starts with English, Español */
            set_ui_lang((Lang)lang);
            app.file.settings.ui_language = lang_key((Lang)lang);
            app.dirty = true;
        }
        {
            char cur[16];
            snprintf(cur, sizeof cur, "%gx", app.ui_scale_auto);
            std::string auto_label = trf(S::ui_scale_auto, cur);
            static const float scales[] = {0, 1, 1.25f, 1.5f};
            const char *const labels[] = {auto_label.c_str(), "1x", "1.25x", "1.5x"};
            float want = ui_scale_from_setting(app.file.settings.ui_scale);
            int sel = 0;
            for (int i = 1; i < 4; i++)
                if (want == scales[i]) sel = i;
            row(tr(S::ui_scale), tr(S::ui_scale_desc));
            if (pills("ui-scale", sel, labels, 4)) {
                app.file.settings.ui_scale = ui_scale_setting(scales[sel]);
                app.dirty = true;
            }
        }
        row(tr(S::close_on_play), tr(S::close_on_play_desc));
        if (toggle("##close", app.file.settings.close_on_start)) app.dirty = true;
        row(tr(S::start_directly), tr(WINDOWS_HOST ? S::start_directly_desc : S::start_directly_desc_cli)); /* Shift: Windows only */
        if (toggle("##direct", app.file.settings.start_directly)) app.dirty = true;
        row(tr(S::show_advanced), tr(S::show_advanced_desc));
        if (toggle("##advanced", app.file.settings.show_advanced)) app.dirty = true;
        end_rows();
    }
    end_card();

    backups_card(app, running);

    if (app.file.settings.show_advanced) {
        begin_card("render", tr(S::rendering));
        if (begin_rows("render-rows")) {
            const char *const renderer_values[] = {"vulkan", "none"}, *const renderer_labels[] = {"Vulkan", tr(S::none)};
            static const char *const present_values[] = {"auto", "mailbox", "fifo", "immediate", "readback"};
            const char *const present_labels[] = {tr(S::auto_mode), "Mailbox", "FIFO", tr(S::immediate), "Readback"};
            row(tr(S::renderer), tr(S::renderer_desc));
            ch |= pills_str("renderer", cur.renderer, renderer_values, renderer_labels, 2);
            row(tr(S::present_mode), tr(S::present_mode_desc));
            ch |= pills_str("present", cur.present, present_values, present_labels, 5);
            row(tr(S::res_typed), tr(S::res_typed_desc));
            ch |= text_input("##res", cur.resolution, "e.g. 1366x768");
            row(tr(S::render_targets), tr(S::render_targets_desc));
            ch |= toggle("##rt", cur.render_targets);
            row(tr(S::render64), tr(S::render64_desc));
            ch |= toggle("##render64", cur.render64);
            end_rows();
        }
        end_card();

        begin_card("backends", tr(S::backends));
        if (begin_rows("backend-rows")) {
            const char *const audio_values[] = {"sdl", "null"}, *const audio_labels[] = {"SDL", tr(S::none)};
            const char *const video_values[] = {"sdl", "x11", "null"}, *const video_labels[] = {"SDL", "X11", tr(S::none)};
            row(tr(S::audio), tr(S::audio_desc));
            ch |= pills_str("audio", cur.audio, audio_values, audio_labels, 2);
            row(tr(S::video), tr(S::video_desc));
            ch |= pills_str("video", cur.video, video_values, video_labels, 3);
            row(tr(S::frame_stats), tr(S::frame_stats_desc));
            ch |= toggle("##stats", cur.stats);
            row(tr(S::load_profile), tr(S::load_profile_desc));
            ch |= toggle("##loadprof", cur.load_profile);
            row(tr(S::trace_log), tr(S::trace_log_desc));
            ch |= toggle("##trace", cur.trace);
            end_rows();
        }
        end_card();

        begin_card("dev", tr(S::developer));
        if (begin_rows("dev-rows")) {
            row(tr(S::frame_lock), tr(S::frame_lock_desc));
            ch |= toggle("##lock", cur.frame_lock);
            row(tr(S::rate_fixes), tr(S::rate_fixes_desc));
            ch |= toggle("##ratefix", cur.rate_fixes);
            row(tr(S::spawn_scale), tr(S::spawn_scale_desc));
            ch |= slider_int("##spawn", cur.spawn_scale, 1, 8, "%d");
            row(tr(S::warp), tr(S::warp_desc));
            ch |= text_input("##warp", cur.warp, tr(S::warp_hint));
            row(tr(S::key_map), tr(S::key_map_desc));
            ch |= path_row("input", cur.input_config, tr(S::no_key_map), false, tr(S::choose_key_map),
                           cur.input_config.empty() ? -1 : app.check.input_ok);
            end_rows();
        }
        end_card();

    }
    for (const std::string &w : app.warnings) colored_line(col::warn, app.ini_path + ": " + w, fonts.hint);

    begin_card("about", tr(S::about));
    colored_line(col::text, tr(S::about_1));
    colored_line(col::dim, tr(S::about_2), fonts.hint);
    if (!app.background_note.empty()) colored_line(col::dim, app.background_note, fonts.hint);
    colored_line(col::dim, tr(S::about_3), fonts.hint);
    colored_line(col::dim, trf(S::about_version, LAUNCHER_VERSION), fonts.hint);
    end_card();
    return ch;
}

/* ---- Wizard ---- */

static const S WIZARD_STEPS[] = {S::step_program, S::step_copy, S::step_save, S::step_graphics};

static void wizard_finish(App &app) {
    app.wizard = false;
    app.file.settings.setup_done = 1;
    if (app.wizard_step == 3) app.file.settings.perf_overlay_asked = true;   /* the graphics step asked about the counter */
    app.page = Page::Home;
    app.dirty = true;
}

static bool draw_wizard(App &app, Profile &p) {
    bool ch = false;
    page_title(tr(S::welcome), tr(S::welcome_sub));

    /* the steps as a subway line: one station per step, then the end station */
    const char *stations[] = {tr(WIZARD_STEPS[0]), tr(WIZARD_STEPS[1]), tr(WIZARD_STEPS[2]), tr(WIZARD_STEPS[3]), tr(S::ready)};
    const ImVec2 line_at = ImGui::GetCursorScreenPos();
    const float line_w = ImGui::GetContentRegionAvail().x;
    const float line_h = kit_subway_line(ImGui::GetWindowDrawList(), line_at, line_w, stations, 5, app.wizard_step, app.home.wheel);
    ImGui::Dummy(ImVec2(line_w, line_h));
    ImGui::Dummy(ImVec2(0, 4));

    bool valid = false;
    begin_card("step", nullptr);
    ImGui::PushFont(fonts.heading);
    ImGui::Text("%d. %s", app.wizard_step + 1, tr(WIZARD_STEPS[app.wizard_step]));
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 4));
    switch (app.wizard_step) {
    case 0:
        colored_line(col::text, trf(S::wiz_program, GAME_EXE_NAME));
        ImGui::Dummy(ImVec2(0, 4));
        ch |= field_game_exe(app, p, false);
        valid = app.check.xbrun_ok;
        break;
    case 1: {
        colored_line(col::text, tr(S::no_game_files));
        ImGui::Dummy(ImVec2(0, 6));
        float cw = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2;
        float chh = std::max(choice_card_height(tr(S::wiz_iso_card), tr(S::wiz_iso_card_desc), cw, 72),
                             choice_card_height(tr(S::wiz_folder_card), tr(S::wiz_folder_card_desc), cw, 72));
        ImGui::BeginDisabled(app.iso.job != nullptr);
        if (choice_card("iso", tr(S::wiz_iso_card), tr(S::wiz_iso_card_desc),
                        !app.iso.use_folder, ImVec2(cw, chh)))
            app.iso.use_folder = false;
        ImGui::SameLine();
        if (choice_card("folder", tr(S::wiz_folder_card), tr(S::wiz_folder_card_desc),
                        app.iso.use_folder, ImVec2(cw, chh)))
            app.iso.use_folder = true;
        ImGui::EndDisabled();
        ImGui::Dummy(ImVec2(0, 6));
        if (app.iso.use_folder) ch |= field_disc(app, p, false);
        else {
            ch |= iso_panel(app, p);
            if (app.check.disc_ok && app.check.xbe.status == XbeStatus::Ok && !p.disc.empty() && app.iso.result.empty()) {
                ImGui::SetCursorPosX(LABEL_W);
                colored_line(col::good, trf(S::copy_in_use, p.disc.c_str()), fonts.hint);
            }
        }
        valid = app.check.disc_ok && app.check.xbe.status == XbeStatus::Ok && !app.iso.job;
        break;
    }
    case 2:
        colored_line(col::text, tr(S::wiz_save));
        ImGui::Dummy(ImVec2(0, 4));
        if (p.hdd.empty()) p.hdd = default_hdd_dir(app), ch = true, app.check_time = -1;
        label(tr(S::save_folder));
        ch |= path_field("hdd", p.hdd, tr(S::folder_for_saves), true, tr(S::choose_save));
        beside_field(app.check.hdd_ok ? tr(S::found) : tr(S::will_be_created));
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(app.check.hdd_ok ? col::good : col::dim, "%s", app.check.hdd_ok ? tr(S::found) : tr(S::will_be_created));
        ImGui::SetCursorPosX(LABEL_W);
        if (ImGui::Button(tr(S::use_default))) p.hdd = default_hdd_dir(app), ch = true;
        valid = !p.hdd.empty();
        break;
    default:
        colored_line(col::text, tr(S::wiz_graphics));
        colored_line(col::sodium, gpu_detected_note(app), fonts.hint);
        ImGui::Dummy(ImVec2(0, 4));
        ch |= preset_cards(app, p, 110); /* side by side when there is room, else one per line */
        valid = detect_preset(p) != Preset::Custom;
        ImGui::Dummy(ImVec2(0, 8));
        if (begin_rows("wiz-counter")) {   /* the on-screen counter */
            const char *const answers[] = {tr(S::perf_overlay_yes), tr(S::perf_overlay_no)};
            row(tr(S::perf_overlay_question), tr(S::perf_overlay_show_desc));
            int sel = p.fps_overlay ? 0 : 1;
            if (pills("wiz-counter-answer", sel, answers, 2)) {
                if (sel == 0) enable_fps_overlay(p);
                else p.fps_overlay = false;
                ch = true;
            }
            ch |= perf_overlay_rows(p, false);
            end_rows();
        }
        break;
    }
    end_card();

    /* footer */
    bool busy = app.iso.job != nullptr;
    ImGui::BeginDisabled(busy);
    if (ImGui::Button(tr(S::skip_setup))) wizard_finish(app);
    ImGui::EndDisabled();
    float bw = 140, right = ImGui::GetContentRegionMax().x;
    ImGui::SameLine(right - bw * 2 - ImGui::GetStyle().ItemSpacing.x);
    ImGui::BeginDisabled(app.wizard_step == 0 || busy);
    if (ImGui::Button(tr(S::back), ImVec2(bw, 0))) app.wizard_step--;
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (accent_button(app.wizard_step == 3 ? tr(S::finish) : tr(S::next), ImVec2(bw, 0), valid)) {
        if (app.wizard_step == 2 && !make_dirs(from_install(app, p.hdd))) {
            app.message = trf(S::save_cannot_create, p.hdd.c_str());
        } else if (app.wizard_step == 3) {
            wizard_finish(app);
        } else {
            app.message.clear();
            app.wizard_step++;
            app.check_time = -1;
        }
    }
    if (!valid) {
        ImGui::SetCursorPosX(right - bw * 2 - ImGui::GetStyle().ItemSpacing.x);
        colored_line(col::sodium, /* what the lit Next button waits for, in sodium light */
                     app.wizard_step == 3 ? tr(S::wiz_pick_preset)
                     : busy                ? tr(S::wiz_wait)
                     : app.wizard_step == 1 && !app.iso.use_folder ? tr(S::wiz_choose_iso)
                                           : tr(S::wiz_fix),
                     fonts.hint);
    }
    if (!app.message.empty()) colored_line(col::bad, app.message, fonts.hint);
    return ch;
}

/* ---- Mods ---- */

/* The Lua mods found in the profile's mods folder (docs/MODDING.md), each with an on/off switch
 * stored in the profile (`mods`, --mod). Every mod is off until switched on here. */
/* A mod's warning badge: changes save data, and its safety check (mods.h ModCheck), one per line. */
static std::string mod_warning(const ModInfo &m, const ModCheck &c) {
    std::string w = m.saves ? tr(S::mod_changes_save) : "";
    auto add = [&w](const std::string &line) { w += (w.empty() ? "" : "\n") + line; };
    auto join = [](const std::vector<std::string> &v) {
        std::string s;
        for (const std::string &e : v) s += (s.empty() ? "" : ", ") + e;
        return s;
    };
    if (!c.runtime_ok) add(trf(S::mod_needs_runtime, m.min_runtime, MOD_RUNTIME_VERSION));
    if (!c.missing.empty()) add(trf(S::mod_missing, join(c.missing).c_str()));
    if (!c.leftovers.empty()) add(trf(S::mod_leftovers, join(c.leftovers).c_str()));
    return w;
}

/* The save backups the game makes before a game with save-changing mods (<hdd>/mods-backups):
 * the latest one, a choice of backup and Restore save backup, confirmed in the card. */
static void mods_backups_card(App &app, bool running) {
    BackupState &b = app.mods_backups;
    std::string save = app_save_dir(app), root = app_mods_backup_root(app);
    double now = ImGui::GetTime();
    if (b.listed < 0 || now - b.listed > CHECK_PERIOD || save != b.save || root != b.root) {
        b.save = save, b.root = root, b.listed = now;
        b.list = list_backups(root);
        if (app.mods_restore_pick >= (int)b.list.size()) app.mods_restore_pick = 0, b.confirm = -1;
    }
    auto label_of = [](const BackupInfo &e) {
        std::string kind = e.kind == "restore" ? tr(S::backup_before_restore) : e.kind == "mods" ? tr(S::mods_backup_kind_mods) : "";
        return backup_date(e.name) + (kind.empty() ? "" : "  ·  " + kind);
    };
    begin_card("mods-backups", tr(S::mods_backups));
    hint(tr(S::mods_backups_desc), 0);
    ImGui::Dummy(ImVec2(0, 4));
    if (b.list.empty()) colored_line(col::dim, tr(S::mods_backup_none), fonts.hint);
    else if (begin_rows("mods-backup-rows")) {
        const BackupInfo &latest = b.list[0];
        row(tr(S::mods_backup_latest), trf(S::backup_detail, format_bytes(latest.bytes).c_str(), latest.files).c_str());
        place(ImGui::CalcTextSize(label_of(latest).c_str()).x, ImGui::GetFrameHeight());
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label_of(latest).c_str());
        row(tr(S::mods_restore_pick), nullptr);
        int &pick = app.mods_restore_pick;
        const float combo_w = CONTROL_W * 1.4f;
        place(combo_w, ImGui::GetFrameHeight());
        ImGui::SetNextItemWidth(combo_w);
        if (ImGui::BeginCombo("##mods-backup", label_of(b.list[pick]).c_str())) {
            for (int i = 0; i < (int)b.list.size(); i++)
                if (ImGui::Selectable(label_of(b.list[i]).c_str(), i == pick)) pick = i, b.confirm = -1;
            ImGui::EndCombo();
        }
        row("", nullptr);
        ImGui::BeginDisabled(running);
        if (right_button(tr(S::mods_restore))) b.confirm = pick;
        ImGui::EndDisabled();
        if (running && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tr(S::restore_running));
        end_rows();
        if (b.confirm >= 0 && b.confirm < (int)b.list.size()) {   /* the in-page confirmation */
            const BackupInfo pickd = b.list[b.confirm];
            std::string date = backup_date(pickd.name);
            ImGui::Dummy(ImVec2(0, 4));
            colored_line(col::warn, trf(S::mods_restore_q, date.c_str()), fonts.hint);
            ImGui::Dummy(ImVec2(0, 4));
            if (accent_button(tr(S::mods_restore_yes), ImVec2(160, 0), !running)) {
                std::string undo, err;
                if (restore_backup(save, root, pickd, timestamp(), &undo, &err)) b.notice = trf(S::restore_done, date.c_str()), b.notice_warn = false;
                else b.notice = trf(S::restore_failed, err.c_str()), b.notice_warn = true;
                b.listed = -1, b.confirm = -1, app.mods_restore_pick = 0;
            }
            ImGui::SameLine();
            if (ImGui::Button(tr(S::cancel), ImVec2(160, 0))) b.confirm = -1;
        }
    }
    if (!b.notice.empty()) colored_line(b.notice_warn ? col::warn : col::dim, b.notice, fonts.hint);
    end_card();
}

static bool page_mods(App &app, Profile &p, bool running) {
    page_title(tr(S::page_mods), tr(S::mods_sub));
    bool ch = false;
    std::string dir = mods_path(p);
    double now = ImGui::GetTime();
    if (dir != app.mods_dir || app.mods_time < 0 || now - app.mods_time > CHECK_PERIOD) {
        app.mods = mods_scan(dir);
        app.mods_dir = dir;
        app.mods_time = now;
    }
    const bool es = ui_lang() == Lang::Es;

    begin_card("mods-folder", tr(S::mods_folder));
    if (begin_rows("mods-folder-rows")) {
        row(tr(S::mods_folder), tr(S::mods_folder_desc));
        if (path_row("modsdir", p.mods_dir, tr(S::mods_folder_default), true, tr(S::choose_mods_folder),
                     dir.empty() ? -1 : app.mods.folder_ok ? 1 : 0, tr(S::found), tr(S::folder_not_exist)))
            ch = true, app.mods_notice.clear();
        row(tr(S::mods_in_use), dir.empty() ? tr(S::not_chosen) : dir.c_str());
        ImGui::BeginDisabled(!app.mods.folder_ok);
        if (right_button(tr(S::open_folder)) && !open_with_desktop(dir)) app.message = trf(S::cannot_open, dir.c_str());
        ImGui::EndDisabled();
        end_rows();
    }
    if (!app.mods_notice.empty()) colored_line(col::good, app.mods_notice, fonts.hint);
    end_card();

    begin_card("mods-list", tr(S::mods_list));
    hint(tr(S::mods_off_note), 0);
    ImGui::Dummy(ImVec2(0, 4));
    if (app.mods.mods.empty()) colored_line(col::dim, tr(app.mods.folder_ok ? S::mods_none : S::mods_no_folder), fonts.hint);
    else if (begin_rows("mods-rows")) {
        for (size_t i = 0; i < app.mods.mods.size(); i++) {
            const ModInfo &m = app.mods.mods[i];
            ImGui::PushID(m.id);
            std::string name = std::string(es && m.name_es[0] ? m.name_es : m.name) + "  " + m.version;
            std::string desc = es && m.description_es[0] ? m.description_es : m.description;
            if (m.author[0]) desc += (desc.empty() ? "" : "\n") + trf(S::mod_by, m.author);
            std::string warn = mod_warning(m, i < app.mods.checks.size() ? app.mods.checks[i] : ModCheck());
            auto fail = app.mod_assets_errors.find(m.id);
            if (fail != app.mod_assets_errors.end()) warn += (warn.empty() ? "" : "\n") + trf(S::mod_assets_failed, fail->second.c_str());
            row(name.c_str(), desc.c_str(), warn.empty() ? nullptr : warn.c_str());
            bool on = mod_enabled(p, m.id);
            if (toggle("##on", on)) {
                mod_set_enabled(p, m.id, on, app.mods.mods);
                ch = true;
            }
            ImGui::PopID();
        }
        end_rows();
    }
    for (const std::string &pr : app.mods.problems) colored_line(col::warn, trf(S::mod_skipped, pr.c_str()), fonts.hint);
    /* GitHub issue #10: say why no mod (or not every switched-on one) will load */
    auto names = [](const std::vector<std::string> &v) {
        std::string s;
        for (const std::string &e : v) s += (s.empty() ? "" : ", ") + e;
        return s;
    };
    const ModsAdvice adv = mods_advice(app.mods, mods_enabled(p));
    switch (adv.hint) {
    case ModsHint::NoneOn:   /* warning colour once a folder was chosen (the default one ships example mods) */
        colored_line(p.mods_dir.empty() ? col::dim : col::warn, tr(S::mods_none_on), fonts.hint);
        break;
    case ModsHint::IsOneMod:   /* issue #10: one mod's own folder was chosen; use the folder holding it */
        app.mods_notice = trf(S::mods_is_one_mod, adv.folder.c_str());
        p.mods_dir = adv.folder, ch = true, app.mods_time = -1;
        break;
    case ModsHint::Nested:
        colored_line(col::warn, trf(S::mods_nested, adv.folder.c_str()), fonts.hint);
        if (ImGui::Button(tr(S::mods_use_folder))) p.mods_dir = adv.folder, ch = true, app.mods_time = -1;
        break;
    case ModsHint::NoModIni: colored_line(col::warn, trf(S::mods_no_ini, names(app.mods.no_ini).c_str()), fonts.hint); break;
    default: break;   /* Archives: the line below */
    }
    if (!app.mods.archives.empty()) colored_line(col::warn, trf(S::mods_archives, names(app.mods.archives).c_str()), fonts.hint);
    if (!adv.missing.empty()) colored_line(col::warn, trf(S::mods_missing_on, names(adv.missing).c_str()), fonts.hint);
    end_card();
    mods_backups_card(app, running);
    return ch;
}

/* ---- Shell ---- */

/* Text drawn glyph by glyph with extra spacing between them (CSS letter-spacing); its width. */
static float spaced_text(ImDrawList *dl, ImFont *f, ImVec2 p, ImU32 c, const char *text, float spacing) {
    return kit_spaced_text(dl, f, f->FontSize, p, c, text, spacing);
}

/* A polygon given in fractions of the box a..b (x, y pairs), turned by deg about the box centre. */
static std::vector<ImVec2> box_poly(ImVec2 a, ImVec2 b, const float (*pts)[2], int n, float deg = 0) {
    const float r = deg * 3.14159265f / 180, cr = cosf(r), sr = sinf(r), cx = (a.x + b.x) / 2, cy = (a.y + b.y) / 2;
    std::vector<ImVec2> out;
    for (int i = 0; i < n; i++) {
        float x = a.x + pts[i][0] * (b.x - a.x) - cx, y = a.y + pts[i][1] * (b.y - a.y) - cy;
        out.push_back(ImVec2(cx + x * cr - y * sr, cy + x * sr + y * cr));
    }
    return out;
}

/* A filled polygon shaded from c0 at y0 to c1 at y1. */
static void poly_gradient(ImDrawList *dl, const std::vector<ImVec2> &pts, float y0, ImU32 c0, float y1, ImU32 c1) {
    const int v0 = dl->VtxBuffer.Size;
    dl->AddConcavePolyFilled(pts.data(), (int)pts.size(), c0);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, ImVec2(0, y0), ImVec2(0, y1), c0, c1);
}

/* The sidebar as a subway car's side: brushed steel panels with seams, a rivet column on each
 * edge, and the window lights of a passing train sweeping across every 16 s. */
static void steel_side(ImDrawList *dl, ImVec2 a, ImVec2 b, bool still) {
    const float w = b.x - a.x;
    static const struct { float p; ImU32 c; } STEEL[] = {{0, IM_COL32(58, 60, 66, 255)}, {0.38f, IM_COL32(36, 38, 42, 255)},
                                                         {0.6f, IM_COL32(47, 49, 54, 255)}, {1, IM_COL32(28, 29, 32, 255)}};
    for (int i = 0; i < 3; i++)
        dl->AddRectFilledMultiColor(ImVec2(a.x + w * STEEL[i].p, a.y), ImVec2(a.x + w * STEEL[i + 1].p, b.y), STEEL[i].c, STEEL[i + 1].c,
                                    STEEL[i + 1].c, STEEL[i].c);
    for (float x = a.x; x < b.x; x += 3) dl->AddRectFilled(ImVec2(x, a.y), ImVec2(x + 1, b.y), rgba(255, 255, 255, 0.025f));
    for (float y = a.y + 118; y < b.y; y += 120) {
        dl->AddRectFilled(ImVec2(a.x, y), ImVec2(b.x, y + 2), rgba(0, 0, 0, 0.55f));
        dl->AddRectFilled(ImVec2(a.x, y + 2), ImVec2(b.x, y + 3), rgba(255, 255, 255, 0.06f));
    }
    for (float x : {a.x + 8, b.x - 10})
        for (float y = a.y + 22; y < b.y - 10; y += 24) {
            dl->AddCircleFilled(ImVec2(x, y), 2.4f, rgba(90, 93, 99, 0.7f), 10);
            dl->AddCircleFilled(ImVec2(x, y), 1.2f, rgba(183, 186, 192, 0.7f), 8);
        }
    float offset, opacity;
    train_sweep(still ? 0 : g_now, offset, opacity);
    if (opacity > 0)
        for (float x = fmodf(offset, TRAIN_PERIOD) - TRAIN_PERIOD; x < w; x += TRAIN_PERIOD)
            dl->AddRectFilled(ImVec2(a.x + x + TRAIN_LIT0, a.y), ImVec2(a.x + x + TRAIN_LIT1, b.y), rgba(255, 226, 170, 0.55f * opacity));
    dl->AddRectFilled(ImVec2(b.x - 2, a.y), b, rgba(17, 17, 17));
}

/* The selected page's entry: a strip of torn grey gaffer tape, slightly askew. */
static void gaffer_tape(ImDrawList *dl, ImVec2 a, ImVec2 b) {
    static const float TORN[][2] = {{0, 0.12f}, {0.03f, 0}, {0.07f, 0.09f}, {0.1f, 0.02f}, {0.92f, 0.03f}, {0.96f, 0.1f}, {1, 0.04f},
                                    {0.98f, 0.5f}, {1, 0.92f}, {0.95f, 1}, {0.91f, 0.9f}, {0.06f, 0.97f}, {0.02f, 0.88f}, {0, 1}};
    const int n = (int)(sizeof TORN / sizeof TORN[0]);
    ImVec2 ta(a.x - 4, a.y + 3), tb(b.x + 6, b.y - 3);
    std::vector<ImVec2> shadow = box_poly(ImVec2(ta.x, ta.y + 2), ImVec2(tb.x, tb.y + 2), TORN, n, -1.2f);
    dl->AddConcavePolyFilled(shadow.data(), n, rgba(0, 0, 0, 0.4f));
    poly_gradient(dl, box_poly(ta, tb, TORN, n, -1.2f), ta.y, rgba(200, 198, 191), tb.y, rgba(169, 167, 160));
    for (float x = ta.x + 4; x < tb.x - 4; x += 5) /* the tape's weave */
        dl->AddRectFilled(ImVec2(x, ta.y + 4), ImVec2(x + 2, tb.y - 4), rgba(0, 0, 0, 0.05f));
}

/* PLAY: a slab of red spray paint with a black edge and paint drips that slowly grow; on hover a
 * red mist and a short shake. Grey while it cannot be used. */
static void spray_slab(App &app, ImVec2 size, bool running) {
    const bool off = !play_enabled(app.wizard, running, app.check.ready());
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(off);
    if (ImGui::InvisibleButton("##play", size)) {
        std::string err;
        app.message = app_play(app, &err) ? std::string() : trf(S::could_not_start, err.c_str());
    }
    const bool hovered = ImGui::IsItemHovered() && !off, held = ImGui::IsItemActive();
    ImGui::EndDisabled();
    const HomeArt &art = app.home;
    const double t = art.still ? 0 : g_now;
    static double hover_since = -1;
    if (!hovered) hover_since = -1;
    else if (hover_since < 0) hover_since = g_now;
    ImVec2 o = p;
    if (hovered && !art.still && g_now - hover_since < 0.64) { /* two quick shakes */
        static const float SHAKE[][2] = {{0, 0}, {-2, 1}, {2, -1}, {-1, -1}, {0, 0}};
        float ph = (float)fmod((g_now - hover_since) / 0.32, 1) * 4;
        int k = (int)ph;
        float u = ph - k;
        o.x += SHAKE[k][0] + (SHAKE[k + 1][0] - SHAKE[k][0]) * u, o.y += SHAKE[k][1] + (SHAKE[k + 1][1] - SHAKE[k][1]) * u;
    }
    if (held) o.x += 1, o.y += 1;
    const ImVec2 e(o.x + size.x, o.y + size.y);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    if (hovered) soft_light(dl, art.soft, ImVec2((o.x + e.x) / 2, (o.y + e.y) / 2), size.x / 2 + 26, size.y / 2 + 26, rgba(227, 18, 12, 0.45f));
    const ImU32 paint = off ? rgba(74, 74, 74) : u32(col::spray_dark), edge = rgba(11, 11, 11);
    /* the drips hang from just under the slab's lower edge (the prototype's 204 x 40 drawing) */
    static const struct { float x, w, len, early; } DRIPS[] = {{26, 7, 18, 1}, {71, 5, 11, 4}, {126, 8, 24, 2.5f}, {168, 6, 14, 5.5f}};
    const float sx = size.x / 204, top = o.y + size.y - 4;
    for (const auto &d : DRIPS) {
        const float x0 = o.x + d.x * sx, dw = d.w * sx, len = (d.len + d.w / 2) * drip_scale(t, d.early);
        dl->AddRectFilled(ImVec2(x0, top), ImVec2(x0 + dw, top + len), paint, dw / 2, ImDrawFlags_RoundCornersBottom);
        dl->AddRect(ImVec2(x0, top), ImVec2(x0 + dw, top + len), edge, dw / 2, ImDrawFlags_RoundCornersBottom, 2);
    }
    if (const float ph = (float)fmod(t + 2.5, 7) / 7; ph > 0.68f) { /* now and then a drop falls */
        const float u = (ph - 0.68f) / 0.32f, alpha = ph < 0.7f ? (ph - 0.68f) / 0.02f : 1 - (ph - 0.7f) / 0.3f;
        dl->AddCircleFilled(ImVec2(o.x + 130 * sx, top + 30 + 60 * u * u), 3, off ? rgba(74, 74, 74, alpha) : u32(col::spray_dark, alpha), 12);
    }
    static const float SLAB[][2] = {{0.01f, 0.04f}, {0.08f, 0}, {0.3f, 0.03f}, {0.55f, 0}, {0.8f, 0.02f}, {0.99f, 0}, {1, 0.3f},
                                    {0.98f, 0.7f}, {1, 1}, {0.7f, 0.97f}, {0.4f, 1}, {0.1f, 0.98f}, {0, 1}, {0.02f, 0.6f}};
    const int n = (int)(sizeof SLAB / sizeof SLAB[0]);
    std::vector<ImVec2> slab = box_poly(o, e, SLAB, n);
    poly_gradient(dl, slab, o.y, off ? rgba(110, 110, 110) : u32(col::spray_hi), o.y + size.y * 0.7f, off ? rgba(70, 70, 70) : u32(col::spray_dark));
    if (!off) { /* the spray's lighter core */
        dl->PushClipRect(o, e, true);
        soft_light(dl, art.soft, ImVec2(o.x + size.x * 0.3f, o.y + size.y * 0.2f), size.x * 0.66f, size.y * 0.44f, rgba(255, 140, 110, 0.35f));
        dl->PopClipRect();
    }
    dl->AddPolyline(slab.data(), n, edge, ImDrawFlags_Closed, 2.5f);
    const char *label = running ? tr(S::running_caps) : tr(S::play);
    ImFont *f = fonts.display;
    const float spacing = f->FontSize * 0.1f, tw = spaced_text(nullptr, f, ImVec2(0, 0), 0, label, spacing);
    ImVec2 tp(o.x + (size.x - tw) / 2, o.y + (size.y - f->FontSize) / 2);
    spaced_text(dl, f, ImVec2(tp.x + 3, tp.y + 3), rgba(0, 0, 0), label, spacing);
    spaced_text(dl, f, tp, off ? rgba(150, 150, 150) : rgba(255, 255, 255), label, spacing);
    focus_ring(dl, o, e, 4);
}

static void sidebar(App &app, bool running) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 wp = ImGui::GetWindowPos();
    float wh = ImGui::GetWindowHeight();
    const bool still = app.home.still;
    steel_side(dl, wp, ImVec2(wp.x + SIDEBAR_W, wp.y + wh), still);
    /* bottom block first: a short window (a small screen at a large interface size) gets a smaller
     * PLAY, no PROFILE caption, and the page entries share what is left */
    const bool short_h = wh < 600, tiny_h = wh < 520, narrow = SIDEBAR_W < 230;
    /* the car number plate, then the WR mark and the wordmark */
    ImFont *cf = fonts.caps;
    const float plate_w = spaced_text(nullptr, cf, ImVec2(0, 0), 0, "7914", 2);
    ImVec2 pa(wp.x + 22, wp.y + 14), pb(pa.x + plate_w + 14, pa.y + cf->FontSize + 8);
    dl->AddRectFilled(pa, pb, rgba(27, 28, 31), 2);
    dl->AddRect(pa, pb, rgba(85, 88, 95), 2);
    spaced_text(dl, cf, ImVec2(pa.x + 7, pa.y + 4), rgba(201, 203, 208), "7914", 2);
    const float mark = short_h || narrow ? 46 : 60, brand_y = pb.y + (short_h ? 8 : 12);
    ImVec2 ma(wp.x + 16, brand_y);
    if (app.home.mark) {
        dl->AddImage(tid(app.home.mark), ImVec2(ma.x + 2, ma.y + 3), ImVec2(ma.x + mark + 2, ma.y + mark + 3), ImVec2(0, 0), ImVec2(1, 1), rgba(0, 0, 0, 0.55f));
        dl->AddImage(tid(app.home.mark), ma, ImVec2(ma.x + mark, ma.y + mark));
    }
    ImFont *wf = fonts.heading;
    const float words_h = wf->FontSize + 2 + cf->FontSize, wx = ma.x + mark + 8, wy = ma.y + (mark - words_h) / 2;
    dl->AddText(wf, wf->FontSize, ImVec2(wx, wy), u32(col::ink), "WARRIORS");
    spaced_text(dl, cf, ImVec2(wx + 1, wy + wf->FontSize + 2), u32(col::spray_hi), "REBORN", cf->FontSize * 0.34f);

    const float pad = 16, play_h = short_h ? 50 : 64, drip_room = short_h ? 16 : 22, w = SIDEBAR_W - pad * 2;
    Problem pr = copy_problem(app.check);
    bool ok = pr.headline.empty();
    std::string preparing;
    if (app.mod_prep) {
        const App::ModPrep &mp = *app.mod_prep;
        const ModAssetsJob &j = mp.jobs[mp.at < (int)mp.jobs.size() ? (int)mp.at : (int)mp.jobs.size() - 1];
        preparing = trf(S::mods_preparing, (ui_lang() == Lang::Es && !j.name_es.empty() ? j.name_es : j.name).c_str());
    }
    std::string status = app.wizard          ? trf(S::setup_step, app.wizard_step + 1)
                         : !preparing.empty()   ? preparing
                         : !app.message.empty() ? app.message
                         : running              ? tr(S::game_running)
                         : ok                   ? tr(S::ready)
                                                : pr.headline;
    ImVec4 sc = app.wizard || !preparing.empty() ? col::dim : !app.message.empty() ? col::bad : running || ok ? col::good : col::sodium;
    ImFont *f = fonts.hint;
    ImVec2 ss = f->CalcTextSizeA(f->FontSize, FLT_MAX, w - 18, status.c_str());
    float play_y = wh - drip_room - play_h, status_y = play_y - (short_h ? 10 : 14) - ss.y,
          profile_y = status_y - (short_h ? 10 : 16) - ImGui::GetFrameHeight();
    float block_top = tiny_h ? profile_y - 12 : profile_y - 26;
    if (!tiny_h) dl->AddText(fonts.caps, fonts.caps->FontSize, ImVec2(wp.x + pad, wp.y + profile_y - 22), u32(col::dim), tr(S::profile_caps));

    const float nav_top = brand_y - wp.y + mark + (short_h ? 10 : 16);
    float step = (block_top - 8 - nav_top) / (int)Page::Count; /* entry + gap, at most the roomy 44 */
    step = step > 44 ? 44 : step < 28 ? 28 : step;
    const float entry_h = step - 2;
    for (int i = 0; i < (int)Page::Count; i++) {
        ImGui::SetCursorPos(ImVec2(pad, nav_top + i * step));
        ImVec2 pos = ImGui::GetCursorScreenPos(), size(SIDEBAR_W - pad * 2, entry_h);
        bool sel = !app.wizard && app.page == (Page)i;
        ImGui::BeginDisabled(app.wizard);
        if (ImGui::InvisibleButton(PAGE_KEYS[i], size)) {
            app.page = (Page)i;
            app.dirty = true;
        }
        bool hovered = ImGui::IsItemHovered();
        ImVec2 end(pos.x + size.x, pos.y + size.y);
        focus_ring(dl, pos, end, 4);
        ImGui::EndDisabled();
        if (sel) gaffer_tape(dl, pos, end);
        ImU32 tc = app.wizard ? u32(col::dim) : sel ? rgba(20, 20, 22) : hovered ? rgba(255, 255, 255) : rgba(194, 196, 202);
        ImVec2 ts = fonts.nav->CalcTextSizeA(fonts.nav->FontSize, FLT_MAX, 0, tr(PAGE_NAMES[i]));
        ImVec2 tp(pos.x + 14, pos.y + (size.y - ts.y) / 2);
        if (hovered && !sel) soft_light(dl, app.home.soft, ImVec2(tp.x + ts.x / 2, tp.y + ts.y / 2), ts.x / 2 + 14, ts.y, rgba(242, 162, 58, 0.18f));
        dl->AddText(fonts.nav, fonts.nav->FontSize, tp, tc, tr(PAGE_NAMES[i]));
    }

    ImGui::SetCursorPos(ImVec2(pad, profile_y));
    ImGui::SetNextItemWidth(w);
    ImGui::BeginDisabled(running || app.wizard);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(20 / 255.f, 21 / 255.f, 24 / 255.f, 1));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(30 / 255.f, 31 / 255.f, 35 / 255.f, 1));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(20 / 255.f, 21 / 255.f, 24 / 255.f, 1));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(69 / 255.f, 72 / 255.f, 79 / 255.f, 1));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 3);
    if (ImGui::BeginCombo("##sidebar-profile", app_profile(app)->name.c_str())) {
        for (size_t i = 0; i < app.file.profiles.size(); i++) {
            ImGui::PushID((int)i);
            if (ImGui::Selectable(app.file.profiles[i].name.c_str(), app.selected == (int)i)) {
                app.selected = (int)i;
                app.check_time = -1;
                app.dirty = true;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(4);
    ImGui::EndDisabled();
    ImVec2 dot(wp.x + pad + 5, wp.y + status_y + f->FontSize * 0.5f + 1);
    soft_light(dl, app.home.soft_add, dot, 9, 9, u32(sc, 0.5f));
    dl->AddCircleFilled(dot, 3.5f, u32(sc));
    dl->AddText(f, f->FontSize, ImVec2(wp.x + pad + 18, wp.y + status_y), u32(sc), status.c_str(), nullptr, w - 18);
    ImGui::SetCursorPos(ImVec2(pad, play_y));
    play_button(app, ImVec2(w, play_h), running);
}

bool app_animating(const App &app) { return !app.wizard && app.page == Page::Home && !app.home.still; }

/* Film grain over the Home page only (the night scene), a fresh pattern ten times a second, kept
 * faint: over the settings pages it made the text hard to read. */
static void film_grain(const App &app) {
    const HomeArt &art = app.home;
    if (!art.grain || app.wizard || app.page != Page::Home) return;
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    const uint32_t k = art.still ? 0 : (uint32_t)(g_now * 10);
    const float T = (float)GRAIN_TILE, ox = (float)((k * 2654435761u >> 8) % GRAIN_TILE), oy = (float)((k * 40503u + 17) % GRAIN_TILE);
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    for (float y = vp->Pos.y - oy; y < vp->Pos.y + vp->Size.y; y += T)
        for (float x = vp->Pos.x - ox; x < vp->Pos.x + vp->Size.x; x += T)
            dl->AddImage(tid(art.grain), ImVec2(x, y), ImVec2(x + T, y + T), ImVec2(0, 0), ImVec2(1, 1), rgba(255, 255, 255, 0.035f));
}

std::string app_game_dir(App &app) {
    const Profile &p = *app_profile(app);
    if (!app.check.disc_ok || app.check.xbe.status != XbeStatus::Ok) return "";
    return from_install(app, p.disc);
}

void app_draw(App &app, double now) {
    g_now = now;
    if (app.check_time < 0 || now - app.check_time > CHECK_PERIOD) {
        app.check = check_copy(*app_profile(app));
        app.check_time = now;
        std::string hd = path_join(exe_dir(), CHARACTERS_HD_DIR);
        app.hd_models = is_dir(hd) ? count_wmesh(hd) : -1;
        app.relief_pack = is_dir(path_join(install_dir(app), RELIEF_PACK_DIR));
        g_char_maps = !find_char_maps(install_dir(app)).empty();
    }
    bool running = child_poll(app.child);
    if (app.run_watch && !running) {   /* the game exited: its in-game settings, a restart */
        std::string err;
        if (!app_after_exit(app, &err) && !err.empty()) app.message = trf(S::could_not_start, err.c_str());
        running = child_poll(app.child);
    }
    if (app.mod_prep && app.mod_prep->work.ready()) {   /* "Preparing mods" done: record, then start */
        for (const ModAssetsResult &r : app.mod_prep->work.get()) {
            if (r.ok) app.mod_assets_errors.erase(r.id);
            else app.mod_assets_errors[r.id] = r.error;
        }
        const bool bench = app.mod_prep->bench;
        app.mod_prep.reset();
        std::string err;
        if (!app_launch(app, bench, &err, false, true)) app.message = trf(S::could_not_start, err.c_str());
        running = child_poll(app.child);
    }
    if (app.bench_pending && !running) {   /* the benchmark run ended: its report, if written */
        app.bench_pending = false;
        if (!read_file(app.bench_path, app.bench_text, 64 * 1024)) app.bench_text.clear();
    }
    bool extracted = iso_poll(app, *app_profile(app));
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    const bool narrow = vp->WorkSize.x < 1000; /* logical pixels */
    SIDEBAR_W = narrow ? 204 : 240;
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("warriors-launcher", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                                  ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar();
    /* a soft shade toward the bottom, over the background art */
    ImDrawList *bg = ImGui::GetWindowDrawList();
    ImVec2 a = vp->WorkPos, b(vp->WorkPos.x + vp->WorkSize.x, vp->WorkPos.y + vp->WorkSize.y);
    bg->AddRectFilledMultiColor(ImVec2(a.x, a.y + vp->WorkSize.y * 0.45f), b, u32(col::shade, 0), u32(col::shade, 0), u32(col::shade),
                                u32(col::shade));
    ImVec2 spacing = ImGui::GetStyle().ItemSpacing;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));

    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0)); /* the steel is drawn by sidebar() */
    ImGui::BeginChild("sidebar", ImVec2(SIDEBAR_W, 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, spacing);
    sidebar(app, running);
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    ImGui::SameLine(0, 0);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, narrow ? ImVec2(20, 20) : ImVec2(32, 28));
    ImGui::BeginChild("content", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, spacing);
    Profile &p = *app_profile(app);
    bool ch = false;
    kit_art.soft = app.home.soft, kit_art.soft_add = app.home.soft_add;
    if (!app.wizard) { /* the night behind the pages (the wizard keeps the game's splash) */
        const ImVec2 cp = ImGui::GetWindowPos(), cs = ImGui::GetWindowSize();
        kit_night(ImGui::GetWindowDrawList(), cp, ImVec2(cp.x + cs.x, cp.y + cs.y));
    }
    if (app.padmap.active && (app.wizard || app.page != Page::Controls)) padmap_end(app, "", false);   /* left the page */
    if (app.wizard) ch |= draw_wizard(app, p);
    else switch (app.page) {
        case Page::Home: page_home(app, running); break;
        case Page::Display: ch |= page_display(app, p); break;
        case Page::Game: ch |= page_game(app, p); break;
        case Page::Controls: ch |= page_controls(app, p); break;
        case Page::Mods: ch |= page_mods(app, p, running); break;
        default: ch |= page_options(app, p, running); break;
        }
    if (!app.wizard) street_lamp(app);
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::End();
    film_grain(app);

    Profile &now_p = *app_profile(app); /* Options may have changed the selected profile */
    if (ch || extracted) {
        now_p.preset = preset_key(detect_preset(now_p));
        app.dirty = true;
        app.check_time = -1;
    }
    if (app.dirty && !ImGui::IsAnyItemActive()) app_save(app);
}

} // namespace launcher
