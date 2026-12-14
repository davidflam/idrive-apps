// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>

namespace crs {
// One in-flight job. The parent owns the mapping until P, the worker
// until D. After a timeout the parent discards the whole channel.
struct RgbChannel {
    static constexpr unsigned blocks = 86400;
    uint32_t count, upload_us, compute_us, read_us;
    uint8_t atlas[1920*720*3/2];
    uint32_t ids[blocks];
    uint8_t output[blocks*8];
};
}
