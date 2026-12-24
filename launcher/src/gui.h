/* Launcher state and the Dear ImGui window: a sidebar of pages (Home, Display, Game, Controls, Options) with
 * the profile, the run status and PLAY at its bottom, and the selected page as frosted cards of
 * settings rows over the background (the blurred title image of the player's own game, drawn by
 * main.cpp). A missing profiles file (or setup_done = 0) opens the first-run wizard instead. The
 * state and Play also back the headless --print-argv / --play modes and the --capture
 * screenshots. */
#ifndef LAUNCHER_GUI_H
#define LAUNCHER_GUI_H
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "async.h"
#include "backup.h"
#include "gpu.h"
#include "iso.h"
#include "keymap.h"
#include "padmap.h"
#include "platform.h"
#include "mods.h"
#include "profile.h"
#include "report.h"
#include "scn.h"
#include "settings_sync.h"
#include "xbe_check.h"

namespace launcher {

enum class Page { Home, Display, Game, Controls, Mods, Options, Count };
const char *page_key(Page page);                    /* home|display|game|controls|options */
/* Also takes the launcher v2 keys (play, graphics, hud, gameplay, setup, advanced). */
bool page_from_key(const std::string &key, Page &out);

/* Getting the game from the player's own disc image (wizard step 2 and the Game page): the
 * image is read on the UI thread when chosen (only its folder tables and default.xbe header),
 * then extracted by a worker thread. */
struct IsoJob; /* gui.cpp: the worker's state */
struct IsoSetup {
    bool use_folder = false;     /* "I already have an extracted folder" instead */
    bool setup_open = false;     /* the Game page's fold-out */
    std::string iso, dest;       /* the chosen image; the folder it goes to (default <install>/game) */
    std::string opened;          /* the iso path img and xbe were read from */
    bool img_ok = false;
    std::string img_err;
    IsoImage img;
    XbeCheck xbe;
    std::string space_for;       /* the dest need/avail were computed for */
    uint64_t need = 0, avail = 0;
    bool avail_known = false;
    IsoJob *job = nullptr;       /* while a worker extracts */
    std::string result;          /* the last extraction's outcome, in plain language */
    bool result_ok = false;
};

/* An attached controller as main.cpp reads it each frame (SDL_GameController button and axis
 * order: A B X Y Back Guide Start LStick RStick LB RB Up Down Left Right; LX LY RX RY LT RT), or a
 * joystick SDL does not know as a game controller (is_controller false, no button state). */
struct PadView {
    bool connected = false, can_rumble = false;
    bool is_controller = false;
    bool playstation = false;         /* SDL's type: PS3, PS4 or PS5 (auto icons use the glyph pack) */
    bool custom = false;              /* the player's line from gamecontrollerdb.txt is in use */
    std::string name, guid;           /* name: SDL's; guid: SDL_JoystickGetGUIDString */
    std::string key;                  /* its ControllerPref key (controller_key: GUID, GUID#K) */
    int nth = 1;                      /* 1 + the controllers with its GUID attached before it */
    bool button[15] = {};
    float axis[6] = {};               /* -1..1 (triggers 0..1) */
    PadRaw raw;                       /* the joystick's own buttons, axes and hats */
};

/* The controller set-up of the Controls page (padmap.h), and its requests to main.cpp. */
struct PadMapState {
    bool active = false;
    int step = 0;                     /* PAD_TARGETS index; PAD_TARGET_COUNT: the save step */
    PadBinding binds[PAD_TARGET_COUNT];
    PadCapture capture;
    std::string guid, name;           /* of the controller being set up */
    std::string last;                 /* the last captured input, in plain words */
    std::string notice;
    bool notice_warn = false;
    std::string apply;                /* main.cpp: a mapping line to add now */
    std::string reset_guid;           /* main.cpp: re-add SDL's own mapping of this GUID */
};

/* The Controls page: the key map of the selected profile's key map file, and a key capture. */
struct ControlsState {
    std::string path;                 /* the file the map was loaded from / is saved to */
    bool loaded = false, file_exists = false;
    KeyMap map;
    int ignored = 0;                  /* invalid lines when it was loaded */
    int capture_control = -1, capture_slot = 0, capture_frames = 0;
    std::string notice;
    bool notice_warn = false;
    int pad_capture = -1;             /* the action a controller button is being chosen for */
    bool pad_armed = false;           /* every controller input was let go since the choice opened */
    std::string pad_notice;
    bool pad_notice_warn = false;
};

/* The Options page's save backups of the selected profile (backup.h). */
struct BackupState {
    std::string save, root;           /* the save folder and its backups the list is of */
    std::vector<BackupInfo> list;
    double listed = -1;               /* when list was read */
    int confirm = -1;                 /* the entry the restore question is about */
    std::string notice;               /* the last backup or restore, in plain words */
    bool notice_warn = false;
};

/* The Home page's log viewer: the last game log, read back with a level filter. */
struct LogViewState {
    bool open = false;
    std::string path;                 /* the log lines is of */
    std::vector<std::string> lines;
    std::vector<LogLevel> levels;
    int filter = 0;                   /* 0 all, 1 warnings and errors, 2 errors */
    double read = -1;                 /* when lines was read */
    uint64_t size = 0;                /* the log's size then */
    bool to_end = false;              /* scroll to the last line on the next frame */
    std::string notice;
};

/* The Home scene's art as main.cpp uploads it (renderer texture handles as ImTextureID values, 0:
 * none) and the scene that animates it. The game pieces (wheel, neon rings, sign, scene) come from
 * the player's game folder off the UI thread (home_scene.h home_bake); until they are in, or
 * without a game, the scene is drawn without the wheel. */
struct HomeArt {
    uint64_t wheel = 0, neon[4] = {}, sign = 0;   /* wheel: blended; neon (slots a..d) and sign: additive */
    Scene scene;
    uint64_t soft = 0, soft_add = 0;              /* a white radial falloff, blended / additive */
    uint64_t grain = 0;                           /* film grain tile, GRAIN_TILE pixels square */
    uint64_t mark = 0;                            /* the WR mark (assets/icon/wr-bare.ico) */
    bool still = false;                           /* --capture: one representative still (t 0, neons lit) */
};

struct App {
    std::string ini_path, log_dir;
    ProfileFile file;
    std::vector<std::string> warnings;  /* from loading the profiles file */
    int selected = 0;
    bool dirty = false;                 /* saved once no widget is being edited */
    bool read_only = false;             /* --capture: never write the profiles file */
    std::string message;                /* last error or notice for the sidebar */

