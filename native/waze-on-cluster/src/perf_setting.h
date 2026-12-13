// SPDX-License-Identifier: GPL-3.0-or-later
/* The app's map performance techniques (its page "Desempenho do mapa"):
 * scroll, smooth, fovea, blocks, adaptive and stats, each 0 or 1, off until the app turns
 * them on ({"cmd":"perf","scroll":"1",...} on the control socket; any of
 * them, the others as they were), and scale, the map's size on the whole
 * panel: 100 (as sent), 125, 150 or 200 hundredths smaller ("scale =
 * 150"; another value is refused, or read as 100). Profile 0/1/2 selects
 * quality/balanced/performance, default 1. Saved in the state file, written
 * whole and renamed into place, one "key = 0|1" line each; one that cannot
 * be written leaves the choice in effect until the service stops, with a
 * warning; one that does not read, or a line of another value, counts as
 * off. They act on the cluster's map drawn from the palette (FeedConfig::
 * perf). */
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
     * flag other than 0 or 1, a profile outside 0..2 or a scale not 100, 125, 150 or
     * 200 (that key left as it was). */
    bool set(const std::map<std::string, std::string> &msg, bool *bad);

private:
    std::string path_;
    FeedConfig::Perf perf_;
};

}  // namespace woc

#endif
