// SPDX-License-Identifier: GPL-3.0-or-later
/* perf gpu's guard (perf_setting.h): the whole panel's smaller map made by
 * the decoder's VPP has not run on every unit, so the service turns the
 * choice off itself when it fails.
 *
 * Before VPP is asked for a size it has not yet made in this run, a marker
 * file is written; the first picture VPP makes at that size removes it. A
 * marker found at start means the last run stopped while trying (a crash
 * in the driver, a watchdog): gpu off. VPP refusing the size (the
 * decoder's part refusals, decoder_msdk.h) turns it off as well; its
 * pictures then come whole and the CPU worker scales them, as without gpu.
 * A size no longer asked for before its first picture (the HUD on, the
 * layer remade) only removes the marker. */
#ifndef WOC_GPU_TRIAL_H
#define WOC_GPU_TRIAL_H

#include <fcntl.h>
#include <unistd.h>

#include <string>

#include "map_rect.h"

namespace woc {

class GpuTrial {
public:
    enum Event { None, Started, Confirmed, Refused };

    explicit GpuTrial(std::string marker) : marker_(std::move(marker)) {}

    /* At start: the last run stopped while trying (the marker removed). */
    bool interrupted()
    {
        if (marker_.empty() || access(marker_.c_str(), F_OK) != 0)
            return false;
        unlink(marker_.c_str());
        return true;
    }

    /* Each pass: asked, the part perf gpu asks of the decoder (unset: none);
     * pictured, a picture of that part came; refusals, the decoder's count. */
    Event step(const OutputPart &asked, bool pictured, unsigned refusals)
    {
        const bool refused = refusals != refusals_;
        refusals_ = refusals;
        if (trying_.set() && trying_ != asked) {
            clear();
        }
        if (refused && asked.set()) {
            clear();
            return Refused;
        }
        if (trying_.set() && pictured) {
            done_ = trying_;
            clear();
            return Confirmed;
        }
        if (asked.set() && asked != done_ && !trying_.set()) {
            trying_ = asked;
            const int fd = marker_.empty() ? -1 : open(marker_.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
            if (fd >= 0) {
                (void)!write(fd, "1\n", 2);
                fsync(fd);
                close(fd);
            }
            return Started;
        }
        return None;
    }

private:
    void clear()
    {
        trying_ = OutputPart();
        if (!marker_.empty())
            unlink(marker_.c_str());
    }

    std::string marker_;
    OutputPart trying_, done_;
    unsigned refusals_ = 0;
};

}  // namespace woc

#endif
