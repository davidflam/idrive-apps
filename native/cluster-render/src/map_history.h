/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef CRS_MAP_HISTORY_H
#define CRS_MAP_HISTORY_H

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <string>

namespace crs {

// One service-wide ring of successful native writes. Record a numeric row
// at commit, never the picture, navigation text or a client identifier.
// A snapshot is assembled only at the normal stage reporting interval.
class MapHistory {
public:
    static constexpr unsigned capacity = 2048;

    void add(uint32_t layer, int64_t done_us, bool fresh, size_t bytes, unsigned tiles,
             uint64_t plan, uint64_t pack, uint64_t index, uint64_t work, uint64_t flush,
             uint64_t holds, unsigned load)
    {
        auto &row = rows_[count_ % capacity];
        const int n = std::snprintf(row.data(), row.size(),
            "%llu,%u,%lld,%u,%zu,%u,%llu,%llu,%llu,%llu,%llu,%llu,%u\n",
            (unsigned long long)count_, layer, (long long)done_us, unsigned(fresh), bytes, tiles,
            (unsigned long long)plan, (unsigned long long)pack, (unsigned long long)index,
            (unsigned long long)work, (unsigned long long)flush, (unsigned long long)holds, load);
        if (n > 0 && size_t(n) < row.size())
            ++count_;
    }

    bool changed() const { return count_ != published_; }
    void published() { published_ = count_; }
    std::string text() const
    {
        std::string result = "sequence,layer,done_us,fresh,bytes,tiles,plan_us,pack_us,index_us,"
                             "stage_us,flush_us,holds_total,pressure\n";
        const uint64_t size = std::min<uint64_t>(count_, capacity);
        result.reserve(result.size() + size * 100);
        for (uint64_t n = count_ - size; n < count_; ++n)
            result += rows_[n % capacity].data();
        return result;
    }

private:
    std::array<std::array<char, 256>, capacity> rows_;
    uint64_t count_ = 0, published_ = 0;
};

} // namespace crs
#endif
