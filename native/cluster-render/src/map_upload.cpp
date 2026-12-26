/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Robert Nisipeanu */
#include "map_upload.h"

#include "helper_timing.h"
#include "thread_name.h"

#include <algorithm>
#include <array>
#include <chrono>
#if defined(__SSE2__)
#include <emmintrin.h>
#endif
#include <cstring>
#include <system_error>
#include <thread>

namespace crs {
using crk::PixelRect;
using crk::UploadPlan;

namespace {

size_t area(const PixelRect &r) { return (size_t)r.w * r.h; }

// Keep the original 16-bit bucket and triangular probe order. The next
// 16 bits are a tag only. A hit still requires an exact key comparison.
uint32_t block_hash(uint64_t word)
{
    return uint32_t(((word ^ (word >> 31)) * 11400714819323198485ull) >> 32);
}

unsigned pair_hash(uint64_t word)
{
    return unsigned(((word ^ (word >> 31)) * 11400714819323198485ull) >> 49);
}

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

MapUpload::MapUpload(uint32_t w, uint32_t h, bool palette, bool pair_ids, bool rebuild_squares)
    : cols_(w / 4), rows_(h / 4), stride_(cols_ * (palette ? 3 : 8)), bpp_(palette ? 1 : 4),
      prefix_(palette ? 4 * ((rows_ + 5) / 6) : (rows_ + 3) / 4),
      pair_ids_(pair_ids && !palette && w == 1920 && h == 720),
      rebuild_squares_(rebuild_squares && pair_ids_)
{
}

MapUpload::~MapUpload()
{
    {
        std::lock_guard<std::mutex> lock(probe_mu_);
        probe_stop_ = true;
    }
    probe_work_.notify_one();
    if (probe_worker_.joinable())
        probe_worker_.join();
}

void MapUpload::probe_old(size_t first, size_t end, const Bytes &blocks, size_t start)
{
    // Triangular probe offsets spread collisions over the power-of-two
    // table. Keep this sequence identical to the insertion loop in encode.
    constexpr uint16_t kMiss = 0xffff;
    for (size_t n = first; n < end; ++n) {
        const size_t i = positions_[n];
        old_ids_[i] = kMiss;
        uint64_t key;
        std::memcpy(&key, blocks.data() + i * 8, 8);
        const uint32_t hash = block_hash(key);
        const uint16_t tag = uint16_t(hash);
        uint16_t pos = uint16_t(hash >> 16);
        for (unsigned probes = 0; probes < 32 && lookup_[pos]; ++probes, pos += probes) {
            const unsigned id = uint16_t(lookup_[pos]) - 1;
            if ((lookup_[pos] >> 16) == tag &&
                !std::memcmp(dictionary_.data() + start + id * 8, &key, 8)) {
                old_ids_[i] = (uint16_t)id;
                break;
            }
        }
    }
}

void MapUpload::probe_chunks(const Bytes &blocks, size_t start, size_t end)
{
    constexpr size_t chunk = 512;
    for (;;) {
        const size_t first = probe_next_.fetch_add(chunk, std::memory_order_relaxed);
        if (first >= end)
            return;
        probe_old(first, std::min(first + chunk, end), blocks, start);
    }
}

void MapUpload::probe_loop()
{
    crk::name_thread("map-index");
    std::unique_lock<std::mutex> lock(probe_mu_);
    for (;;) {
        probe_work_.wait(lock, [&] { return probe_stop_ || worker_task_ != WorkerTask::Idle; });
        if (probe_stop_)
            return;
        const WorkerTask task = worker_task_;
        worker_task_ = WorkerTask::Running;
        const Bytes *blocks = probe_blocks_;
        const size_t end = probe_end_, start = probe_prefix_;
        lock.unlock();
        crk::HelperTiming timing;
        // Pair-key adaptation needs the helper's CPU/runqueue split even
        // when verbose counters are disabled. This cost is part of the
        // measured parallel alternative rather than hidden from it.
        const bool measured = task == WorkerTask::PairWords;
        if (measured)
            timing.sample();
        size_t groups = 0;
        if (task == WorkerTask::Probe) {
            // Reserve one chunk for the helper. The caller and the persistent
            // worker then take remaining chunks dynamically so collision-heavy
            // regions cannot leave one side waiting on a fixed half.
            const size_t first_end = std::min<size_t>(512, end);
            probe_old(0, first_end, *blocks, start);
            probe_chunks(*blocks, start, end);
        } else {
            groups = prepare_pair_chunks();
        }
        uint64_t cpu_us = 0, wait_us = 0;
        if (measured)
            timing.elapsed(cpu_us, wait_us);
        lock.lock();
        worker_groups_ = groups;
        worker_cpu_us_ = cpu_us;
        worker_wait_us_ = wait_us;
        worker_task_ = WorkerTask::Idle;
        probe_done_.notify_one();
    }
}

bool MapUpload::start_worker()
{
    if (!probe_worker_.joinable()) {
        try {
            probe_worker_ = std::thread([this] { probe_loop(); });
        } catch (const std::system_error &) {
            return false;
        }
    }
    return true;
}

bool MapUpload::parallel_probe(const Bytes &blocks, size_t start)
{
    if (!start_worker())
        return false;
    {
        std::lock_guard<std::mutex> lock(probe_mu_);
        probe_blocks_ = &blocks;
        probe_end_ = positions_.size();
        probe_prefix_ = start;
        worker_task_ = WorkerTask::Probe;
        probe_next_.store(std::min<size_t>(512, probe_end_), std::memory_order_relaxed);
    }
    probe_work_.notify_one();
    probe_chunks(blocks, start, positions_.size());
    std::unique_lock<std::mutex> lock(probe_mu_);
    probe_done_.wait(lock, [&] { return worker_task_ == WorkerTask::Idle; });
    return true;
}

uint64_t MapUpload::pair_word(size_t group, unsigned rows) const
{
    const size_t j = rows == 2 ? (group / 240) * 960 + (group % 240) * 2 : 2 * group;
    uint64_t word = 0;
    std::memcpy(&word, selectors_.data() + 2 * j, 4);
    if (rows == 2)
        std::memcpy(reinterpret_cast<uint8_t *>(&word) + 4, selectors_.data() + 2 * j + 960, 4);
    return word;
}

size_t MapUpload::prepare_pair_chunks()
{
    constexpr size_t chunk = 256;
    size_t prepared = 0;
    for (;;) {
        const size_t first = pair_next_.fetch_add(chunk, std::memory_order_relaxed);
        if (first >= pair_end_)
            return prepared;
        const size_t end = std::min(first + chunk, pair_end_);
        for (size_t n = first; n < end; ++n) {
            const uint64_t word = pair_word(pair_changed_[n], pair_rows_);
            pair_words_[n] = word;
            pair_hashes_[n] = (uint16_t)pair_hash(word);
        }
        prepared += end - first;
    }
}

bool MapUpload::prepare_pair_words(unsigned rows, bool parallel)
{
    pair_words_.resize(pair_changed_.size());
    pair_hashes_.resize(pair_changed_.size());
    if (!parallel || !start_worker()) {
        for (size_t n = 0; n < pair_changed_.size(); ++n) {
            const uint64_t word = pair_word(pair_changed_[n], rows);
            pair_words_[n] = word;
            pair_hashes_[n] = (uint16_t)pair_hash(word);
        }
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(probe_mu_);
        pair_rows_ = rows;
        pair_end_ = pair_changed_.size();
        pair_next_.store(0, std::memory_order_relaxed);
        worker_groups_ = worker_cpu_us_ = worker_wait_us_ = 0;
        worker_task_ = WorkerTask::PairWords;
    }
    probe_work_.notify_one();
    const size_t caller = prepare_pair_chunks();
    const auto join = pair_measure_ ? std::chrono::steady_clock::now()
                                    : std::chrono::steady_clock::time_point{};
    std::unique_lock<std::mutex> lock(probe_mu_);
    // A late worker must never hold up the last batch or touch the next job.
    if (worker_task_ == WorkerTask::PairWords)
        worker_task_ = WorkerTask::Idle;
    else if (worker_task_ == WorkerTask::Running)
        probe_done_.wait(lock, [&] { return worker_task_ == WorkerTask::Idle; });
    if (pair_measure_) {
        ++index_stats_.pair_prepare_parallel;
        index_stats_.pair_prepare_caller_groups += caller;
        index_stats_.pair_prepare_helper_groups += worker_groups_;
        index_stats_.pair_prepare_helper_cpu_us += worker_cpu_us_;
        index_stats_.pair_prepare_helper_wait_us += worker_wait_us_;
        index_stats_.pair_prepare_join_us += (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - join).count();
    }
    return true;
}

// The prefix has one 16-bit id per 4x4 tile. In R8, six ids fit
// in a 3x4 tile (three columns of two byte pairs); each dictionary
// entry has the same physical layout as the original tile. Keep ids
// stable across sparse updates to avoid renumbering a scrolling map.
size_t MapUpload::encode(const Bytes &blocks, size_t limit, bool reuse, const uint8_t *mask,
                         bool single_pass)
{
    const bool palette = bpp_ == 1;
    const size_t start = (size_t)prefix_ * stride_;
    const size_t row = palette ? 4 * stride_ : stride_;
    if (limit < start + row)
        return 0;
    dictionary_.resize(blocks.size());
    if (pair_ids_)
        selectors_.resize(start);
    uint8_t *ids = pair_ids_ ? selectors_.data() : dictionary_.data();
    if (!reuse) {
        count_ = 0;
        lookup_.assign(CR_MAP_INDEX_TRIAL && rebuild_squares_ ? 2 * kTable : kTable, 0);
        std::fill_n(ids, start, 0);
    }
    const size_t capacity = (limit - start) / row * cols_;
#if CR_MAP_INDEX_TRIAL
    if (rebuild_squares_) {
        // Only the 1920x720 RGBA block bank has this layout. Visit marked
        // keys directly, retaining first-occurrence order and 16-bit IDs.
        constexpr unsigned table = 2 * kTable;
        static_assert(kTable == (1u << 16), "dense bucket and tag widths");
        static_assert(480 * (180 - 45) < 65535, "reserve ID zero for empty buckets");
        auto *lut = lookup_.data();
        auto *dict = dictionary_.data() + start;
        size_t used = count_;
        auto index = [&](unsigned i) __attribute__((always_inline)) {
            uint64_t key;
            std::memcpy(&key, blocks.data() + 8*i, 8);
            const auto hash = block_hash(key);
            unsigned pos = hash >> 15;
            unsigned id;
            for (unsigned probes = 0;; ++probes) {
                const auto entry = lut[pos];
                if (!entry) {
                    if (used >= capacity)
                        return false;
                    id = used++;
                    lut[pos] = (hash << 16) | (id+1);
                    std::memcpy(dict + 8*id, &key, 8);
                    break;
                }
                id = uint16_t(entry)-1;
                if ((entry >> 16) == uint16_t(hash) && !std::memcmp(dict + 8*id, &key, 8))
                    break;
                if (probes >= 31)
                    return false;
                pos = (pos+probes+1) & (table-1);
            }
            ids[2*i] = uint8_t(id);
            ids[2*i+1] = uint8_t(id >> 8);
            return true;
        };
        constexpr unsigned total = 480 * 180;
#if defined(__SSE2__)
        if (mask) {
            for (unsigned i = 0; i < total; i += 16) {
                const auto vec = _mm_loadu_si128(reinterpret_cast<const __m128i *>(mask + i));
                unsigned hits = 0xffffu ^ _mm_movemask_epi8(_mm_cmpeq_epi8(vec, _mm_setzero_si128()));
                while (hits) {
                    if (!index(i + __builtin_ctz(hits)))
                        return 0;
                    hits &= hits-1;
                }
            }
        } else
#endif
        {
            for (unsigned i = 0; i < total; ++i)
                if ((!mask || mask[i]) && !index(i))
                    return 0;
        }
        count_ = used;
        return start + (used+cols_-1)/cols_*row;
    }
#endif
    // Entries already present in a persistent dictionary are immutable.
    // Resolve dense old-entry lookups in parallel, then add genuine misses
    // below in row-major order so stable IDs and encoded bytes stay exact.
    constexpr uint16_t kMiss = 0xffff;
    bool probed = false;
    // Masked patches bypass dirty_ entirely. Scan the current mask, never
    // the spans of a previous unmasked patch. Skip near-full tables.
    // Under CPU contention the encoder below already probes the same
    // keys. Skip the position list, worker wake-up and second pass.
    if (!single_pass && reuse && mask && !palette && count_ + 4096 < capacity) {
        positions_.clear();
        uint32_t i = 0;
#if defined(__SSE2__)
        for (; i + 16 <= rows_ * cols_; i += 16) {
            const auto v = _mm_loadu_si128(reinterpret_cast<const __m128i *>(mask + i));
            unsigned bits = 0xffffu ^ _mm_movemask_epi8(_mm_cmpeq_epi8(v, _mm_setzero_si128()));
            while (bits) {
                positions_.push_back(i + __builtin_ctz(bits));
                bits &= bits - 1;
            }
        }
#endif
        for (; i < rows_ * cols_; ++i)
            if (mask[i])
                positions_.push_back(i);
        // A low-hit prepass only duplicates work. Re-evaluate it once every
        // 32 eligible calls so a later, more repetitive map can turn it on.
        const bool retry = positions_.size() >= 4096 && !(probe_eligible_++ & 31);
        const bool useful = probe_trials_ < 4 || probe_hit_q16_ >= (1u << 14);
        if (positions_.size() >= 4096 && (useful || retry)) {
            // Each selected entry is overwritten below, including misses.
            // Keep the scratch array allocated without clearing the full map.
            old_ids_.resize((size_t)rows_ * cols_);
            probed = true;
            const uint32_t trial = probe_trials_++;
            bool parallel;
            if (probe_samples_[0] < 2 || probe_samples_[1] < 2)
                parallel = trial & 1;
            else {
                const bool faster = probe_cost_q16_[1] * 100 < probe_cost_q16_[0] * 95;
                parallel = (trial & 31) ? faster : !faster;
            }
            const auto before = std::chrono::steady_clock::now();
            if (!parallel || !parallel_probe(blocks, start)) {
                parallel = false;
                probe_old(0, positions_.size(), blocks, start);
            }
            const uint64_t elapsed = (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - before).count();
            const uint64_t cost_q16 = (elapsed << 16) / positions_.size();
            probe_cost_q16_[parallel] = probe_samples_[parallel]
                ? (probe_cost_q16_[parallel] * 7 + cost_q16) / 8 : cost_q16;
            ++probe_samples_[parallel];
            ++index_stats_.probes;
            index_stats_.parallel += parallel;
            index_stats_.probe_us += elapsed;
            (parallel ? index_stats_.parallel_us : index_stats_.serial_us) += elapsed;
            index_stats_.candidates += positions_.size();
            uint64_t hits = 0;
            for (uint32_t i : positions_)
                hits += old_ids_[i] != kMiss;
            index_stats_.hits += hits;
            const uint64_t hit_q16 = (hits << 16) / positions_.size();
            probe_hit_q16_ = trial ? (probe_hit_q16_ * 7 + hit_q16) / 8 : hit_q16;
        }
    }
    uint64_t recent_key = 0;
    unsigned recent_id = 0;
    bool recent_valid = false;
    uint64_t previous_key = 0;
    unsigned previous_id = 0;
    bool previous_valid = false;
    for (uint32_t y = 0; y < rows_; ++y) {
        const Span span = reuse && !mask ? dirty_[y] : Span{0, cols_};
        // Specialise the masked loop below for compact 8-byte blocks.
        // Keep the palette stride and four-row comparisons out of that loop.
        auto encode_one = [&](uint32_t x, bool is_palette, bool prepared = false,
                              uint64_t prepared_key = 0, uint32_t prepared_hash = 0)
            __attribute__((always_inline)) -> bool {
            const size_t i = (size_t)y * cols_ + x;
            const uint8_t *src = blocks.data() + (is_palette ? y * row + 3 * x : i * 8);
            uint64_t key = 0;
            if (is_palette) {
                for (unsigned k = 0; k < 4; ++k) {
                    const uint8_t *p = src + k * stride_;
                    key = key * 16777619u ^ (p[0] | p[1] << 8 | p[2] << 16);
                }
            } else if (prepared)
                key = prepared_key;
            else
                std::memcpy(&key, src, 8);
            unsigned id;
            const uint16_t old_id = probed ? old_ids_[i] : kMiss;
            if (old_id != kMiss) {
                id = old_id;
            } else if (!is_palette && recent_valid && key == recent_key) {
                id = recent_id;
            } else if (!is_palette && previous_valid && key == previous_key) {
                id = previous_id;
                std::swap(recent_key, previous_key);
                std::swap(recent_id, previous_id);
            } else {
                const uint32_t hash = prepared ? prepared_hash : block_hash(key);
                const uint16_t tag = uint16_t(hash);
                uint16_t pos = uint16_t(hash >> 16);
                for (unsigned probes = 0;; ++probes, pos += probes) {
                    if (probes == 32)
                        return false;
                    const bool add = !lookup_[pos];
                    if (add && (count_ >= capacity || count_ >= 65535))
                        return false;
                    id = add ? count_ : uint16_t(lookup_[pos]) - 1;
                    uint8_t *dst = dictionary_.data() + start +
                                   (is_palette ? id / cols_ * row + id % cols_ * 3 : id * 8);
                    bool same = true;
                    for (unsigned k = 0; k < (is_palette ? 4u : 1u); ++k) {
                        const size_t off = k * stride_;
                        if (add)
                            std::memcpy(dst + off, src + off, is_palette ? 3 : 8);
                        else if ((!is_palette && (lookup_[pos] >> 16) != tag) ||
                                 std::memcmp(dst + off, src + off, is_palette ? 3 : 8)) {
                            same = false;
                            break;
                        }
                    }
                    if (add) {
                        lookup_[pos] = (uint32_t(tag) << 16) | uint32_t(++count_);
                    }
                    if (same)
                        break;
                }
                if (!is_palette) {
                    previous_key = recent_key;
                    previous_id = recent_id;
                    previous_valid = recent_valid;
                    recent_key = key;
                    recent_id = id;
                    recent_valid = true;
                }
            }
            const size_t at = is_palette ? (y / 6 * 4 + y % 6 / 3 * 2) * stride_ + x * 3 + y % 3 : i * 2;
            ids[at] = (uint8_t)id;
            ids[at + (is_palette ? stride_ : 1)] = (uint8_t)(id >> 8);
            return true;
        };
        uint32_t x = span.first;
#if defined(__SSE2__)
        // Visit set bits without a branch per block. Dense runs take
        // the sequential path without extracting individual bits.
        if (mask) {
            for (; x + 16 <= span.end; x += 16) {
                const auto *ptr = mask + (size_t)y * cols_ + x;
                const auto m = _mm_loadu_si128(reinterpret_cast<const __m128i *>(ptr));
                unsigned bits = 0xffffu ^ _mm_movemask_epi8(_mm_cmpeq_epi8(m, _mm_setzero_si128()));
                if (bits == 0xffffu) {
                    // A run of sixteen identical compact blocks needs one
                    // lookup and two contiguous stores of the resulting ID.
                    const size_t i = (size_t)y * cols_ + x;
                    const auto *src = blocks.data() + i * 8;
                    if (!std::memcmp(src, src + 8, 15 * 8)) {
                        if (!encode_one(x, false))
                            return 0;
                        uint8_t *dst = ids + i * 2;
                        const auto ids = _mm_set1_epi16((short)(dst[0] | dst[1] << 8));
                        _mm_storeu_si128(reinterpret_cast<__m128i *>(dst), ids);
                        _mm_storeu_si128(reinterpret_cast<__m128i *>(dst + 16), ids);
                    } else {
                        for (unsigned j = 0; j < 16; ++j)
                            if (!encode_one(x + j, false))
                                return 0;
                    }
                } else if (single_pass) {
                    // The one-pass policy is selected under CPU pressure,
                    // where waiting on the random first hash slot dominates
                    // arithmetic. Resolve this mask word in row order, but
                    // issue all independent first-slot reads before using
                    // any of them. No table state or selection order changes.
                    uint32_t positions[16], hashes[16];
                    uint64_t keys[16];
                    unsigned count = 0;
                    while (bits) {
                        const uint32_t at = x + __builtin_ctz(bits);
                        positions[count] = at;
                        std::memcpy(&keys[count], blocks.data() + ((size_t)y * cols_ + at) * 8, 8);
                        hashes[count] = block_hash(keys[count]);
                        __builtin_prefetch(lookup_.data() + uint16_t(hashes[count] >> 16), 0, 1);
                        ++count;
                        bits &= bits - 1;
                    }
                    for (unsigned j = 0; j < count; ++j)
                        if (!encode_one(positions[j], false, true, keys[j], hashes[j]))
                            return 0;
                } else {
                    while (bits) {
                        if (!encode_one(x + __builtin_ctz(bits), false))
                            return 0;
                        bits &= bits - 1;
                    }
                }
            }
        }
#endif
        for (; x < span.end; ++x) {
            if ((!mask || mask[(size_t)y * cols_ + x]) && !encode_one(x, palette))
                return 0;
        }
    }
    return start + (count_ + cols_ - 1) / cols_ * row;
}

static size_t cost(const UploadPlan &p) { return p.bytes + kRectCost * p.rects.size(); }

// Partition sorted, disjoint spans of a single encoded row. The cost of
// ending a group at i is best[j] + (end[i] - x[j]) * unit + kRectCost.
// Carry the best start j forward: extending to the next endpoint adds
// the same number of bytes to every previous choice. This gives linear
// time and one backpointer per span. Prefer separate writes on ties.
static size_t group_row(const std::array<PixelRect, kMaxWrites> &exact, size_t n, uint32_t bpp,
                        std::array<PixelRect, kMaxWrites> &grouped)
{
    if (n < 2)
        return n;
    const size_t unit = (size_t)exact[0].h * bpp;
    std::array<size_t, kMaxWrites> parent;
    size_t best = 0, start = 0, prefix = 0;
    for (size_t i = 0; i < n; ++i) {
        if (best <= prefix + (exact[i].x - exact[start].x) * unit) {
            start = i;
            prefix = best;
        }
        parent[i] = start;
        best = prefix + (exact[i].x + exact[i].w - exact[start].x) * unit + kRectCost;
    }
    size_t count = 0;
    for (size_t i = n; i;) {
        const auto &right = exact[i-1];
        i = parent[i-1];
        const auto &left = exact[i];
        grouped[count++] = {left.x, left.y, right.x + right.w - left.x, left.h};
    }
    std::reverse(grouped.begin(), grouped.begin() + count);
    return count;
}

static bool append_row(UploadPlan *plan, std::array<size_t, kMaxWrites> *open, size_t *open_count,
                       const std::array<PixelRect, kMaxWrites> &spans, size_t span_count, uint32_t bpp)
{
    std::array<size_t, kMaxWrites> next;
    size_t used = 0, cur = 0;
    for (size_t i = 0; i < span_count; ++i) {
        const PixelRect &r = spans[i];
        while (cur < *open_count && plan->rects[(*open)[cur]].x < r.x)
            ++cur;
        if (cur < *open_count && plan->rects[(*open)[cur]].x == r.x &&
            plan->rects[(*open)[cur]].w == r.w) {
            plan->rects[(*open)[cur]].h += r.h;
            next[used++] = (*open)[cur++];
        } else {
            if (plan->rects.size() == kMaxWrites)
                return false;
            next[used++] = plan->rects.size();
            plan->rects.push_back(r);
        }
        plan->bytes += area(r) * bpp;
    }
    std::copy_n(next.begin(), used, open->begin());
    *open_count = used;
    return true;
}

// Encoded bytes need equality only. Coalesce identical spans vertically.
// A tile size that exceeds the write limit can be abandoned immediately.
static bool encoded_changes(const uint8_t *a, const uint8_t *b, uint32_t stride, uint32_t rows,
                            uint32_t bpp, uint32_t tile, UploadPlan &out, uint32_t stable_begin, uint32_t stable_end)
{
    const uint32_t step = tile == 1 ? 4 : tile * (bpp == 1 ? 4 : 8);
    UploadPlan exact_plan, grouped_plan;
    std::array<size_t, kMaxWrites> exact_open, grouped_open;
    size_t exact_open_count = 0, grouped_open_count = 0;
    bool grouped_active = false, grouped_valid = true;
    for (uint32_t y = 0; y < rows; y += tile) {
        const uint32_t h = std::min(tile, rows - y);
        // Existing entries of a persistent dictionary are immutable.
        // Skip only complete comparison tiles to keep rectangle boundaries.
        if (y >= stable_begin && y + h <= stable_end) {
            exact_open_count = grouped_open_count = 0;
            continue;
        }
        const size_t off = (size_t)y * stride;
        if (!std::memcmp(a + off, b + off, (size_t)h * stride)) {
            exact_open_count = grouped_open_count = 0;
            continue;
        }
        std::array<PixelRect, kMaxWrites> exact, grouped;
        size_t exact_count = 0;
        uint32_t left = stride;
        for (uint32_t x = 0;; x = std::min(x + step, stride)) {
            bool differs = false;
            if (x < stride) {
                const uint32_t len = std::min(step, stride - x);
                for (uint32_t j = 0; j < h; ++j) {
                    const size_t pos = off + j * stride + x;
                    if (tile == 1 ? std::memcmp(a + pos, b + pos, 4) : std::memcmp(a + pos, b + pos, len)) {
                        differs = true;
                        break;
                    }
                }
            }
            if (differs) {
                left = std::min(left, x);
                continue;
            }
            if (left < x) {
                const uint32_t px = left / bpp, width = (x - left) / bpp;
                if (exact_count == kMaxWrites)
                    return false;
                exact[exact_count++] = {px, y, width, h};
                left = stride;
            }
            if (x == stride)
                break;
        }
        size_t changed = 0;
        for (size_t i = 0; i < exact_count; ++i)
            changed += area(exact[i]) * bpp;
        // Grouping pays for isolated selector changes. During dense map
        // motion the extra dynamic-programming plan did not save writes in
        // practice, so keep that path for rows whose changed bytes are at
        // most one quarter of the row.
        const bool sparse = changed * 4 <= (size_t)stride * h;
        const size_t groups = grouped_valid && sparse ? group_row(exact, exact_count, bpp, grouped) : exact_count;
        if (!grouped_active && groups < exact_count) {
            // Copy history only once a row has a cheaper partition. The
            // usual one-span rows stay on the allocation-free exact path.
            grouped_plan = exact_plan;
            std::copy_n(exact_open.begin(), exact_open_count, grouped_open.begin());
            grouped_open_count = exact_open_count;
            grouped_active = true;
        }
        if (grouped_active && grouped_valid &&
            !append_row(&grouped_plan, &grouped_open, &grouped_open_count,
                        groups == exact_count ? exact : grouped, groups, bpp))
            grouped_valid = false;
        if (!append_row(&exact_plan, &exact_open, &exact_open_count, exact, exact_count, bpp))
            return false;
    }
    if (grouped_active && grouped_valid && cost(grouped_plan) < cost(exact_plan)) {
        grouped_plan.grouped_writes = (uint32_t)(exact_plan.rects.size() - grouped_plan.rects.size());
        grouped_plan.grouped_extra_bytes = grouped_plan.bytes - exact_plan.bytes;
        out = std::move(grouped_plan);
    } else {
        out = std::move(exact_plan);
    }
    return true;
}

static UploadPlan changes(const MapUpload::Bytes &before, const MapUpload::Bytes &after,
                          size_t bytes, uint32_t stride, uint32_t bpp,
                          uint32_t stable_begin = 0, uint32_t stable_end = 0)
{
    const uint32_t rows = (uint32_t)(bytes / stride);
    const uint32_t width = stride / bpp;
    if (!before.empty()) {
        // Newly appended dictionary rows need writing, but the previous
        // rows can still be compared. Do not resend the whole index.
        const uint32_t common = std::min(rows, (uint32_t)(before.size() / stride));
        for (unsigned tile : {4u, 8u, 16u, 32u}) {
            UploadPlan delta;
            if (!encoded_changes(before.data(), after.data(), stride, common, bpp, tile, delta, stable_begin, stable_end))
                continue;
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

// The prefix and the newly appended entries can be planned separately.
// Avoid reading immutable entries, including the partial last row.
static bool persistent_changes(const MapUpload::Bytes &before, const MapUpload::Bytes &after,
                               uint32_t stride, uint32_t prefix, uint32_t cols,
                               size_t old_count, size_t count, UploadPlan *out)
{
    if (before.size() < size_t(prefix) * stride || count < old_count)
        return false;
    if (!encoded_changes(before.data(), after.data(), stride, prefix, 4, 1, *out, 0, 0)) {
        // Highly scattered IDs: avoid many tiny writes. Keep the bounded
        // tile planner and trim outer edges to whole RGBA pixels.
        *out = changes(before, after, size_t(prefix) * stride, stride, 4);
        for (auto &r : out->rects) {
            const auto b = bounds(before.data(), after.data(), stride, {4*r.x, r.y, 4*r.w, r.h});
            out->bytes -= area(r)*4 - area(b);
            r = {b.x/4, b.y, b.w/4, b.h};
        }
    }
    // Each compact dictionary entry is two RGBA pixels. New IDs are
    // contiguous, so at most a leading partial row, full middle rows and a
    // trailing partial row are needed.
    // A newly allocated row must initialize its padding too. A later
    // rebuild compares entire rows against the mirror kept in dst.bytes.
    if (count > ((old_count + cols - 1) / cols) * cols)
        count = (count + cols - 1) / cols * cols;
    size_t id = old_count;
    while (id < count) {
        const uint32_t row = (uint32_t)(id / cols);
        const uint32_t first = (uint32_t)(id % cols);
        const uint32_t entries = (uint32_t)std::min<size_t>(count - id, cols - first);
        const PixelRect r{2 * first, prefix + row, 2 * entries, 1};
        if (!out->rects.empty()) {
            PixelRect &last = out->rects.back();
            if (!first && entries == cols && last.x == 0 && last.w == 2 * cols &&
                last.y + last.h == r.y) {
                last.h++;
            } else {
                if (out->rects.size() == kMaxWrites)
                    return false;
                out->rects.push_back(r);
            }
        } else {
            out->rects.push_back(r);
        }
        out->bytes += (size_t)entries * 8;
        id += entries;
    }
    return true;
}

// One selector names either a 2x2 square or a horizontal pair of blocks.
// Each row in a group occupies one RGBA texel. Both tables fit before
// the colour dictionary at row 45, without an extra texture fetch.
template<unsigned Rows>
bool MapUpload::encode_pairs(bool reuse, const uint8_t *mask, const Bank &dst, bool conserve_workers)
{
    constexpr size_t bytes = 4 * Rows;
    constexpr uint16_t tombstone = 0xffff;
    const size_t start = (Rows == 2 ? 12 : 23) * stride_;
    const size_t capacity = (prefix_ * stride_ - start) / bytes;
    if (Rows == 2 && rebuild_squares_) {
        // A rate-distortion frame can change most logical IDs while still
        // producing a small, repetitive set of adjacent 2x2 groups. Rebuild
        // that dense group dictionary directly instead of maintaining the
        // persistent reference-count graph one changed selector at a time.
        constexpr unsigned slots = CR_MAP_INDEX_TRIAL ? 2 * kPairTable : kPairTable;
        pair_lookup_.assign(slots, 0);
        size_t total = 0;
        // Two adjacent 16-bit selectors from each of two rows form a
        // square. Keep both reads linear and independent of the preceding
        // group. First occurrence still assigns the ID in raster order.
        constexpr size_t columns = 1920 / 8;
        constexpr size_t row_bytes = columns * 4;
        for (size_t y = 0; y < 720 / 8; ++y) {
            const auto *row = selectors_.data() + y * 2 * row_bytes;
            for (size_t x = 0; x < columns; ++x) {
                uint32_t top, bottom;
                std::memcpy(&top, row + 4*x, 4);
                std::memcpy(&bottom, row + row_bytes + 4*x, 4);
                const uint64_t word = top | (uint64_t(bottom) << 32);
                unsigned slot = CR_MAP_INDEX_TRIAL ? block_hash(word) >> 16 : pair_hash(word);
                unsigned id = 0;
                bool resolved = false;
                for (unsigned probe = 0; probe < slots; ++probe) {
                    const uint16_t entry = pair_lookup_[slot];
                    if (!entry) {
                        if (total == capacity)
                            return false;
                        id = unsigned(total++);
                        std::memcpy(dictionary_.data() + start + bytes*id, &word, bytes);
                        pair_lookup_[slot] = uint16_t(id + 1);
                        resolved = true;
                        break;
                    }
                    id = entry - 1;
                    if (!std::memcmp(dictionary_.data() + start + bytes*id, &word, bytes)) {
                        resolved = true;
                        break;
                    }
                    slot = (slot + probe + 1) & (slots - 1);
                }
                if (!resolved)
                    return false;
                const size_t i = y * columns + x;
                dictionary_[2*i] = uint8_t(id);
                dictionary_[2*i+1] = uint8_t(id >> 8);
            }
        }
        pair_count_ = total;
        pair_deleted_ = 0;
        return true;
    }
    if (!reuse) {
        pair_lookup_.assign(kPairTable, 0);
        pair_slots_.assign(capacity, 0);
        pair_refs_.assign(capacity, 0);
        pair_free_.clear();
        pair_free_.reserve(capacity);
        pair_count_ = pair_deleted_ = 0;
    }
    const size_t groups = selectors_.size() / bytes;
    auto selected = [&](size_t i) {
        const size_t j = Rows == 2 ? (i / 240) * 960 + (i % 240) * 2 : 2*i;
        return !reuse || !mask || mask[j] || mask[j+1] ||
               (Rows == 2 && (mask[j+480] || mask[j+481]));
    };
    pair_changed_.clear();
    pair_changed_.reserve(groups);
    for (size_t i = 0; i < groups; ++i)
        if (selected(i))
            pair_changed_.push_back((uint32_t)i);
    const unsigned prepare_size = pair_changed_.size() < 8192 ? 0 :
                                  pair_changed_.size() < 16384 ? 1 : 2;
    const unsigned prepare_bucket = 12 * pair_prepare_load_ +
                                    6 * (Rows - 1) + 3 * unsigned(reuse) + prepare_size;
    auto &prepare_history = pair_prepare_history_[prepare_bucket];
    // A forced serial sample must not train or probe the helper history.
    const bool eligible = pair_changed_.size() >= 4096 && !conserve_workers;
    bool request_parallel = false, prepare_probe = false;
    if (eligible) {
        const uint32_t call = prepare_history.calls++;
        if (prepare_history.samples[0] < 2 || prepare_history.samples[1] < 2) {
            request_parallel = (call & 1) != 0;
            prepare_probe = true;
        } else {
            request_parallel = prepare_history.cost_q8[1] < prepare_history.cost_q8[0];
            if ((call & 15) == 15) {
                request_parallel = !request_parallel;
                prepare_probe = true;
            }
        }
    }
    const auto prepare_start = std::chrono::steady_clock::now();
    const bool parallel = prepare_pair_words(Rows, request_parallel);
    const uint64_t prepare_ns = (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now() - prepare_start).count();
    const unsigned prepare_mode = unsigned(parallel);
    if (eligible) {
        // Discard one warm-up for each mode. Afterwards use a stable EWMA of
        // complete wall cost per group, including dispatch and join overhead.
        const uint64_t per_group_q8 = (prepare_ns << 8) / pair_changed_.size();
        const uint32_t sample = prepare_history.samples[prepare_mode]++;
        if (sample == 1)
            prepare_history.cost_q8[prepare_mode] = per_group_q8;
        else if (sample > 1)
            prepare_history.cost_q8[prepare_mode] =
                (7 * prepare_history.cost_q8[prepare_mode] + per_group_q8) / 8;
        if (parallel && worker_groups_) {
            pair_prepare_load_ = worker_wait_us_ > worker_cpu_us_ / 2;
            if (pair_measure_ && pair_prepare_load_)
                ++index_stats_.pair_prepare_contended;
        }
    }
    if (pair_measure_) {
        ++index_stats_.pair_prepare_calls;
        index_stats_.pair_prepare_groups += pair_changed_.size();
        index_stats_.pair_prepare_us += prepare_ns / 1000;
        ++index_stats_.pair_prepare_mode_calls[prepare_mode];
        index_stats_.pair_prepare_mode_groups[prepare_mode] += pair_changed_.size();
        index_stats_.pair_prepare_mode_us[prepare_mode] += prepare_ns / 1000;
        index_stats_.pair_prepare_probes += prepare_probe;
        if (!parallel)
            index_stats_.pair_prepare_caller_groups += pair_changed_.size();
    }
    if (reuse) {
        // Release changed selectors in original order before allocating any
        // replacement, so recycled IDs remain independent of thread timing.
        size_t changed_count = 0;
        for (size_t n = 0; n < pair_changed_.size(); ++n) {
            const size_t i = pair_changed_[n];
            const unsigned old = dictionary_[2*i] | dictionary_[2*i+1] << 8;
            const uint64_t word = pair_words_[n];
            if (old < pair_count_ && !std::memcmp(dictionary_.data() + start + bytes*old, &word, bytes))
                continue;
            pair_changed_[changed_count] = (uint32_t)i;
            pair_words_[changed_count++] = word;
            pair_hashes_[changed_count - 1] = pair_hashes_[n];
            if (old >= pair_count_ || !pair_refs_[old])
                return false;
            if (!--pair_refs_[old]) {
                pair_lookup_[pair_slots_[old]] = tombstone;
                ++pair_deleted_;
                pair_free_.push_back((uint16_t)old);
            }
        }
        pair_changed_.resize(changed_count);
        pair_words_.resize(changed_count);
        pair_hashes_.resize(changed_count);
    }
    const auto hash_slot = pair_hash;
    // Long pans eventually visit every hash slot. Compact just the CPU
    // lookup table, keeping all live GPU IDs, selectors and pixels stable.
    if (pair_deleted_ > kPairTable/4) {
        std::fill(pair_lookup_.begin(), pair_lookup_.end(), 0);
        pair_deleted_ = 0;
        for (unsigned id = 0; id < pair_count_; ++id) {
            if (!pair_refs_[id])
                continue;
            uint64_t word = 0;
            std::memcpy(&word, dictionary_.data() + start + bytes*id, bytes);
            unsigned slot = hash_slot(word);
            for (unsigned n = 1; pair_lookup_[slot]; ++n) {
                if (n == 32)
                    return false;
                slot = (slot + n) & (kPairTable-1);
            }
            pair_lookup_[slot] = uint16_t(id+1);
            pair_slots_[id] = uint16_t(slot);
        }
    }
    const unsigned size_band = pair_changed_.size() < 256 ? 0 :
                               pair_changed_.size() < 4096 ? 1 :
                               pair_changed_.size() < 16384 ? 2 : 3;
    const unsigned trial_bucket = 8 * (Rows - 1) + 4 * unsigned(reuse) + size_band;
    const bool measured = pair_measure_ && !pair_changed_.empty();
    const unsigned trial = measured ? pair_cache_trials_[trial_bucket]++ : 0;
    // The car measured the recent-ID cache slower overall. Leave it off and
    // sample a small cached control only while detailed statistics are on.
    const bool use_cache = measured && (trial < 8 ? (trial & 1) : (trial & 15) == 15);
    const auto resolve_start = measured ? std::chrono::steady_clock::now()
                                        : std::chrono::steady_clock::time_point{};
    uint64_t recent_words[2] = {};
    uint16_t recent_ids[2] = {};
    unsigned recent_count = 0;
    // All releases precede this loop. A resolved ID stays valid for this pass.
    auto remember = [&](uint64_t word, uint16_t id) {
        if (!use_cache)
            return;
        recent_words[1] = recent_words[0];
        recent_ids[1] = recent_ids[0];
        recent_words[0] = word;
        recent_ids[0] = id;
        recent_count = std::min(2u, recent_count + 1);
    };
    for (size_t changed_pos = 0; changed_pos < pair_changed_.size(); ++changed_pos) {
        const uint32_t changed = pair_changed_[changed_pos];
        const size_t i = changed;
        const uint64_t word = pair_words_[changed_pos];
        unsigned cached = recent_count;
        if (use_cache)
            for (unsigned n = 0; n < recent_count; ++n)
                if (recent_words[n] == word) {
                    cached = n;
                    break;
                }
        if (cached < recent_count) {
            const unsigned id = recent_ids[cached];
            if (pair_refs_[id] == 0xffff)
                return false;
            ++pair_refs_[id];
            dictionary_[2*i] = uint8_t(id);
            dictionary_[2*i+1] = uint8_t(id >> 8);
            if (cached) {
                std::swap(recent_words[0], recent_words[cached]);
                std::swap(recent_ids[0], recent_ids[cached]);
            }
            ++index_stats_.pair_cache_hits;
            continue;
        }
        unsigned slot = pair_hashes_[changed_pos];
        unsigned vacant = kPairTable;
        auto insert = [&](unsigned target) {
            uint16_t id;
            if (!pair_free_.empty()) {
                id = pair_free_.back();
                pair_free_.pop_back();
                ++index_stats_.pair_recycled;
            } else {
                if (pair_count_ == capacity)
                    return false;
                id = (uint16_t)pair_count_++;
            }
            std::memcpy(dictionary_.data() + start + bytes*id, &word, bytes);
            if (pair_lookup_[target] == tombstone)
                --pair_deleted_;
            pair_lookup_[target] = uint16_t(id + 1);
            pair_slots_[id] = (uint16_t)target;
            pair_refs_[id] = 1;
            dictionary_[2*i] = uint8_t(id);
            dictionary_[2*i+1] = uint8_t(id >> 8);
            remember(word, id);
            return true;
        };
        for (unsigned probes = 0;; ++probes, slot = (slot + probes) & (kPairTable-1)) {
            if (probes == 32) {
                if (vacant == kPairTable || !insert(vacant))
                    return false;
                break;
            }
            auto &entry = pair_lookup_[slot];
            if (entry == tombstone) {
                if (vacant == kPairTable)
                    vacant = slot;
                continue;
            }
            if (!entry) {
                const unsigned target = vacant == kPairTable ? slot : vacant;
                if (!insert(target))
                    return false;
                break;
            }
            const unsigned id = entry - 1;
            if (std::memcmp(dictionary_.data() + start + bytes*id, &word, bytes))
                continue;
            if (pair_refs_[id] == 0xffff)
                return false;
            ++pair_refs_[id];
            dictionary_[2*i] = uint8_t(id);
            dictionary_[2*i+1] = uint8_t(id >> 8);
            remember(word, (uint16_t)id);
            break;
        }
    }
    if (measured) {
        const uint64_t elapsed = (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - resolve_start).count();
        ++index_stats_.pair_cache_calls[use_cache];
        index_stats_.pair_cache_groups[use_cache] += pair_changed_.size();
        index_stats_.pair_cache_us[use_cache] += elapsed;
    }
    if (!reuse && dst.indexed) {
        // A failed append may have filled the old table before the retry.
        // Keep the unused tail identical to the GPU mirror so the delta
        // planner never sends abandoned entries as part of this rebuild.
        const size_t end = start + bytes*pair_count_;
        std::memcpy(dictionary_.data() + end, dst.bytes.data() + end, prefix_*stride_ - end);
    }
    return true;
}

UploadPlan MapUpload::choose(const Bytes &blocks, unsigned bank, bool index,
                             UploadPlan direct, bool persistent, const uint8_t *mask, bool single_pass,
                             bool conserve_workers)
{
    Bank &dst = banks_[bank];
    const size_t total = blocks.size();
    const size_t max = total - total / 16;
    const size_t limit = dst.indexed ? max : std::min(max, cost(direct) - cost(direct) / 16);
    if (index) {
        ++index_stats_.decisions;
        index_stats_.direct_bytes += direct.bytes;
    }
    const bool reuse = persistent && dst.indexed;
    const size_t old_count = count_;
    size_t n = index ? encode(blocks, limit, reuse, reuse ? mask : nullptr, single_pass) : 0;
    const bool retained = reuse && n;
    // A partial last row can acquire new entries. A rebuild can
    // replace any ID and must compare every row.
    uint32_t stable_end = 0;
    if (retained && bpp_ == 4)
        stable_end = old_count == count_ ? n / stride_ : prefix_ + old_count / cols_;
    if (!n && reuse)
        n = encode(blocks, max, false);
    if (n) {
        unsigned group_rows = 0;
        if (pair_ids_) {
            // Keep a working layout on sparse patches. RD rebuilds the
            // dense table, with the same overflow and fallback paths.
            if (!rebuild_squares_ && persistent && retained && dst.group_rows) {
                const bool ok = dst.group_rows == 2 ? encode_pairs<2>(true, mask, dst, conserve_workers)
                                                    : encode_pairs<1>(true, mask, dst, conserve_workers);
                if (ok)
                    group_rows = dst.group_rows;
                else
                    ++index_stats_.pair_rebuilds;
            }
            if (persistent && !group_rows) {
                if (encode_pairs<2>(false, nullptr, dst, conserve_workers))
                    group_rows = 2;
                else if (encode_pairs<1>(false, nullptr, dst, conserve_workers))
                    group_rows = 1;
                else
                    ++index_stats_.pair_fallbacks;
            }
            if (!group_rows)
                std::memcpy(dictionary_.data(), selectors_.data(), selectors_.size());
        }
        // Direct foveated planes leave unused columns uninitialised
        // on the GPU. Never rely on those bytes when switching layouts.
        UploadPlan delta;
        const bool exact = retained && bpp_ == 4 &&
                           persistent_changes(dst.bytes, dictionary_, stride_, prefix_, cols_,
                                              old_count, count_, &delta);
        if (!exact)
            delta = persistent && !dst.indexed ? changes({}, dictionary_, n, stride_, bpp_)
                : changes(dst.bytes, dictionary_, n, stride_, bpp_, prefix_, stable_end);
        if (cost(delta) < cost(direct)) {
            ++index_stats_.indexed;
            index_stats_.indexed_bytes += delta.bytes;
            dst.indexed = true;
            dst.group_rows = group_rows;
            index_stats_.paired += group_rows != 0;
            index_stats_.squares += group_rows == 2;
            if (retained && delta.bytes < n / 2) {
                dst.bytes.resize(n);
                crk::copy_rects(dst.bytes.data(), dictionary_.data(), width(), bpp_, delta.rects);
            } else {
                dst.bytes.assign(dictionary_.begin(), dictionary_.begin() + n);
            }
            return delta;
        }
    }
    if (index)
        index_stats_.indexed_bytes += direct.bytes;
    dst.indexed = false;
    dst.group_rows = 0;
    dst.bytes = blocks;
    return direct;
}

UploadPlan MapUpload::plan(const Bytes &blocks, unsigned bank, bool index)
{
    return choose(blocks, bank, index, changes(banks_[bank].bytes, blocks, blocks.size(), stride_, bpp_), false);
}

UploadPlan MapUpload::patch(const Bytes &src, const std::vector<PixelRect> &blocks, uint32_t roll, bool index,
                            const uint8_t *mask, bool single_pass, bool cache_diagnostics, bool conserve_workers, bool temporal)
{
#if CR_MAP_TEMPORAL
    auto &bank = banks_[0];
    const bool rolling = bank.group_rows == 3;
    const bool eligible = temporal && index && rebuild_squares_ && !roll;
    if (eligible) {
        if (!temporal_)
            temporal_.reset(new TemporalMap);
        UploadPlan delta;
        if (temporal_->encode(src, mask, rolling, bank.bytes, delta)) {
            bank.indexed = true;
            bank.group_rows = 3;
            raw_.clear();
            ++index_stats_.decisions;
            ++index_stats_.indexed;
            index_stats_.direct_bytes += src.size();
            index_stats_.indexed_bytes += delta.bytes;
            return delta;
        }
    }
    if (rolling || eligible) {
        // The physical addresses differ. Replace the whole plane even
        // if the caller supplied only the changed blocks.
        commit(0, false);
        raw_.clear();
        return patch(src, {{0, 0, cols_, rows_}}, roll, index);
    }
#else
    (void)temporal;
#endif
    if (mask && index && banks_[0].indexed && bpp_ == 4 && !roll) {
        // The native unrolled plane is complete. If the table overflows,
        // rebuild or replace the whole index texture with direct pixels.
        UploadPlan full;
        full.bytes = src.size();
        full.rects.push_back({0, 0, width(), rows_});
        pair_measure_ = cache_diagnostics;
        auto plan = choose(src, 0, true, std::move(full), true, mask, single_pass, conserve_workers);
        pair_measure_ = false;
        // The indexed plane already owns the pixels needed for upload.
        // Only a fallback to direct patches needs a persistent raw copy.
        if (!banks_[0].indexed)
            raw_ = src;
        else
            raw_.clear();
        return plan;
    }
    const uint32_t lines = bpp_ == 1 ? 4 : 1;
    const uint32_t unit = bpp_ == 1 ? 3 : 8;
    const uint32_t height = rows_ * lines;
    if (raw_.empty() && banks_[0].indexed && bpp_ == 4) {
        // A caller can stop supplying a mask or change the roll.
        raw_.resize((size_t)stride_ * height);
        for (uint32_t y = 0; y < height; ++y)
            std::memcpy(raw_.data() + (y+roll)%height * stride_, src.data() + y*stride_, stride_);
    }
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
    pair_measure_ = cache_diagnostics;
    auto plan = choose(raw_, 0, index, std::move(direct), true, nullptr, false, conserve_workers);
    pair_measure_ = false;
    return plan;
}

void MapUpload::commit(unsigned bank, bool ok)
{
    if (!ok) {
        banks_[bank].bytes.clear();
        banks_[bank].indexed = false;
        banks_[bank].group_rows = 0;
    }
}

void MapUpload::reset()
{
    raw_.clear();
    std::fill(std::begin(pair_cache_trials_), std::end(pair_cache_trials_), 0);
    for (Bank &b : banks_) {
        b.bytes.clear();
        b.indexed = false;
        b.group_rows = 0;
    }
}
}  // namespace crs
