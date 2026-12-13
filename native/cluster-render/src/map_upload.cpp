/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Robert Nisipeanu */
#include "map_upload.h"

#include <algorithm>
#include <cstring>

namespace crs {
using crk::PixelRect;
using crk::UploadPlan;

namespace {

size_t area(const PixelRect &r) { return (size_t)r.w * r.h; }

/* Find just the unequal bytes. Once both horizontal edges are reached,
 * only the bottom still needs finding. */
PixelRect bounds(const uint8_t *a, const uint8_t *b, uint32_t w, PixelRect r)
{
    uint32_t left = r.x + r.w, right = r.x, top = r.y + r.h, bottom = r.y;
    for (uint32_t y = r.y; y < r.y + r.h; ++y) {
        const size_t i = (size_t)y * w;
        if (!std::memcmp(a + i + r.x, b + i + r.x, r.w))
            continue;
        top = std::min(top, y);
        bottom = y + 1;
        uint32_t x = r.x, end = x + r.w;
        while (x < left && a[i + x] == b[i + x])
            ++x;
        left = x;
        while (end > right && a[i + end - 1] == b[i + end - 1])
            --end;
        right = end;
    }
    if (top >= bottom)
        return {};
    // R8 rows must also work with the default four-byte GL unpack alignment.
    left &= ~3u;
    right = (right + 3u) & ~3u;
    return {left, top, right - left, bottom - top};
}

constexpr size_t kRectCost = 64;   // estimated per-write overhead, only for comparing plans
constexpr size_t kMaxWrites = 64;

void split(const uint8_t *a, const uint8_t *b, uint32_t w, uint32_t h, PixelRect r, UploadPlan *out)
{
    const size_t first = out->rects.size();
    size_t bytes = 0;
    for (uint32_t y = r.y; y < r.y + r.h;) {
        const uint32_t tile = y < h ? 32 : 16;
        uint32_t end = std::min(r.y + r.h, y + tile - y % tile);
        if (y < h)
            end = std::min(end, h);
        for (uint32_t x = r.x; x < r.x + r.w;) {
            uint32_t next = std::min(r.x + r.w, x + tile - x % tile);
            if (y >= h && x < w / 2)
                next = std::min(next, w / 2);
            PixelRect q = bounds(a, b, w, {x, y, next - x, end - y});
            if (q.w) {
                out->rects.push_back(q);
                bytes += area(q);
            }
            x = next;
        }
        y = end;
    }
    if (bytes + (out->rects.size() - first) * kRectCost >= area(r) + kRectCost) {
        out->rects.resize(first);
        out->rects.push_back(r);
        bytes = area(r);
    }
    out->bytes += bytes;
}

}  // namespace

void trim_map(UploadPlan *plan, const uint8_t *shown, const uint8_t *frame, uint32_t w, uint32_t h)
{
    if (plan->whole)
        return;
    UploadPlan small;
    plan->bytes = 0;
    for (PixelRect &r : plan->rects) {
        r = bounds(shown, frame, w, r);
        if (!r.w)
            continue;
        plan->bytes += area(r);
        if (small.rects.size() > kMaxWrites)
            continue;
        if (area(r) <= 128 * 128 && w % 8 == 0)
            split(shown, frame, w, h, r, &small);
        else {
            small.rects.push_back(r);
            small.bytes += area(r);
        }
    }
    if (small.rects.size() > kMaxWrites) {
        plan->rects.erase(std::remove_if(plan->rects.begin(), plan->rects.end(),
                                         [](PixelRect r) { return !r.w; }), plan->rects.end());
    } else {
        plan->rects.swap(small.rects);
        plan->bytes = small.bytes;
    }
}

MapUpload::MapUpload(uint32_t w, uint32_t h, bool palette)
    : cols_(w / 4), rows_(h / 4), stride_(cols_ * (palette ? 3 : 8)), bpp_(palette ? 1 : 4),
      prefix_(palette ? 4 * ((rows_ + 5) / 6) : (rows_ + 3) / 4)
{
}

// The prefix has one 16-bit id per 4x4 tile. In R8, six ids fit
// in a 3x4 tile (three columns of two byte pairs); each dictionary
// entry has the same physical layout as the original tile. Keep ids
// stable across sparse updates to avoid renumbering a scrolling map.
size_t MapUpload::encode(const Bytes &blocks, size_t limit, bool reuse)
{
    const bool palette = bpp_ == 1;
    const size_t start = (size_t)prefix_ * stride_;
    const size_t row = palette ? 4 * stride_ : stride_;
    if (limit < start + row)
        return 0;
    dictionary_.resize(blocks.size());
    if (!reuse) {
        count_ = 0;
        lookup_.assign(kTable, 0);
        std::fill_n(dictionary_.begin(), start, 0);
    }
    const size_t capacity = (limit - start) / row * cols_;
    for (uint32_t y = 0; y < rows_; ++y) {
        const Span span = reuse ? dirty_[y] : Span{0, cols_};
        for (uint32_t x = span.first; x < span.end; ++x) {
            const size_t i = (size_t)y * cols_ + x;
            const uint8_t *src = blocks.data() + (palette ? y * row + 3 * x : i * 8);
            uint64_t key = 0;
            if (palette) {
                for (unsigned k = 0; k < 4; ++k) {
                    const uint8_t *p = src + k * stride_;
                    key = key * 16777619u ^ (p[0] | p[1] << 8 | p[2] << 16);
                }
            } else {
                std::memcpy(&key, src, 8);
            }
            uint16_t pos = (uint16_t)(((key ^ (key >> 31)) * 11400714819323198485ull) >> 48);
            unsigned id;
            for (unsigned probes = 0;; ++probes, ++pos) {
                if (probes == 32)
                    return 0;
                const bool add = !lookup_[pos];
                if (add && (count_ >= capacity || count_ >= 65535))
                    return 0;
                id = add ? count_ : lookup_[pos] - 1;
                uint8_t *dst = dictionary_.data() + start +
                               (palette ? id / cols_ * row + id % cols_ * 3 : id * 8);
                bool same = true;
                for (unsigned k = 0; k < (palette ? 4u : 1u); ++k) {
                    const size_t off = k * stride_;
                    if (add)
                        std::memcpy(dst + off, src + off, palette ? 3 : 8);
                    else if (std::memcmp(dst + off, src + off, palette ? 3 : 8)) {
                        same = false;
                        break;
                    }
                }
                if (add)
                    lookup_[pos] = (uint16_t)++count_;
                if (same)
                    break;
            }
            const size_t at = palette ? (y / 6 * 4 + y % 6 / 3 * 2) * stride_ + x * 3 + y % 3 : i * 2;
            dictionary_[at] = (uint8_t)id;
            dictionary_[at + (palette ? stride_ : 1)] = (uint8_t)(id >> 8);
        }
    }
    return start + (count_ + cols_ - 1) / cols_ * row;
}

static size_t cost(const UploadPlan &p) { return p.bytes + kRectCost * p.rects.size(); }

static UploadPlan changes(const MapUpload::Bytes &before, const MapUpload::Bytes &after,
                          size_t bytes, uint32_t stride, uint32_t bpp)
{
    const uint32_t rows = (uint32_t)(bytes / stride);
    const uint32_t width = stride / bpp;
    if (!before.empty()) {
        // Newly appended dictionary rows need writing, but the previous
        // rows can still be compared. Do not resend the whole index.
        const uint32_t common = std::min(rows, (uint32_t)(before.size() / stride));
        for (unsigned tile : {4u, 8u, 16u, 32u}) {
            auto delta = crk::plan_upload(before.data(), after.data(), width, common, bpp,
                                          tile * (bpp == 1 ? 4 : 2), tile);
            if (common < rows) {
                delta.rects.push_back({0, common, width, rows - common});
                delta.bytes += (rows - common) * stride;
                delta.whole = false;
            }
            if (delta.rects.size() > kMaxWrites)
                continue;
            if (cost(delta) < bytes)
                return delta;
            break;
        }
    }
    UploadPlan p;
    p.bytes = bytes;
    p.rects.push_back({0, 0, width, rows});
    return p;
}

UploadPlan MapUpload::choose(const Bytes &blocks, unsigned bank, bool index,
                             UploadPlan direct, bool persistent)
{
    Bank &dst = banks_[bank];
    const size_t total = blocks.size();
    const size_t max = total - total / 16;
    const size_t limit = dst.indexed ? max : std::min(max, cost(direct) - cost(direct) / 16);
    const bool reuse = persistent && dst.indexed;
    size_t n = index ? encode(blocks, limit, reuse) : 0;
    if (!n && reuse)
        n = encode(blocks, max, false);
    if (n) {
        // Direct foveated planes leave unused columns uninitialised
        // on the GPU. Never rely on those bytes when switching layouts.
        auto delta = persistent && !dst.indexed ? changes({}, dictionary_, n, stride_, bpp_)
                                                : changes(dst.bytes, dictionary_, n, stride_, bpp_);
        if (cost(delta) < cost(direct)) {
            dst.indexed = true;
            dst.bytes.assign(dictionary_.begin(), dictionary_.begin() + n);
            return delta;
        }
    }
    dst.indexed = false;
    dst.bytes = blocks;
    return direct;
}

UploadPlan MapUpload::plan(const Bytes &blocks, unsigned bank, bool index)
{
    return choose(blocks, bank, index, changes(banks_[bank].bytes, blocks, blocks.size(), stride_, bpp_), false);
}

UploadPlan MapUpload::patch(const Bytes &src, const std::vector<PixelRect> &blocks, uint32_t roll, bool index)
{
    const uint32_t lines = bpp_ == 1 ? 4 : 1;
    const uint32_t unit = bpp_ == 1 ? 3 : 8;
    const uint32_t height = rows_ * lines;
    raw_.resize((size_t)stride_ * height);
    dirty_.assign(rows_, Span{cols_, 0});
    UploadPlan direct;
    for (const auto &b : blocks) {
        const uint32_t y = (b.y * lines + roll) % height, n = b.h * lines;
        const uint32_t first = std::min(n, height - y);
        const uint32_t x = b.x * unit, w = b.w * unit;
        // A rolled rectangle can touch the tail of one dictionary
        // tile and the head of another, including across the wrap.
        for (uint32_t j = 0; j < n; ++j) {
            Span &s = dirty_[((y + j) % height) / lines];
            s.first = std::min(s.first, b.x);
            s.end = std::max(s.end, b.x + b.w);
            std::memcpy(raw_.data() + ((y + j) % height) * stride_ + x,
                        src.data() + (b.y * lines + j) * stride_ + x, w);
        }
        direct.bytes += (size_t)n * w;
        direct.rects.push_back({x / bpp_, y, w / bpp_, first});
        if (first < n)
            direct.rects.push_back({x / bpp_, 0, w / bpp_, n - first});
    }
    Bank &dst = banks_[0];
    if (dst.indexed || dst.bytes.empty() || direct.bytes > raw_.size() / 8) {
        auto delta = changes(dst.bytes, raw_, raw_.size(), stride_, bpp_);
        if (dst.indexed || (!dst.bytes.empty() && cost(delta) < cost(direct)))
            direct = std::move(delta);
    }
    // A small direct update cannot repay a new index. Copy only its runs.
    if (!dst.indexed && !dst.bytes.empty() && cost(direct) <= (size_t)prefix_ * stride_) {
        crk::copy_rects(dst.bytes.data(), raw_.data(), width(), bpp_, direct.rects);
        return direct;
    }
    return choose(raw_, 0, index, std::move(direct), true);
}

void MapUpload::commit(unsigned bank, bool ok)
{
    if (!ok) {
        banks_[bank].bytes.clear();
        banks_[bank].indexed = false;
    }
}

void MapUpload::reset()
{
    raw_.clear();
    for (Bank &b : banks_) {
        b.bytes.clear();
        b.indexed = false;
    }
}
}  // namespace crs
