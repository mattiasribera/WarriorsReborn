/* Start the game directly (#19): when the launcher's "Start the game directly" option is on, opening
 * warriors-launcher starts the saved profile as PLAY does, without showing the window. Holding Shift
 * while it starts (Windows), or --show-launcher on its command line, opens the launcher instead, and
 * so does anything PLAY would not start or the Home page would want to show first. The rules are
 * here so launcher_test can pin them; main.cpp gathers the inputs. */
#ifndef LAUNCHER_AUTOSTART_H
#define LAUNCHER_AUTOSTART_H

namespace launcher {

/* What the launcher has to say before a game starts. */
struct AutostartChecks {
    bool wizard = false;        /* the first-run setup is due */
    bool ready = true;          /* the game copy passes the XBE/disc checks (CopyCheck::ready) */
    bool crash_notice = false;  /* the Home page's "the game closed with mods on" notice is due */
    bool load_problem = false;  /* the profiles file failed to load or had warnings */
    bool game_running = false;  /* a game a launcher started still runs (platform.h GameLock) */
};

/* True when nothing above would stop PLAY or show a notice: the game may start without the window. */
bool autostart_checks_ok(const AutostartChecks &c);

/* True: start the game directly. False: open the launcher window. */
bool autostart_game(bool option_on, bool shift_held, bool show_launcher_arg, bool checks_ok);

} // namespace launcher
#endif
