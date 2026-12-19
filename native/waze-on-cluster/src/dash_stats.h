// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
#ifndef WOC_DASH_STATS_H
#define WOC_DASH_STATS_H

#include <algorithm>
#include <stdint.h>

namespace woc {

/* Receive-side timing for the app's dashboard heartbeat. It is diagnostic
 * only: the map's fail-safe continues to use Server::dash_at_ directly. */
class DashStats {
public:
    static const int64_t kLogMs = 10000;

    void live(int64_t now)
    {
        if (last_live_ >= 0 && now >= last_live_)
            max_ms_ = std::max(max_ms_, now - last_live_);
        else if (last_live_ >= 0)
            max_ms_ = 0;
        last_live_ = now;
    }

    /* A refused report keeps the maximum for the next accepted one. */
    bool report(int64_t now, int64_t *max_ms)
    {
        if (last_report_ >= 0 && (now < last_report_ || now - last_report_ < kLogMs))
            return false;
        *max_ms = max_ms_;
        max_ms_ = 0;
        last_report_ = now;
        return true;
    }

    /* live 0 or a disconnected owner begins a new interval window. The log
     * rate limit spans sessions, so reconnect loops cannot flood the log. */
    void reset()
    {
        last_live_ = -1;
        max_ms_ = 0;
    }

private:
    int64_t last_live_ = -1;
    int64_t max_ms_ = 0;
    int64_t last_report_ = -1;
};

}  // namespace woc

#endif
