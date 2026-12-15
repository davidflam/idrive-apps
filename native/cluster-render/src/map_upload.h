/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Robert Nisipeanu */
#ifndef CRS_MAP_UPLOAD_H
#define CRS_MAP_UPLOAD_H

#include "dirty_tiles.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace crs {

/* Split only the exact planner's writes. Hidden tiles and the noise
 * filter's decisions belong to that planner. */
void trim_map(crk::UploadPlan *plan, const uint8_t *shown, const uint8_t *frame, uint32_t w, uint32_t h);

class MapUpload {
public:
    using Bytes = std::vector<uint8_t>;
    static constexpr size_t kTable = 65536;
    static constexpr size_t kPairTable = 32768;
    static constexpr size_t kLookupBytes = kTable * sizeof(uint16_t) * 2;
    static constexpr size_t kPairBytes = 1920 * 720 / 8 + kPairTable * sizeof(uint16_t) +
                                         3 * 21120 * sizeof(uint16_t) + 43200 * sizeof(uint32_t);
    MapUpload(uint32_t w, uint32_t h, bool palette = false, bool pair_ids = false);
    ~MapUpload();
    struct IndexStats {
        uint64_t decisions = 0, indexed = 0, probes = 0, parallel = 0;
        uint64_t candidates = 0, hits = 0, probe_us = 0, serial_us = 0, parallel_us = 0;
        uint64_t direct_bytes = 0, indexed_bytes = 0;
        uint64_t paired = 0, pair_rebuilds = 0, pair_fallbacks = 0, squares = 0;
        uint64_t pair_recycled = 0;
    };
    // Two alternating banks of transient blocks, or a single persistent
    // plane patched in physical (already rolled) row order.
    crk::UploadPlan plan(const Bytes &blocks, unsigned bank, bool index);
    crk::UploadPlan patch(const Bytes &src, const std::vector<crk::PixelRect> &blocks,
                          uint32_t roll, bool index, const uint8_t *mask = nullptr, bool single_pass = false);
    uint32_t width() const { return stride_ / bpp_; }
    uint32_t bpp() const { return bpp_; }
    void commit(unsigned bank, bool ok);
    bool indexed(unsigned bank) const { return banks_[bank].indexed; }
    bool paired(unsigned bank) const { return banks_[bank].group_rows != 0; }
    float layout(unsigned bank) const { return indexed(bank) ? 1.f + banks_[bank].group_rows : 0.f; }
    void reset();
    const Bytes &pixels(unsigned bank) const { return banks_[bank].bytes; }
    const IndexStats &index_stats() const { return index_stats_; }

private:
    struct Bank {
        Bytes bytes;
        bool indexed = false;
        unsigned group_rows = 0;  // 0 individual, 1 horizontal pair, 2 square
    };
    Bank banks_[2];
    uint32_t cols_, rows_, stride_, bpp_, prefix_;
    size_t count_ = 0;
    Bytes raw_, dictionary_;
    // Logical 16-bit block IDs survive even when the texture carries
    // references to pairs of IDs. Both layouts use the same 45-row prefix.
    bool pair_ids_;
    Bytes selectors_;
    std::vector<uint16_t> pair_lookup_;
    // Reverse hash slots and reference counts make dead group entries
    // reusable without renumbering groups that remain on the panel.
    std::vector<uint16_t> pair_slots_, pair_refs_, pair_free_;
    std::vector<uint32_t> pair_changed_;
    size_t pair_count_ = 0, pair_deleted_ = 0;
    template<unsigned Rows>
    bool encode_pairs(bool reuse, const uint8_t *mask, const Bank &dst);
    struct Span { uint32_t first, end; };
    std::vector<Span> dirty_;
    std::vector<uint16_t> lookup_, lookup_tags_, old_ids_;
    std::vector<uint32_t> positions_;
    IndexStats index_stats_;
    uint64_t probe_cost_q16_[2] = {};
    uint64_t probe_hit_q16_ = 0;
    uint32_t probe_samples_[2] = {};
    uint32_t probe_trials_ = 0, probe_eligible_ = 0;
    std::thread probe_worker_;
    std::mutex probe_mu_;
    std::condition_variable probe_work_, probe_done_;
    const Bytes *probe_blocks_ = nullptr;
    std::atomic<size_t> probe_next_{0};
    size_t probe_end_ = 0, probe_prefix_ = 0;
    uint64_t probe_generation_ = 0;
    bool probe_finished_ = false, probe_stop_ = false;
    void probe_old(size_t first, size_t end, const Bytes &blocks, size_t start);
    void probe_chunks(const Bytes &blocks, size_t start, size_t end);
    bool parallel_probe(const Bytes &blocks, size_t start);
    void probe_loop();
    size_t encode(const Bytes &blocks, size_t limit, bool reuse, const uint8_t *mask = nullptr, bool single_pass = false);
    crk::UploadPlan choose(const Bytes &blocks, unsigned bank, bool index,
                           crk::UploadPlan direct, bool persistent, const uint8_t *mask = nullptr, bool single_pass = false);
};

}  // namespace crs
#endif
