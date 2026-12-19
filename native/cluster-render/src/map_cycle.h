/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef CRS_MAP_CYCLE_H
#define CRS_MAP_CYCLE_H

#include <algorithm>
#include <cstdint>
#include "helper_timing.h"

namespace crs {

// Only completed fresh-to-fresh intervals enter a log window. The first
// five components partition wall time. CPU, runnable delay and joins
// overlap them and must never be added to the wall-time estimate.
struct CycleTotals {
    uint64_t fresh = 0, total = 0, image = 0, timer = 0, ready = 0, work = 0, diag = 0;
    uint64_t cpu = 0, queue = 0, sync = 0, gaps = 0;
};

class MapCycle {
public:
    void offer(int64_t us) { if (offered_ < 0) offered_ = us; }
    void consumed() { offered_ = -1; }

    void reset(CycleTotals &out)
    {
        if (start_ >= 0)
            ++out.gaps;
        start_ = offered_ = -1;
        partial_ = {};
    }

    void commit(CycleTotals &out, bool fresh, int64_t stage, int64_t done,
                int64_t next_due, uint64_t diagnostic, uint64_t joins)
    {
        if (start_ >= 0 && (stage < last_ || done - start_ > 1000000))
            reset(out);
        if (start_ >= 0) {
            // A superseding offer does not restart image wait. A detail
            // write can use a previous image, so only its timer gates it.
            const int64_t image = fresh && offered_ >= 0 ?
                std::min(stage, std::max(last_, offered_)) : last_;
            const int64_t timer = std::min(stage, std::max(image, due_));
            partial_.image += image - last_;
            partial_.timer += timer - image;
            partial_.ready += stage - timer;
            const uint64_t diag = std::min<uint64_t>(diagnostic, done - stage);
            partial_.work += done - stage - diag;
            partial_.diag += diag;
        }
        last_ = done;
        due_ = next_due;
        if (!fresh)
            return;
        consumed();
        crk::HelperTiming end;
        end.sample();
        if (start_ >= 0) {
            ++out.fresh;
            out.total += done - start_;
            out.image += partial_.image;
            out.timer += partial_.timer;
            out.ready += partial_.ready;
            out.work += partial_.work;
            out.diag += partial_.diag;
            uint64_t cpu, queue;
            thread_.delta_to(end, cpu, queue);
            out.cpu += cpu;
            out.queue += queue;
            out.sync += joins - joins_;
        }
        thread_ = end;
        joins_ = joins;
        start_ = done;
        partial_ = {};
    }

private:
    CycleTotals partial_;
    crk::HelperTiming thread_;
    int64_t start_ = -1, last_ = 0, due_ = 0, offered_ = -1;
    uint64_t joins_ = 0;
};

} // namespace crs
#endif
