#include "prepare.h"
#include "iso.h"
#include "platform.h"
#include "xbe_check.h"
#include <atomic>
#include <cstdint>
#include <memory>

namespace launcher {

const char *const PREPARE_MARKER = ".warriors-prepared";

namespace {

struct Job {
    IsoImage img;
    std::string dest, err;
    IsoProgress progress;
    IsoResult result = IsoResult::Failed;
    std::atomic<bool> done{false};
};

void worker(void *arg) {
    Job *j = (Job *)arg;
    j->result = iso_extract(j->img, j->dest, &j->progress, &j->err);
    j->done = true;
}

void progress_line(FILE *out, double frac, const std::string &text) {
    if (frac <= 0 || frac >= 1) fprintf(out, "progress %d %s\n", frac >= 1 ? 1 : 0, text.c_str());
    else fprintf(out, "progress %.3f %s\n", frac, text.c_str());
    fflush(out);
}

/* A complete folder: the marker of a finished run and a default.xbe of The Warriors. */
bool built(const std::string &dir) {
    std::string marker;
    if (!read_file(path_join(dir, PREPARE_MARKER), marker, 4096) || marker.compare(0, 17, "warriors-prepared") != 0) return false;
    return check_xbe_file(path_join(dir, "default.xbe")).status == XbeStatus::Ok;
}

} // namespace

int prepare_run(const std::string &dir, const std::string &iso, FILE *out, FILE *err, unsigned poll_ms) {
    if (built(dir)) {
        progress_line(out, 1, "Already built");
        return 0;
    }
    if (iso.empty()) {
        fprintf(err, "prepare: the game files are not set up yet and no disc image was given.\n");
        return 1;
    }
    /* A half-run of a cancelled setup: its files are resumed by size (a cut-off file is
     * rewritten), only the "finished" marker must never outlive it. */
    remove_file(path_join(dir, PREPARE_MARKER));
    progress_line(out, 0, "Checking your disc image");
    auto job = std::make_unique<Job>();
    job->dest = dir;
    std::string e;
    if (!iso_open(iso, job->img, &e)) {
        fprintf(out, "wrong-input game %s\n", e.c_str());
        fflush(out);
        fprintf(err, "prepare: %s\n", e.c_str());
        return 3;
    }
    XbeCheck xbe = iso_check_xbe(job->img);
    if (xbe.status != XbeStatus::Ok) {
        fprintf(out, "wrong-input game This disc image is not The Warriors (%s). Pick your Xbox disc of The Warriors.\n",
                xbe_status_text(xbe.status));
        fflush(out);
        fprintf(err, "prepare: this disc image is not The Warriors (%s)\n", xbe_status_text(xbe.status));
        return 3;
    }
    uint64_t need = iso_bytes_needed(job->img, dir), avail = 0;
    std::string probe = dir;
    while (!probe.empty() && !is_dir(probe) && path_dir(probe) != probe) probe = path_dir(probe);
    if (free_space(probe.empty() ? "." : probe, avail) && avail < need) {
        fprintf(err, "prepare: not enough free space: %s needed, %s free. Free some space and set up again.\n",
                format_bytes(need).c_str(), format_bytes(avail).c_str());
        return 1;
    }
    Thread t;
    if (!thread_start(t, worker, job.get())) {
        fprintf(err, "prepare: cannot start the extraction thread\n");
        return 1;
    }
    int last = -1;
    while (!job->done) {
        int pct = job->img.total_bytes ? (int)(job->progress.bytes * 100 / job->img.total_bytes) : 100;
        if (pct != last) {
            last = pct;
            progress_line(out, pct * 0.0098, "Extracting your disc (" + std::to_string(pct) + "%)");
        }
        sleep_ms(poll_ms);
    }
    thread_join(t);
    if (job->result != IsoResult::Ok) {
        fprintf(err, "prepare: %s\n", job->err.c_str());
        return 1;
    }
    char note[96];
    snprintf(note, sizeof note, "warriors-prepared 1\nfiles %u\nbytes %llu\n", (unsigned)job->progress.files,
             (unsigned long long)job->img.total_bytes);
    if (!write_file(path_join(dir, PREPARE_MARKER), note)) {
        fprintf(err, "prepare: cannot write %s\n", path_join(dir, PREPARE_MARKER).c_str());
        return 1;
    }
    progress_line(out, 1, "Your disc is set up");
    return 0;
}

} // namespace launcher
