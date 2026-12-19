// SPDX-License-Identifier: GPL-3.0-or-later
#include "hybrid_pack.h"
#include "rgb_channel.h"
#include "log.h"

#include <chrono>
#include <cstring>
#include <unistd.h>

namespace crs {

namespace {
const char *dma_source(uint32_t source)
{
    switch (source) {
    case RgbChannel::DmaParentMap: return "parent-map";
    case RgbChannel::DmaWorkerMap: return "worker-map";
    case RgbChannel::DmaSynthetic: return "synthetic";
    default: return "memfd";
    }
}
}

unsigned HybridPack::retry_delay_ms() const
{
    // Tests use a short deterministic circuit-breaker delay. Production
    // backs off to at most one probe a minute when the driver remains slow.
    if (timeout_ms_)
        return 25;
    const unsigned shift = std::min(timeout_strikes_ ? timeout_strikes_ - 1 : 0u, 6u);
    return std::min(60000u, 1000u << shift);
}

HybridPack::HybridPack(const std::string &worker, int timeout_ms) : timeout_ms_(timeout_ms)
{
    path_ = worker;
    if (path_.empty()) {
        char self[4096];
        const ssize_t n = readlink("/proc/self/exe", self, sizeof self);
        if (n > 0 && size_t(n) < sizeof self) {
            path_.assign(self, size_t(n));
            path_.resize(path_.rfind('/') + 1);
            path_ += "cluster-rgb-worker";
        }
    }
    disabled_ = path_.empty() || !process_.start(path_);
    cld::log('I', "hybrid RGB: %s, CPU until verified", disabled_ ? "unavailable" : "starting");
}

bool HybridPack::capture_reference(const uint8_t *shown)
{
    // Sample the first two audits, the first live split, then one in 30
    // GPU jobs. Avoid copying the atlas repeatedly on CPU-only streaks.
    if (disabled_ || retry_at_ || (detections_ >= 3 && trials_ % 30))
        return false;
    if (capture_delay_) {
        --capture_delay_;
        return false;
    }
    auto *job = process_.ready();
    if (!job || !(job->capabilities & RgbChannel::FusedDetection))
        return false;
    const auto start = std::chrono::steady_clock::now();
    std::memcpy(job->reference, shown, sizeof job->reference);
    snapshot_us_ = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - start).count();
    capture_delay_ = 15;
    return true;
}