    CopyCheck check;                    /* of the selected profile, refreshed on edits and timed */
    double check_time = -1;
    int hd_models = -1;                 /* *.wmesh in characters-hd next to the launcher; -1 without the folder */
    bool relief_pack = false;           /* relief-pack next to the game (install folder), see launch_argv */

    Page page = Page::Home;
    bool wizard = false;                /* the first-run wizard replaces the pages */
    int wizard_step = 0;                /* 0-3 */
    bool hud_customize = false;         /* the HUD bars' customize rows (Display page) */
    std::string desktop_res;            /* "WxH" of the desktop, empty when unknown */
    int display_hz_max = 0;             /* highest refresh rate among the screen's modes (0 unknown): frame generation needs 120 Hz */
    float ui_scale = 1;                 /* interface scale in use (main.cpp; uiscale.h) */
    float ui_scale_auto = 1;            /* what Auto picks on this screen */
    bool quit = false;                  /* set by Play with "Close launcher when the game starts" */

    /* The Mods page: the profile's mods folder, scanned when it changes and every few seconds. */
    ModList mods;
    std::string mods_dir;
    double mods_time = -1;
    std::string mods_notice;   /* the Mods page's note after it fixed the chosen folder (issue #10) */
    /* The Mods page's save backups for mods (<hdd>/mods-backups, mods.h) and the restore choice. */
    BackupState mods_backups;
    int mods_restore_pick = 0;
    /* Home's "closed with mods on" notice: the log last read for it, the game's state then, and
     * the mods its crash dump lists (mods.h crash_mods). */
    std::string crash_log;
    bool crash_running = false;
    std::vector<std::string> crash_list;
    /* "Preparing mods": PLAY first builds the enabled mods' assets.ini on a worker (mods.h
     * mods_assets_due / mods_assets_build), shows the progress where PLAY was, then starts the
     * game. mod_assets_errors: the last failure per mod id, shown under it on the Mods page. */
    struct ModPrep {
        std::vector<ModAssetsJob> jobs;
        std::string disc, hdd;
        std::atomic<int> at{0};   /* the job being built (jobs.size() once done) */
        bool bench = false;
        Async<std::vector<ModAssetsResult>> work;
    };
    std::unique_ptr<ModPrep> mod_prep;
    std::map<std::string, std::string> mod_assets_errors;
    bool mod_prep_sync = false;   /* headless --play: build on this thread, then start */

    IsoSetup iso;
    ControlsState controls;
    BackupState backups;
    LogViewState log_view;
    std::vector<PadView> pads;          /* every attached controller, in the order they were opened (main.cpp) */
    PadView pad;                        /* the one the Controller card shows and sets up (main.cpp) */
    std::string pad_selected;           /* its key (Test in the Controllers card); empty: the first */
    bool pad_scroll = false;            /* bring the Controller card into view on the next frame */
    PadMapState padmap;
    bool rumble_test = false;           /* set by the Controls page, consumed by main.cpp */
    std::string background_note;        /* where the background came from, or why it is plain */
    HomeArt home;                       /* the Home scene's textures and scene (main.cpp) */
    /* The graphics card, probed once per run on a worker from the window's start (app_gpu_start;
     * at once for a first-run profile, before the window), the preset it recommends and the
     * profile that got it (Home says why while it still matches). */
    bool gpu_probed = false;
    GpuChoice gpu;
    /* A usable 32-bit Vulkan device (1), none (0: the game's frames would be black), not probed
     * yet (-1): set from the GPU probe's result once its worker is done (Home warns only then);
     * --capture pins it so pictures match on any machine. */
    int vulkan_driver = -1;
    Preset gpu_preset = Preset::Balanced;
    std::string gpu_profile;
    Async<GpuProbe> gpu_job;
    /* The device bytes of each texture pack folder the meter needs, scanned on a worker once per
     * folder and run (vram.h pack_device_bytes), by folder + "|bc" / "|png". */
    std::map<std::string, std::unique_ptr<Async<uint64_t>>> pack_jobs;
    bool sync_jobs = false;             /* --capture: the workers' results are waited for */

