// SPDX-License-Identifier: GPL-3.0-or-later
#include "hybrid_pack.h"
#include "rgb_channel.h"
#include "log.h"

#include <chrono>
#include <cstring>
#include <unistd.h>

namespace crs {

HybridPack::HybridPack(const std::string &worker, int timeout_ms) : timeout_ms_(timeout_ms)
{
    std::string path = worker;
    if (path.empty()) {
        char self[4096];
        const ssize_t n = readlink("/proc/self/exe", self, sizeof self);
        if (n > 0 && size_t(n) < sizeof self) {
            path.assign(self, size_t(n));
            path.resize(path.rfind('/') + 1);
            path += "cluster-rgb-worker";
        }
    }
    disabled_ = path.empty() || !process_.start(path);
    cld::log('I', "hybrid RGB: %s, CPU until verified", disabled_ ? "unavailable" : "starting");
}

bool HybridPack::pack(const uint8_t *atlas, const std::vector<uint8_t> &mask, size_t changed,
                      std::vector<uint8_t> &packed, crk::PackStats *stats)
{
    if (disabled_ || mask.size() != RgbChannel::blocks || packed.size() != mask.size()*8)
        return false;
    RgbChannel *job = process_.ready();
    if (!job || changed < 8192) {
        ++cpu_;
        if (cpu_ % 200 == 0)
            cld::log('I', "hybrid RGB: CPU %u GPU %u split %u trials %u ready %d",
                     cpu_, gpu_, split_, trials_, job != nullptr);
        return false;
    }

    using Clock = std::chrono::steady_clock;
    const auto us = [](Clock::duration d) { return long(std::chrono::duration_cast<std::chrono::microseconds>(d).count()); };
    const auto begin = Clock::now();
    auto cpu_pack = [&](const uint8_t *selected, unsigned n) {
        crk::pack_marked(atlas, 1920, 720, selected, packed.data(),
                         n < 8192 ? 1 : n < 32768 ? 2 : 3, stats);
    };
    const auto choice = cost_.choose(changed);
    const unsigned count = choice.gpu;
    if (!count) {
        cpu_pack(mask.data(), changed);
        const long elapsed = us(Clock::now()-begin);
        cost_.cpu(changed, elapsed);
        if (++cpu_ % 100 == 0)
            cld::log('I', "hybrid RGB: CPU %u GPU %u split %u blocks %zu predicted_us %.0f actual_us %ld",
                     cpu_, gpu_, split_, changed, choice.cpu_us, elapsed);
        return true;
    }

    // Give a contiguous middle interval of the sorted changed IDs to
    // the GPU. The CPU's top and bottom row workers can run in parallel.
    const unsigned skip = (changed - count) / 2;
    const bool audit = trials_ < 2 || trials_ % 60 == 0;
    const unsigned cpu_blocks = audit ? changed : changed - count;
    ids_.clear();
    ids_.reserve(RgbChannel::blocks);
    unsigned seen = 0;
    for (unsigned i = 0; i < mask.size(); ++i) {
        if (mask[i] != 1)
            continue;
        if (seen >= skip && ids_.size() < count)
            ids_.push_back(i);
        ++seen;
    }
    if (seen != changed || ids_.size() != count)
        return false;
    const RgbRows rows(ids_.front(), ids_.back());
    job->count = count;
    std::memcpy(job->ids, ids_.data(), count*sizeof(uint32_t));
    std::memcpy(job->atlas + rows.y_offset, atlas + rows.y_offset, rows.y_bytes);
    std::memcpy(job->atlas + rows.uv_offset, atlas + rows.uv_offset, rows.uv_bytes);
    if (!process_.submit())
        return false;

    const auto cpu_start = Clock::now();
    if (audit)
        cpu_pack(mask.data(), changed);
    else if (cpu_blocks) {
        cpu_mask_ = mask;
        std::fill(cpu_mask_.begin()+ids_.front(), cpu_mask_.begin()+ids_.back()+1, 0);
        cpu_pack(cpu_mask_.data(), cpu_blocks);
    }
    const auto cpu_end = Clock::now();
    // If the CPU already packed its portion, finish only the missing
    // interval on failure. Never access the shared mapping after stop.
    const auto recover = [&]() {
        disabled_ = true;
        if (audit || !cpu_blocks)
            return audit;
        cpu_mask_.assign(mask.size(), 0);
        for (auto id : ids_)
            cpu_mask_[id] = 1;
        cpu_pack(cpu_mask_.data(), count);
        return true;
    };
    if (!process_.finish(timeout_ms_)) {
        cld::log('W', "hybrid RGB: worker failed, CPU only after %u trials", trials_);
        return recover();
    }

    unsigned checked = 0;
    const unsigned step = audit ? 1 : (count + 31) / 32;
    for (unsigned j = 0; j < count; j += step) {
        const unsigned id = ids_[j];
        uint8_t ref[8];
        if (!audit)
            crk::pack_block_rect(atlas, 1920, 720, id%480, id/480, id%480+1, id/480+1, ref);
        ++checked;
        if (std::memcmp(job->output + 8*j, audit ? packed.data() + 8*id : ref, 8)) {
            cld::log('W', "hybrid RGB: mismatch block %u, CPU only", id);
            process_.stop();
            return recover();
        }
    }
    if (!audit) {
        for (unsigned j = 0; j < count; ++j)
            std::memcpy(packed.data() + 8*ids_[j], job->output + 8*j, 8);
        if (cpu_blocks)
            ++split_;
        else
            ++gpu_;
    }
    ++trials_;
    const long elapsed = us(Clock::now()-begin);
    const long cpu_us = cpu_blocks ? us(cpu_end-cpu_start) : 0;
    cost_.complete(changed, count, audit, cpu_us, job->worker_us, elapsed);
    if (audit || choice.probe || trials_ <= 6 || trials_ % 50 == 0)
        cld::log('I', "hybrid RGB: %s probe %d CPU %u GPU %u split %u cpu_blocks %u gpu_blocks %u "
                 "checked %u ok atlas_bytes %zu cpu_est_us %.0f predicted_us %.0f wall_us %ld "
                 "cpu_us %ld worker_us %u upload_us %u dispatch_us %u read_wait_us %u",
                 audit ? "audit" : cpu_blocks ? "split" : "live", choice.probe, cpu_, gpu_, split_,
                 cpu_blocks, count, checked, rows.y_bytes + rows.uv_bytes, choice.cpu_us, choice.predicted_us,
                 elapsed, cpu_us, job->worker_us, job->upload_us, job->compute_us, job->read_us);
    return true;
}

}
