/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Robert Nisipeanu */
#ifndef CRS_MAP_UPLOAD_H
#define CRS_MAP_UPLOAD_H

#include "dirty_tiles.h"

namespace crs {

/* Split only the exact planner's writes. Hidden tiles and the noise
 * filter's decisions belong to that planner. */
void trim_map(crk::UploadPlan *plan, const uint8_t *shown, const uint8_t *frame, uint32_t w, uint32_t h);

class MapUpload {
public:
    using Bytes = std::vector<uint8_t>;
    static constexpr size_t kTable = 65536;
    MapUpload(uint32_t w, uint32_t h, bool palette = false);
    // Two alternating banks of transient blocks, or a single persistent
    // plane patched in physical (already rolled) row order.
    crk::UploadPlan plan(const Bytes &blocks, unsigned bank, bool index);
    crk::UploadPlan patch(const Bytes &src, const std::vector<crk::PixelRect> &blocks,
                          uint32_t roll, bool index, const uint8_t *mask = nullptr);
    uint32_t width() const { return stride_ / bpp_; }
    uint32_t bpp() const { return bpp_; }
    void commit(unsigned bank, bool ok);
    bool indexed(unsigned bank) const { return banks_[bank].indexed; }
    void reset();
    const Bytes &pixels(unsigned bank) const { return banks_[bank].bytes; }

private:
    struct Bank {
        Bytes bytes;
        bool indexed = false;
    };
    Bank banks_[2];
    uint32_t cols_, rows_, stride_, bpp_, prefix_;
    size_t count_ = 0;
    Bytes raw_, dictionary_;
    struct Span { uint32_t first, end; };
    std::vector<Span> dirty_;
    std::vector<uint16_t> lookup_, old_ids_;
    std::vector<uint32_t> positions_;
    size_t encode(const Bytes &blocks, size_t limit, bool reuse, const uint8_t *mask = nullptr);
    crk::UploadPlan choose(const Bytes &blocks, unsigned bank, bool index,
                           crk::UploadPlan direct, bool persistent, const uint8_t *mask = nullptr);
};

}  // namespace crs
#endif