    Child child;

    GameLock game_lock;   /* held from PLAY until the game exits (#19: another launcher sees it running) */
    bool launched = false;
    std::string run_profile, log_path;
    /* "Run benchmark": the report file of the run in progress (bench_pending) or of the last one, and
     * its text once the game has exited (empty: none, or it was not written). */
    std::string bench_path, bench_text;
    bool bench_pending = false;
    /* The in-game settings sync (settings_sync.h): a started game whose exit is not handled yet,
     * when it started, the restart chain, the next launch being a restart (--skip-intro) and the
     * last merge's note. */
    bool run_watch = false;
    double run_start = 0;
    RestartPolicy restart;
    bool relaunch = false;
    std::string sync_note;
};

/* Probes the graphics card once per run (gpu.h), refreshes the detection kept in the profiles
 * file's [launcher] section and keeps the recommended preset in app.gpu_preset. The probe (a
 * Vulkan instance: seconds on a laptop that wakes its discrete GPU) runs on a worker:
 * app_gpu_start starts it, app_gpu_ready takes its result without blocking, app_detect_gpu waits
 * for it (a first run before the window, New). */
void app_gpu_start(App &app);
bool app_gpu_ready(App &app);
void app_detect_gpu(App &app);
/* "Detectamos: <GPU> — recomendado: <preset>" for the wizard and the Display page; "Detecting
 * your graphics card..." while the probe runs. */
std::string gpu_detected_note(App &app);
/* Why the profile got its preset, while it is the probed one and still matches it; else empty. */
std::string auto_preset_note(const App &app, const Profile &p);

/* Loads ini_path (a missing file gives one recommended profile and the wizard) and selects the
 * saved profile and page. */
void app_load(App &app, const std::string &ini_path, const std::string &log_dir);
bool app_save(App &app);
Profile *app_profile(App &app);
int app_find(const App &app, const std::string &name); /* -1 when absent */

/* The game folder the background is made from: the profile's game copy once it checks out as The
 * Warriors, else empty (plain background). */
std::string app_game_dir(App &app);

/* The argv Play starts: build_argv with the controllers' players (--pad-slot) and the xbrun path
 * resolved (xbrun_path), run in the xbrun binary's folder. */
std::vector<std::string> launch_argv(const App &app, const Profile &p);
bool app_play(App &app, std::string *err);
/* The in-game settings at start-up (the GUI and --play): the pending file merged into the profiles
 * file. */
void app_sync_startup(App &app);
/* The game exited: its pending settings merged and saved; on the restart exit code (RestartPolicy)
 * the same profile started again with --skip-intro. True when it was started again. */
bool app_after_exit(App &app, std::string *err);
/* #19: nothing stops PLAY and nothing on Home asks first (first-run setup, the copy's checks, the
 * crash-with-mods notice, a profiles file problem, a game a launcher started still running): "Start the game directly" may skip the window. */
bool app_autostart_checks_ok(App &app);
/* Play once with --no-mods added (Home's notice after a crash with mods); the profile is unchanged. */
bool app_play_no_mods(App &app, std::string *err);
/* Runs the selected profile with --bench (add_bench_args); the report is read when the game exits. */
bool app_bench(App &app, std::string *err);
/* The selected profile's save folder (as the game sees its hdd) and its backup folder (empty when
 * the user has no data folder). */
std::string app_save_dir(App &app);
std::string app_backup_root(App &app);
/* The selected profile's save backups for mods: <hdd>/mods-backups (runtime/src/modsafe.h). */
std::string app_mods_backup_root(App &app);
/* "Copy report for a bug" of a log (scrubbed, see report.h); also --report. */
std::string app_bug_report(App &app, const std::string &log_path);

/* Cancels and waits for a running extraction, GPU probe and pack scans (before the launcher exits). */
void app_shutdown(App &app);
/* --capture of the disc image step: a chosen image (fake numbers, no file read) and, when
 * extracting, a worker part-way through. */
void app_capture_iso_demo(App &app, bool extracting);

/* The side of the film grain tile main.cpp makes for HomeArt::grain. */
constexpr int GRAIN_TILE = 128;
/* Whether the window shows the animated Home scene: main.cpp then paces its frames to about 30 a
 * second (an event still wakes it at once), so the animation costs little CPU. */
bool app_animating(const App &app);

/* One frame of the launcher window. */
void app_draw(App &app, double now);

} // namespace launcher
#endif