bool HybridPack::pack(const uint8_t *atlas, const std::vector<uint8_t> &mask, size_t changed,
                      std::vector<uint8_t> &packed, crk::PackStats *stats, bool detect, const MapLoad &load)
{
    if (disabled_ || load.conserve_workers() ||
        mask.size() != RgbChannel::blocks || packed.size() != mask.size()*8)
        return false;
    if (retry_at_) {
        if (changed < 8192 || cld::now_ms() < retry_at_) {
            ++cpu_;
            return false;
        }
        retry_at_ = 0;
        if (timeout_restart_) {
            // Preserve the measured CPU/GPU cost model. A fresh worker gets
            // one complete CPU audit before its output becomes authoritative.
            verify_next_ = true;
        } else {
            trials_ = detections_ = capture_delay_ = 0;
            cost_ = PackCost{};
        }
        timeout_restart_ = false;
        report_caps_ = true;
        cld::log('I', "hybrid RGB: restarting worker, CPU until verified");
        if (!process_.start(path_)) {
            if (timeout_strikes_) {
                timeout_restart_ = true;
                const unsigned retry_ms = retry_delay_ms();
                retry_at_ = cld::now_ms() + retry_ms;
                cld::log('W', "hybrid RGB: restart failed (%s), retrying in %u ms",
                         process_.failure().c_str(), retry_ms);
            } else
                disabled_ = true;
            return false;
        }
    }
    RgbChannel *job = process_.ready();
    if (!job && process_.failed()) {
        if (timeout_strikes_) {
            ++timeout_strikes_;
            timeout_restart_ = true;
            const unsigned retry_ms = retry_delay_ms();
            retry_at_ = cld::now_ms() + retry_ms;
            cld::log('W', "hybrid RGB: recovery startup failed (%s), retrying in %u ms (strike %u)",
                     process_.failure().c_str(), retry_ms, timeout_strikes_);
        } else if (!startup_retried_) {
            startup_retried_ = true;
            retry_at_ = cld::now_ms() + 1000;
            cld::log('W', "hybrid RGB: startup failed (%s), retrying worker in 1000 ms",
                     process_.failure().c_str());
        } else {
            disabled_ = true;
            cld::log('W', "hybrid RGB: startup failed again (%s), CPU only",
                     process_.failure().c_str());
        }
        ++cpu_;
        return false;
    }
    if (job && report_caps_) {
        report_caps_ = false;
        cld::log('I', "hybrid RGB: dma_buf_import %d modifiers %d async_pipeline %d gpu_timer %d fused_detection 0 dma_buf_verified %d dma_buf_input %d worker_map %d source %s",
                 !!(job->capabilities & RgbChannel::DmaBufImport),
                 !!(job->capabilities & RgbChannel::DmaBufModifiers),
                 !!(job->capabilities & RgbChannel::AsyncPipeline),
                 !!(job->capabilities & RgbChannel::GpuTimer),
                 !!(job->capabilities & RgbChannel::DmaBufVerified),
                 !!(job->capabilities & RgbChannel::DmaBufInput),
                 !!(job->capabilities & RgbChannel::DmaBufWorkerMap),
                 dma_source(job->dma_active));
    }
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
        crk::pack_marked(atlas, 1920, 720, selected, packed.data(), load.threads(n), stats, load.batch());
    };
    ids_.clear();
    ids_.reserve(RgbChannel::blocks);
    for (unsigned i = 0; i < mask.size(); ++i)
        if (mask[i] == 1)
            ids_.push_back(i);
    if (ids_.size() != changed)
        return false;
    const auto choice = cost_.choose(changed, ids_.data());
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
    detect = detect && (job->capabilities & RgbChannel::FusedDetection);
    const bool audit = verify_next_ || trials_ < 2 || trials_ % 60 == 0 || (detect && detections_ < 2);
    const unsigned cpu_blocks = audit ? changed : changed - count;
    const auto ids = ids_.data() + skip;
    const RgbRows rows(ids[0], ids[count-1]);
    const size_t bytes = rows.y_bytes + rows.uv_bytes;
    job->detect_changes = detect;
    const size_t transfer_bytes = detect ? bytes * 2 : bytes;
    const bool report = detect || audit || choice.probe || trials_ < 6 || (trials_ + 1) % 50 == 0;
    job->measure_gpu = report;
    job->count = count;
    std::memcpy(job->ids, ids, count*sizeof(uint32_t));
    const bool dma = process_.stage(atlas, rows);
    if (!dma) {
        std::memcpy(job->atlas + rows.y_offset, atlas + rows.y_offset, rows.y_bytes);
        std::memcpy(job->atlas + rows.uv_offset, atlas + rows.uv_offset, rows.uv_bytes);
    }
    if (!process_.submit())
        return false;

    const auto cpu_start = Clock::now();
    if (audit)
        cpu_pack(mask.data(), changed);
    else if (cpu_blocks) {
        cpu_mask_ = mask;
        std::fill(cpu_mask_.begin()+ids[0], cpu_mask_.begin()+ids[count-1]+1, 0);
        cpu_pack(cpu_mask_.data(), cpu_blocks);
    }
    const auto cpu_end = Clock::now();
    // If the CPU already packed its portion, finish only the missing
    // interval on failure. Never access the shared mapping after stop.
    const auto recover = [&]() {
        if (audit || !cpu_blocks)
            return audit;
        cpu_mask_.assign(mask.size(), 0);
        for (unsigned j = 0; j < count; ++j)
            cpu_mask_[ids[j]] = 1;
        cpu_pack(cpu_mask_.data(), count);
        return true;
    };
    const int wait_ms = timeout_ms_ ? timeout_ms_ : cost_.wait_ms(count, transfer_bytes, us(cpu_end-cpu_start));
    if (!process_.finish(wait_ms)) {
        if (process_.timed_out()) {
            // A timeout is operational evidence, not a permanent capability
            // failure. Use a bounded circuit breaker and keep drawing on CPU.
            ++timeout_strikes_;
            recovery_jobs_ = 0;
            timeout_restart_ = true;
            const unsigned retry_ms = retry_delay_ms();
            retry_at_ = cld::now_ms() + retry_ms;
            cld::log('W', "hybrid RGB: timeout wait_ms %d retry_ms %u strike %u trials %u gpu_blocks %u cpu_only 0",
                     wait_ms, retry_ms, timeout_strikes_, trials_, count);
        } else {
            disabled_ = true;
            cld::log('W', "hybrid RGB: worker failed, CPU only after %u trials", trials_);
        }
        return recover();
    }
    const auto received = Clock::now();
    verify_next_ = false;
    if (timeout_strikes_ && ++recovery_jobs_ >= 8) {
        cld::log('I', "hybrid RGB: recovered after %u successful jobs, clearing %u timeout strikes",
                 recovery_jobs_, timeout_strikes_);
        timeout_strikes_ = recovery_jobs_ = 0;
    }

    capture_delay_ = 0;
    unsigned detected = 0;
    if (detect) {
        // Verify every decision, including every omitted output. A stale
        // or corrupt flag must never cause an old packed block to survive.
        bool valid = true;
        for (unsigned j = 0; j < count; ++j) {
            const unsigned id = ids[j];
            const bool different = crk::block_differs(atlas, job->reference, 1920, 720, id%480, id/480);
            if (job->changed[j] != unsigned(different)) {
                valid = false;
                break;
            }
            detected += different;
        }
        if (!valid || detected != job->changed_count) {
            cld::log('W', "hybrid RGB: detection mismatch, CPU only");
            disabled_ = true;
            process_.stop();
            return recover();
        }
    }
    const auto verified = detect ? Clock::now() : received;
    unsigned checked = 0;
    const unsigned step = audit ? 1 : (count + 31) / 32;
    // Even when a sparse change falls between all regular sample
    // positions, validate at least one materialized output.
    unsigned offset = 0;
    if (detect && detected && !audit) {
        while (!job->changed[offset])
            ++offset;
        offset %= step;
    }
    for (unsigned j = offset; j < count; j += step) {
        const unsigned id = ids[j];
        if (detect && !job->changed[j])
            continue;
        uint8_t ref[8];
        if (!audit)
            crk::pack_block_rect(atlas, 1920, 720, id%480, id/480, id%480+1, id/480+1, ref);
        ++checked;
        if (std::memcmp(job->output + 8*j, audit ? packed.data() + 8*id : ref, 8)) {
            cld::log('W', "hybrid RGB: mismatch block %u, CPU only", id);
            disabled_ = true;
            process_.stop();
            return recover();
        }
    }
    if (!audit) {
        for (unsigned j = 0; j < count; ++j)
            if (!detect || job->changed[j])
                std::memcpy(packed.data() + 8*ids[j], job->output + 8*j, 8);
        if (cpu_blocks)
            ++split_;
        else
            ++gpu_;
    }
    if (detect)
        ++detections_;
    ++trials_;
    const long elapsed = us(Clock::now()-begin);
    const long cpu_us = cpu_blocks ? us(cpu_end-cpu_start) : 0;
    const long stage_us = us(cpu_start-begin);
    cost_.complete(changed, count, audit, cpu_us, job->worker_us, elapsed, transfer_bytes,
                   job->upload_us + (dma ? stage_us : 0));
    if (detect)
        cld::log('I', "GPU detection: %s candidates %u changed %u skipped %u reference_bytes %zu "
                 "snapshot_us %ld verify_us %ld total_us %ld",
                 audit ? "audit" : "live", count, detected, count-detected, bytes,
                 snapshot_us_, us(verified-received), elapsed+snapshot_us_);
    if (report)
        cld::log('I', "hybrid RGB: %s probe %d CPU %u GPU %u split %u cpu_blocks %u gpu_blocks %u "
                 "checked %u ok atlas_bytes %zu cpu_est_us %.0f predicted_us %.0f wall_us %ld "
                 "cpu_us %ld worker_us %u upload_us %u dispatch_us %u read_wait_us %u "
                 "sync_us %u copy_us %u gpu_ns %llu chunks %u dma %d dma_source %s stage_us %ld parent_wait_us %ld merge_us %ld wait_ms %d",
                 audit ? "audit" : cpu_blocks ? "split" : "live", choice.probe, cpu_, gpu_, split_,
                 cpu_blocks, count, checked, rows.y_bytes + rows.uv_bytes, choice.cpu_us, choice.predicted_us,
                 elapsed, cpu_us, job->worker_us, job->upload_us, job->compute_us, job->read_us,
                 job->sync_us, job->copy_us, (unsigned long long)job->gpu_ns, job->chunks, job->dma_used,
                 dma_source(job->dma_used), stage_us, us(received-cpu_end),
                 elapsed-us(received-begin), wait_ms);
    return true;
}

}
