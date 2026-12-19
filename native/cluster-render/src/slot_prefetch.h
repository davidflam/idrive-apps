// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "yuv_atlas.h"
#include "map_denoise.h"
#include "thread_name.h"
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace crs {

// One speculative atlas per native layer. Only the compositor thread
// starts and consumes jobs. The helper never releases a producer slot,
// changes the displayed reference or calls the scene API.
class SlotPrefetch {
public:
    SlotPrefetch(size_t bytes, unsigned bits)
        : pixels_(bytes), bytes_(bytes), bits_(bits), worker_([this] { loop(); }) {}

    ~SlotPrefetch()
    {
        {
            std::lock_guard<std::mutex> lock(mu_);
            stop_ = true;
        }
        changed_.notify_one();
        worker_.join();
    }

    bool start(std::shared_ptr<uint32_t> busy, const uint8_t *src)
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (owner_)
            return false;
        owner_ = std::move(busy);
        input_ = src;
        changed_.notify_one();
        return true;
    }

    // Drain even a superseded copy before the slot can be recycled.
    bool take(const uint32_t *busy, const uint8_t *src, std::vector<uint8_t> &front, bool &ready,
              map_denoise::Changes *changes = nullptr)
    {
        std::unique_lock<std::mutex> lock(mu_);
        if (!owner_)
            return false;
        ready = !input_;
        changed_.wait(lock, [this] { return !input_; });
        const bool hit = owner_.get() == busy && source_ == src;
        if (hit) {
            if (changes)
                changes->replace(front.data(), pixels_.data(), 0, true);
            pixels_.swap(front);
        }
        owner_.reset();
        return hit;
    }

private:
    void loop()
    {
        crk::name_thread("map-prefetch");
        std::unique_lock<std::mutex> lock(mu_);
        for (;;) {
            changed_.wait(lock, [this] { return stop_ || input_; });
            if (stop_)
                return;
            source_ = input_;
            lock.unlock();
            pixels_.resize(bytes_);
            crk::round_levels(pixels_.data(), source_, pixels_.size(), bits_);
            lock.lock();
            input_ = nullptr;
            changed_.notify_one();
        }
    }

    std::mutex mu_;
    std::condition_variable changed_;
    std::shared_ptr<uint32_t> owner_;
    const uint8_t *input_ = nullptr, *source_ = nullptr;
    bool stop_ = false;
    std::vector<uint8_t> pixels_;
    const size_t bytes_;
    const unsigned bits_;
    std::thread worker_;
};

}
