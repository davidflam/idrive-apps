// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "dirty_tiles.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#if defined(__SSE2__)
#include <immintrin.h>
#endif
#include <vector>

namespace crs {

// One native RGBA texture. Rows 0..57 carry the byte codes and overflow
// IDs. Rows 58..109 name pairs of independent endpoint and selector IDs.
// The two component tables start at rows 110 and 128. Only append to a
// live table. A failed write invalidates all three tables together.
class TemporalMap {
    static constexpr unsigned stride = 3840, blocks = 86400;
    static constexpr unsigned frequent = (blocks/32)*4;
    static constexpr unsigned codes = 3*stride, spills = codes + blocks;
    static_assert(frequent + 192*2 <= codes, "hot IDs overlap block codes");
    static constexpr unsigned pairs = 58 * stride, colours = 110 * stride, patterns = 128 * stride;
    static constexpr unsigned max_ids = (colours - pairs) / 4;
    using Bytes = std::vector<uint8_t>;

    template<class Key, unsigned Slots, unsigned Limit>
    struct Table {
        std::array<uint16_t, Slots> slots{};
        std::array<Key, Limit> keys;
        unsigned size = 0;

        void clear() { slots.fill(0); size = 0; }

        unsigned add(Key key)
        {
            // The bucket is only a hint. Always compare the full key.
#if defined(__SSE4_2__) && defined(__x86_64__)
            unsigned pos = _mm_crc32_u64(0, key) & (Slots-1);
#else
            unsigned pos = unsigned(((uint64_t(key) ^ (uint64_t(key) >> 31)) *
                                     11400714819323198485ull) >> 32) & (Slots-1);
#endif
            for (unsigned probe = 1; probe <= 32; ++probe) {
                const unsigned entry = slots[pos];
                if (!entry) {
                    if (size == Limit)
                        break;
                    slots[pos] = uint16_t(size+1);
                    keys[size] = key;
                    return size++;
                }
                if (keys[entry-1] == key)
                    return entry-1;
                pos = (pos+probe) & (Slots-1);
            }
            return 65535;
        }
    };

    Table<uint64_t, 131072, max_ids> words_;
    Table<uint32_t, 65536, (patterns - colours)/4> colours_;
    Table<uint32_t, 131072, (180*stride - patterns)/4> patterns_;
    std::array<uint16_t, blocks> ids_;
    std::array<uint16_t, blocks/32> first_id_;
    std::array<uint8_t, max_ids> hot_;
    std::array<uint16_t, max_ids> freq_;

    static void put(uint8_t *p, unsigned value)
    {
        p[0] = uint8_t(value);
        p[1] = uint8_t(value >> 8);
    }

    static void append(crk::UploadPlan &plan, unsigned start, unsigned end)
    {
        if (start == end)
            return;
        start /= 4;
        end = (end+3)/4;
        auto add = [&](unsigned w, unsigned h) {
            plan.rects.push_back({start % 960, start / 960, w, h});
            plan.bytes += w*h*4;
            start += w*h;
        };
        if (start % 960)
            add(std::min(960-start%960, end-start), 1);
        if (end-start >= 960)
            add(960, (end-start)/960);
        if (end > start)
            add(end-start, 1);
    }

    bool index(const uint8_t *src, const uint8_t *mask)
    {
        auto insert = [&](unsigned i) {
            uint64_t key;
            std::memcpy(&key, src + i*8, 8);
            const unsigned id = words_.add(key);
            ids_[i] = uint16_t(id);
            return id != 65535;
        };
        for (unsigned i = 0; i < blocks; i += 32) {
            if (!mask) {
                for (unsigned j = i; j < i+32; ++j)
                    if (!insert(j))
                        return false;
            } else {
#if defined(__SSE2__)
                for (unsigned j = i; j < i+32; j += 16) {
                    const auto vec = _mm_loadu_si128(reinterpret_cast<const __m128i *>(mask + j));
                    unsigned hits = 0xffffu ^ _mm_movemask_epi8(_mm_cmpeq_epi8(vec, _mm_setzero_si128()));
                    while (hits) {
                        if (!insert(j + __builtin_ctz(hits)))
                            return false;
                        hits &= hits-1;
                    }
                }
#else
                for (unsigned j = i; j < i+32; ++j)
                    if (mask[j] && !insert(j))
                        return false;
#endif
            }
            first_id_[i/32] = uint16_t(std::max(words_.size, 32u)-32);
        }
        return true;
    }

