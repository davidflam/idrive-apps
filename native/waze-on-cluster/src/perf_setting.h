// SPDX-License-Identifier: GPL-3.0-or-later
/* The app's map performance techniques (its page "Desempenho do mapa"):
 * adaptive, stats and gpu are flags. A failed GPU trial turns gpu off
 * and saves gpu_failed = 1. The service ignores old palette keys.
 * The scale sets the map's size on the whole
 * panel: 100 (as sent), 110, 125, 150, 175 or 200 hundredths smaller ("scale =
 * 150"; another value is refused, or read as 100). Fixed fps is 20, 24, 25 or 30 (default 30).
 * Profile 0/1/2 selects
 * quality/balanced/performance, default 1. Saved in the state file, written
 * whole and renamed into place, one "key = 0|1" line each; one that cannot
 * be written leaves the choice in effect until the service stops, with a
 * warning; one that does not read, or a line of another value, counts as
 * off. */
#ifndef WOC_PERF_SETTING_H
#define WOC_PERF_SETTING_H

#include <map>
#include <string>

#include "map_feed.h"

namespace woc {

class PerfSetting {
public:
    explicit PerfSetting(const std::string &state_path);
    const FeedConfig::Perf &perf() const { return perf_; }
    /* The app's message: true when it changed anything; *bad: it held a
     * flag other than 0 or 1 or an unsupported profile, scale or fixed
     * frame rate (that key left as it was). */
    bool set(const std::map<std::string, std::string> &msg, bool *bad);
    /* gpu turned off by the service: VPP refused the map's size, or the
     * service stopped while trying it (main.cpp); saved as gpu_failed = 1
     * until the app asks for gpu again. */
    void gpu_failed();
    bool gpu_has_failed() const { return gpu_failed_; }

private:
    void save();

    std::string path_;
    FeedConfig::Perf perf_;
    bool gpu_failed_ = false;
};

}  // namespace woc

#endif
