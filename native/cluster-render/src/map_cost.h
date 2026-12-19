/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef CRS_MAP_COST_H
#define CRS_MAP_COST_H

#include <algorithm>
#include <cstdint>
#include <cstddef>

namespace crs {

inline bool valid_cache_mib(long mib)
{
    return mib == 0 || mib == 1 || mib == 4 || mib == 16 || mib == 32 || mib == 64 || mib == 128;
}

// Keep a GiB in reserve, plus 128 MiB hysteresis before admitting a new
// cache. No estimate means no admission. The normal pixel quota is intact.
inline bool cache_room(unsigned available_mib, unsigned requested_mib)
{
    return available_mib >= 1024 + (requested_mib ? 128 + requested_mib : 0);
}

// Model successful native writes as a planning cost plus a variable cost
// per dirty tile. Wall time includes scheduling delay. Never add it again.
class MapCost {
public:
    void observe(uint64_t plan_us, uint64_t render_us, unsigned tiles)
    {
        if (tiles < 32 || !render_us)
            return; // tiny refinements have a disproportionate fixed cost
        fixed_ = mean(fixed_, std::min<uint64_t>(plan_us, 100000));
        unit_ = mean(unit_, std::min<uint64_t>(render_us, 250000) * 256 / tiles);
    }

    // Zero means legacy scheduling. A target of one leaves every mandatory
    // tile eligible even when planning alone exhausted the time budget.
    unsigned tiles(unsigned fps) const
    {
        if (!fps || !unit_)
            return 0;
        const uint64_t target = 600000 / fps;
        if (target <= fixed_)
            return 1;
        return std::max<uint64_t>(1, (target - fixed_) * 256 / unit_);
    }

private:
    static uint64_t mean(uint64_t old, uint64_t sample)
    {
        return old ? (old * 3 + sample + 2) / 4 : sample;
    }
    uint64_t fixed_ = 0, unit_ = 0;
};

// Proportional prices for the two resources. Both are dimensionless so
// changing the cadence or negotiated ceiling changes the operating point.
// Retain at most three frames of credit or debt. Ignore cold starts and
// unsuccessful writes, which cannot supply a useful marginal cost.
struct RateDistortion {
    int balance = 0;
    unsigned rate = 0, time = 0;

    void observe(size_t bytes, uint64_t micros, unsigned fps, uint64_t bytes_per_second)
    {
        if (!fps)
            return;
        const uint64_t budget = bytes_per_second * 9 / (10ull * fps);
        if (budget) {
            int price = int(std::min<uint64_t>(400, bytes * 100 / budget));
            balance = std::max(-300, std::min(300, balance + price - 100));
            rate = rate ? (3 * rate + price + 2) / 4 : price;
        } else {
            rate = 0;
            balance = 0;
        }
        const unsigned compute = std::min<uint64_t>(400, micros * fps / 10000);
        time = (3 * time + compute + 2) / 4;
    }

    // The price of detail rises before the link has exhausted its credit.
    // Time pressure may justify more reuse even on a lightly loaded link.
    bool tight() const { return balance > 0 || rate >= 94 || time >= 100; }
};

} // namespace crs
#endif