    // Each 32-block group has a base ID and a 16-bit spill offset.
    // Codes 0..191 select frequent words, 192..223 select the last 32
    // insertions and 224..255 address the group's spill list. Sampling
    // affects byte count only. Every code resolves to an exact word.
    bool prefix(uint8_t *dst, crk::UploadPlan &plan)
    {
        std::fill_n(freq_.begin(), words_.size, 0);
        std::fill_n(hot_.begin(), words_.size, 255);
        unsigned used = 0;
        for (unsigned i = 0; i < blocks; i += 7) {
            const unsigned id = ids_[i];
            if (++freq_[id] == 4) {
                put(dst + frequent + 2*used, id);
                hot_[id] = uint8_t(used++);
                if (used == 192)
                    break;
            }
        }
        unsigned tail = 0;
        for (unsigned i = 0; i < blocks; i += 32) {
            if (tail + 32 > (pairs - spills)/2)
                return false;
            const unsigned base = first_id_[i/32];
            put(dst + i/8, base);
            put(dst + i/8+2, tail);
            const unsigned start = tail;
#if defined(__SSE4_1__)
            unsigned mask = 0;
            for (unsigned j = 0; j < 32; j += 16) {
                const auto *p = ids_.data()+i+j;
                auto relative = [base](const uint16_t *a) {
                    const auto v = _mm_loadu_si128(reinterpret_cast<const __m128i *>(a));
                    const auto delta = _mm_sub_epi16(v, _mm_set1_epi16(base));
                    return _mm_min_epu16(delta, _mm_set1_epi16(32));
                };
                const auto code = _mm_setr_epi8(hot_[p[0]],hot_[p[1]],hot_[p[2]],hot_[p[3]],
                                                 hot_[p[4]],hot_[p[5]],hot_[p[6]],hot_[p[7]],
                                                 hot_[p[8]],hot_[p[9]],hot_[p[10]],hot_[p[11]],
                                                 hot_[p[12]],hot_[p[13]],hot_[p[14]],hot_[p[15]]);
                const auto offsets = _mm_packus_epi16(relative(p),relative(p+8));
                const auto values = _mm_min_epu8(code, _mm_add_epi8(_mm_set1_epi8(-64), offsets));
                _mm_storeu_si128(reinterpret_cast<__m128i *>(dst + codes+i+j), values);
                const auto escapes = _mm_cmpeq_epi8(values, _mm_set1_epi8(-32));
                mask |= unsigned(_mm_movemask_epi8(escapes)) << j;
            }
            while (mask) {
                const unsigned j = i + __builtin_ctz(mask);
                put(dst + spills + 2*tail, ids_[j]);
                dst[codes+j] = uint8_t(224+tail-start);
                ++tail;
                mask &= mask-1;
            }
#else
            for (unsigned j = i; j < i+32; ++j) {
                const unsigned id = ids_[j];
                if (hot_[id] < 192)
                    dst[codes+j] = hot_[id];
                else if (id-base < 32)
                    dst[codes+j] = uint8_t(192+id-base);
                else {
                    dst[codes+j] = uint8_t(224+tail-start);
                    put(dst + spills + 2*tail++, id);
                }
            }
#endif
        }
        append(plan, 0, spills+2*tail);
        return true;
    }

    bool components(uint8_t *dst, unsigned first)
    {
        for (unsigned id = first; id < words_.size; ++id) {
            const uint64_t key = words_.keys[id];
            const unsigned c = colours_.add(uint32_t(key)), s = patterns_.add(uint32_t(key >> 32));
            if (c == 65535 || s == 65535)
                return false;
            put(dst + pairs + 4*id, c);
            put(dst + pairs + 4*id+2, s);
        }
        return true;
    }

    unsigned growth_ = 0;

public:
    bool encode(const Bytes &src, const uint8_t *mask, bool reuse, Bytes &out, crk::UploadPlan &plan)
    {
        if (reuse && mask && std::none_of(mask, mask+blocks, [](uint8_t v) { return v != 0; }))
            return true;
        if (!reuse) {
            growth_ = 0;
            words_.clear();
            colours_.clear();
            patterns_.clear();
        }
        unsigned first = words_.size;
        // Rebuild the word IDs early if another similar update would
        // overflow. Keep both component dictionaries across that rebuild.
        if (first && words_.size + growth_ > max_ids) {
            words_.clear();
            first = 0;
        }
        if (!index(src.data(), first ? mask : nullptr)) {
            if (!first)
                return false;
            first = 0;
            words_.clear();
            if (!index(src.data(), nullptr))
                return false;
        }
        out.resize(180*stride);
        auto *dst = out.data();
        if (!prefix(dst, plan))
            return false;
        unsigned c = colours_.size, s = patterns_.size;
        if (!components(dst, first)) {
            // A component table filled up. Its IDs may change, so
            // regenerate all pair records and indices in the same flush.
            words_.clear();
            patterns_.clear();
            colours_.clear();
            first = c = s = 0;
            plan = {};
            if (!index(src.data(), nullptr) || !prefix(dst, plan) || !components(dst, 0))
                return false;
        }
        std::memcpy(dst + colours + 4*c, colours_.keys.data()+c, 4*(colours_.size-c));
        std::memcpy(dst + patterns + 4*s, patterns_.keys.data()+s, 4*(patterns_.size-s));
        if (first)
            growth_ = (words_.size-first)*11/10;
        append(plan, pairs + 4*first, pairs + 4*words_.size);
        append(plan, colours + 4*c, colours + 4*colours_.size);
        append(plan, patterns + 4*s, patterns + 4*patterns_.size);
        return true;
    }
};
} // namespace crs
