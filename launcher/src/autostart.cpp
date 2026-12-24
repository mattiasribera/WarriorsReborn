#include "autostart.h"
#include "uirules.h"

namespace launcher {

bool autostart_checks_ok(const AutostartChecks &c) {
    return play_enabled(c.wizard, false, c.ready) && !c.crash_notice && !c.load_problem && !c.game_running;
}

bool autostart_game(bool option_on, bool shift_held, bool show_launcher_arg, bool checks_ok) {
    return option_on && !shift_held && !show_launcher_arg && checks_ok;
}

} // namespace launcher
