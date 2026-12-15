// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include "rgb_process.h"
#include "pack_cost.h"
#include "map_load.h"
#include "block_pack.h"

namespace crs {

// Shared by the service's native panel layers on the compositor thread.
// The CPU owns the previous frame, shifted blocks and dictionary throughout.
class HybridPack {
public:
    explicit HybridPack(const std::string &worker = "", int timeout_ms = 0);
    // Called before applying admitted rectangles to the reference atlas.
    // A true result belongs only to the immediately following pack call.
    bool capture_reference(const uint8_t *shown);
    // True when the selected blocks are ready in packed (CPU, GPU or both).
    // False leaves the caller responsible for its ordinary CPU path.
    bool pack(const uint8_t *atlas, const std::vector<uint8_t> &mask, size_t changed,
              std::vector<uint8_t> &packed, crk::PackStats *stats, bool detect = false,
              const MapLoad &load = {});
private:
    unsigned retry_delay_ms() const;
    RgbProcess process_;
    std::vector<uint32_t> ids_;
    std::vector<uint8_t> cpu_mask_;
    PackCost cost_;
    const int timeout_ms_; // Nonzero only for deterministic worker tests.
    std::string path_;
    int64_t retry_at_ = 0;
    unsigned timeout_strikes_ = 0, recovery_jobs_ = 0;
    bool timeout_restart_ = false, verify_next_ = false;
    bool startup_retried_ = false;
    long snapshot_us_ = 0;
    unsigned capture_delay_ = 0, detections_ = 0;
    bool report_caps_ = true;
    unsigned trials_ = 0, gpu_ = 0, cpu_ = 0, split_ = 0;
    bool disabled_ = false;
};

}
