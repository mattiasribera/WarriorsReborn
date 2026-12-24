/* The windowless setup step of third-party launchers (RecompLauncher's `prepare`, recomplauncher.json):
 * extracts the player's disc image into a folder, printing `progress <0..1> <text>` lines, and
 * prints `progress 1 Already built` when that folder is already complete. */
#ifndef LAUNCHER_PREPARE_H
#define LAUNCHER_PREPARE_H
#include <cstdio>
#include <string>

namespace launcher {

/* The file prepare_run writes into the folder once every file is there, and removes before it
 * writes anything: a folder without it is a half-run. */
extern const char *const PREPARE_MARKER;

/* --prepare <dir> [--iso=<file>]. iso may be empty: then only an already complete dir succeeds.
 * Lines go to out (progress lines, wrong-input) and err (messages for the player); poll_ms is the
 * progress polling interval. Returns 0 done or already built, 1 failed, 3 the image is not The
 * Warriors or not a disc image (after a `wrong-input game <reason>` line). */
int prepare_run(const std::string &dir, const std::string &iso, FILE *out, FILE *err, unsigned poll_ms = 200);

} // namespace launcher
#endif
