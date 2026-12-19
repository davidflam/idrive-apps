// SPDX-License-Identifier: GPL-3.0-or-later
/* Isolated persistent RGB compute worker. The renderer owns the shared
 * channel until submit(), then waits for the worker's completion before
 * reading it again. */
#ifndef CRS_RGB_PROCESS_H
#define CRS_RGB_PROCESS_H

#include <stdint.h>
#include <sys/types.h>

#include <string>

#include "rgb_channel.h"

namespace crs {

class RgbProcess {
public:
    RgbProcess() = default;
    ~RgbProcess();

    RgbProcess(const RgbProcess &) = delete;
    RgbProcess &operator=(const RgbProcess &) = delete;

    bool start(const std::string &absolute_path);
    /* Nonblocking. Returns the channel once the worker has warmed up. */
    RgbChannel *ready();
    bool submit();
    // Stage only the rows a GPU interval can read. Returns true when they
    // went directly into the worker's DMA-BUF texture, false for memfd.
    bool stage(const uint8_t *atlas, const RgbRows &rows);
    /* Wait at most timeout_ms for one submitted job. */
    bool finish(int timeout_ms);
    void stop();
    bool timed_out() const { return timed_out_; }
    bool failed() const { return failed_; }
    const std::string &failure() const { return failure_; }

private:
    enum State { Stopped, Starting, Ready, InFlight, Failed };

    bool receive(char expected, int timeout_ms);
    bool receive_ready();
    void disable_parent_dma(const char *stage, int error);
    bool child_exited();
    std::string child_failure(const char *fallback);
    void fail(const char *why);
    void release(bool terminate);

    pid_t pid_ = -1;
    int socket_ = -1;
    RgbChannel *channel_ = nullptr;
    int dma_fd_ = -1;
    uint8_t *dma_ = nullptr;
    size_t dma_size_ = 0;
    int64_t started_ms_ = 0;
    std::string failure_;
    State state_ = Stopped;
    bool failed_ = false, timed_out_ = false;
};

}  // namespace crs

#endif
