// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace crs {
// One in-flight job. The parent owns the mapping until P, the worker
// until D. After a timeout the parent discards the whole channel.
struct RgbChannel {
    static constexpr unsigned blocks = 86400;
    enum Capability : uint32_t {
        DmaBufImport = 1u << 0,
        DmaBufModifiers = 1u << 1,
        AsyncPipeline = 1u << 2,
        GpuTimer = 1u << 3,
        FusedDetection = 1u << 4,
        DmaBufVerified = 1u << 5,
        DmaBufInput = 1u << 6,
        // The exported file descriptor cannot be mmap()ed by every GBM
        // driver. In that case the worker can map its owning BO and copy
        // the staged shared-memory rows before dispatch.
        DmaBufWorkerMap = 1u << 7,
    };
    enum DmaSource : uint32_t {
        DmaDisabled = 0,
        DmaParentMap = 1,
        DmaSynthetic = 2,
        DmaWorkerMap = 3,
    };
    uint32_t count, upload_us, compute_us, read_us, worker_us;
    uint32_t sync_us, copy_us, capabilities, chunks, measure_gpu;
    // When enabled, compare every selected block's exact YUV source bytes
    // with reference. changed[] is positional (like output), and output for
    // a zero flag is intentionally left unspecified.
    uint32_t detect_changes, changed_count;
    // The worker exports a 480x1080 ABGR8888 DMA-BUF. The parent maps it,
    // writes logical 1920-byte atlas rows and enables the texture path.
    uint32_t dma_stride, dma_size, dma_active, dma_used;
    uint64_t gpu_ns;
    uint8_t atlas[1920*720*3/2];
    uint8_t reference[1920*720*3/2];
    uint32_t ids[blocks];
    uint32_t changed[blocks];
    uint8_t output[blocks*8];
};
static_assert(sizeof(RgbChannel) == 5529672, "shared RGB channel layout changed");

/* Contiguous atlas rows needed by a sorted range of 4x4 block IDs. Y has
 * four rows per block row. Chroma has two, plus one filtered row on either
 * side where it exists. Each atlas row contains both U and V halves. */
struct RgbRows {
    static constexpr size_t width = 1920;
    static constexpr size_t height = 720;
    static constexpr size_t blocks_w = width / 4;

    explicit RgbRows(unsigned first_id, unsigned last_id)
    {
        const size_t first_block_row = first_id / blocks_w;
        const size_t last_block_row = last_id / blocks_w;
        const size_t first_y_row = first_block_row * 4;
        const size_t last_y_row = last_block_row * 4 + 3;
        y_offset = first_y_row * width;
        y_bytes = (last_y_row - first_y_row + 1) * width;

        const size_t first_uv_row = first_block_row ? first_block_row * 2 - 1 : 0;
        const size_t wanted_last_uv_row = last_block_row * 2 + 2;
        const size_t last_uv_row = wanted_last_uv_row < height / 2 ? wanted_last_uv_row : height / 2 - 1;
        uv_offset = width * height + first_uv_row * width;
        uv_bytes = (last_uv_row - first_uv_row + 1) * width;
    }

    size_t y_offset = 0, y_bytes = 0, uv_offset = 0, uv_bytes = 0;
};
}
