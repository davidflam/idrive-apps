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
    if (!job || !changed || (trials_ >= 2 && changed < limit_)) {
        if (++cpu_ % 200 == 0)
            cld::log('I', "hybrid RGB: CPU %u GPU %u trials %u threshold %u ready %d",
                     cpu_, gpu_, trials_, limit_, job != nullptr);
        return false;
    }

    using Clock = std::chrono::steady_clock;
    const auto begin = Clock::now();
    ids_.clear();
    for (unsigned i = 0; i < mask.size(); ++i)
        if (mask[i] == 1)
            ids_.push_back(i);
    const unsigned count = ids_.size();
    if (count != changed)
        return false;
    job->count = count;
    std::memcpy(job->ids, ids_.data(), count*sizeof(uint32_t));
    std::memcpy(job->atlas, atlas, sizeof job->atlas);
    if (!process_.submit())
        return false;

    // Validate the first two jobs and regularly recheck a whole update.
    // On all other jobs check 32 spread-out blocks before publishing any.
    const bool audit = trials_ < 2 || trials_ % 60 == 0;
    const auto cpu_start = Clock::now();
    if (audit)
        crk::pack_marked(atlas, 1920, 720, mask.data(), packed.data(),
                         changed < 8192 ? 1 : changed < 32768 ? 2 : 3, stats);
    const auto cpu_end = Clock::now();
    if (!process_.finish(timeout_ms_)) {
        disabled_ = true;
        cld::log('W', "hybrid RGB: worker failed, CPU only after %u trials", trials_);
        return audit;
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
            disabled_ = true;
            process_.stop();
            return audit;
        }
    }
    if (!audit) {
        for (unsigned j = 0; j < count; ++j)
            std::memcpy(packed.data() + 8*ids_[j], job->output + 8*j, 8);
        ++gpu_;
    }
    ++trials_;
    const auto us = [](Clock::duration d) { return std::chrono::duration_cast<std::chrono::microseconds>(d).count(); };
    const long elapsed = us(Clock::now()-begin);
    // Hysteresis: back off on costly transfers. Never lower the crossover
    // below 42% until sparse real-world measurements support it.
    if (!audit) {
        if (elapsed > 17000 && limit_ < 60480)
            limit_ += 6048;
        else if (elapsed < 11000 && limit_ > 36288)
            limit_ -= 6048;
    }
    if (audit || gpu_ <= 3 || gpu_ % 50 == 0)
        cld::log('I', "hybrid RGB: %s blocks %u checked %u ok upload_us %u compute_us %u read_us %u "
                 "wall_us %ld cpu_us %ld CPU %u GPU %u threshold %u",
                 audit ? "audit" : "live", count, checked, job->upload_us, job->compute_us, job->read_us,
                 elapsed, audit ? long(us(cpu_end-cpu_start)) : 0L, cpu_, gpu_, limit_);
    return true;
}

}
