// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* The GL probe (glprobe.cpp) run on the app's word ({"cmd":"glprobe"},
 * control.h): one at a time, in a process of its own (posix_spawn), so
 * whatever it does to its memory or how it ends leaves this service alone.
 * It makes itself the first the kernel kills when memory runs short
 * (oom_score_adj 1000) and runs at the lowest priority (glprobe.cpp); it is
 * killed if it has not ended in kTimeoutMs. The main loop polls it each pass (poll); it never waits. */
#ifndef WOC_GLPROBE_RUN_H
#define WOC_GLPROBE_RUN_H

#include <stdint.h>
#include <sys/types.h>

#include <string>
#include <vector>

namespace woc {

class GlProbeRun {
public:
    static const int64_t kTimeoutMs = 20000;

    struct Result {
        std::string id;
        bool ok = false;
        std::string why;
    };
    /* A run's end: done (the file read) or not, and why not. */
    struct End {
        bool done = false;
        std::string error;
        std::string ramses;
        std::string report;
        std::vector<Result> results;
    };

    ~GlProbeRun();

    /* Starts exe with out_path; false (and why) if one is running or it
     * could not start. */
    // With a diagnostic argument, capture the helper's stdout into
    // out_path instead of reading a RAMSES effect report.
    bool start(const std::string &exe, const std::string &out_path, int64_t now_ms, std::string *err,
               const char *diagnostic = nullptr, int input_fd = -1);
    bool running() const { return pid_ > 0; }
    /* tests: a shorter limit */
    void set_timeout_ms(int64_t ms) { timeout_ms_ = ms; }
    /* Once the child has ended (or was killed past its time): true, and its
     * end. */
    bool poll(int64_t now_ms, End *end);

    /* The out file's text read into an end (tests). */
    static bool parse(const std::string &text, End *end);

private:
    pid_t pid_ = -1;
    int64_t started_ms_ = 0;
    int64_t timeout_ms_ = kTimeoutMs;
    bool killed_ = false, diagnostic_ = false;
    std::string out_path_;
};

}  // namespace woc

#endif
