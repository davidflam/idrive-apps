// SPDX-License-Identifier: GPL-3.0-or-later
#include "hybrid_pack.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <linux/memfd.h>

using namespace crs;

static bool fake_ready(RgbChannel *job)
{
    constexpr uint32_t stride = 2048, rows = 1080;
#ifdef SYS_memfd_create
    const int fd = (int)syscall(SYS_memfd_create, "test-rgb-dma", MFD_CLOEXEC);
#else
    const int fd = -1;
#endif
    if (fd < 0 || ftruncate(fd, (off_t)stride * rows) != 0) {
        if (fd >= 0)
            close(fd);
        return send(1, "R", 1, MSG_NOSIGNAL) == 1;
    }
    job->capabilities |= RgbChannel::DmaBufInput;
    job->dma_stride = stride;
    job->dma_size = stride * rows;
    char byte = 'R';
    iovec payload{&byte, 1};
    char control[CMSG_SPACE(sizeof(int))]{};
    msghdr message{};
    message.msg_iov = &payload;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof control;
    cmsghdr *header = CMSG_FIRSTHDR(&message);
    header->cmsg_level = SOL_SOCKET;
    header->cmsg_type = SCM_RIGHTS;
    header->cmsg_len = CMSG_LEN(sizeof(int));
    std::memcpy(CMSG_DATA(header), &fd, sizeof fd);
    const bool sent = sendmsg(1, &message, MSG_NOSIGNAL) == 1;
    close(fd);
    return sent;
}

// The test binary doubles as a worker that corrupts its third result, or
// hangs on it (CRS_FAKE_RGB_HANG). Not by the job's size: the cost model
// picks that by the time the CPU took.
static int fake_worker()
{
    const char *home = std::getenv("HOME"), *cache = std::getenv("XDG_CACHE_HOME");
    if (!!home != !!cache || (home && (std::strcmp(home, "/run/cluster-render/gpu-cache") ||
                                      std::strcmp(cache, "/run/cluster-render/gpu-cache"))))
        return 19;
    auto *job = static_cast<RgbChannel *>(mmap(nullptr, sizeof(RgbChannel), PROT_READ|PROT_WRITE, MAP_SHARED, 0, 0));
    if (job == MAP_FAILED)
        return 1;
    job->capabilities |= RgbChannel::FusedDetection;
    if (!fake_ready(job))
        return 1;
    char c;
    for (unsigned i = 0; recv(1, &c, 1, 0) == 1 && c == 'P'; ++i) {
        if (job->count == 1 || (i == 2 && std::getenv("CRS_FAKE_RGB_HANG"))) {
            sleep(3);
            return 1;
        }
        std::vector<uint8_t> ref(RgbChannel::blocks*8);
        crk::pack_blocks(job->atlas, 1920, 720, ref.data(), 3);
        for (unsigned j = 0; j < job->count; ++j)
            memcpy(job->output + j*8, ref.data() + job->ids[j]*8, 8);
        if (job->detect_changes) {
            job->changed_count = 0;
            for (unsigned j = 0; j < job->count; ++j) {
                const auto id = job->ids[j];
                job->changed[j] = crk::block_differs(job->atlas, job->reference, 1920, 720, id%480, id/480);
                if (i == 2 && j == 1)
                    job->changed[j] ^= 1;
                job->changed_count += job->changed[j];
            }
        } else if (i == 2)
            job->output[0] ^= 1;
        if (send(1, "D", 1, MSG_NOSIGNAL) != 1)
            break;
    }
    return 0;
}

static std::string startup_worker(bool fail_once, std::string *folder)
{
    char name[] = "/tmp/cluster-rgb-test.XXXXXX";
    const char *dir = mkdtemp(name);
    assert(dir);
    *folder = dir;
    char self[4096];
    const ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
    assert(n > 0 && size_t(n) < sizeof self);
    self[n] = 0;
    const std::string script = *folder + "/worker";
    FILE *file = std::fopen(script.c_str(), "w");
    assert(file);
    std::fprintf(file, "#!/bin/sh\n");
    if (fail_once) {
        std::fprintf(file, "if (set -C; : > '%s/started') 2>/dev/null; then exit 23; fi\n", folder->c_str());
        std::fprintf(file, "export CRS_FAKE_RGB_WORKER=1\nexec '%s'\n", self);
    } else {
        std::fprintf(file, "printf x >> '%s/starts'\n", folder->c_str());
        std::fprintf(file, "exit 23\n");
    }
    assert(std::fclose(file) == 0 && chmod(script.c_str(), 0700) == 0);
    return script;
}

static std::string counted_worker(std::string *folder)
{
    char name[] = "/tmp/cluster-rgb-test.XXXXXX";
    const char *dir = mkdtemp(name);
    assert(dir);
    *folder = dir;
    char self[4096];
    const ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
    assert(n > 0 && size_t(n) < sizeof self);
    self[n] = 0;
    const std::string script = *folder + "/worker";
    FILE *file = std::fopen(script.c_str(), "w");
    assert(file);
    std::fprintf(file, "#!/bin/sh\nprintf x >> '%s/starts'\n", folder->c_str());
    std::fprintf(file, "export CRS_FAKE_RGB_WORKER=1 CRS_FAKE_RGB_HANG=1\nexec '%s'\n", self);
    assert(std::fclose(file) == 0 && chmod(script.c_str(), 0700) == 0);
    return script;
}

static void remove_startup_worker(const std::string &script, const std::string &folder)
{
    unlink(script.c_str());
    unlink((folder + "/started").c_str());
    unlink((folder + "/starts").c_str());
    rmdir(folder.c_str());
}

static void policy_test()
{
    PackCost cost;
    assert(cost.choose(8191).gpu == 0);
    const int short_wait = cost.wait_ms(8192, 204800, 0);
    assert(short_wait >= 12 && short_wait < cost.wait_ms(80000, 2073600, 0));
    assert(cost.wait_ms(8192, 204800, 5000) == short_wait - 5);
    assert(cost.wait_ms(86400, 2073600, 40000) == 0);
    std::vector<uint32_t> dense(16384), sparse(16384);
    for (unsigned i = 0; i < dense.size(); ++i) {
        dense[i] = i;
        sparse[i] = i*5;
    }
    assert(cost.choose(16384, dense.data()).predicted_us < cost.choose(16384, sparse.data()).predicted_us);
    for (unsigned j = 0; j < 3; ++j) {
        const auto choice = cost.choose(24000);
        assert(choice.probe && choice.gpu == (j ? 12000u : 24000u));
        cost.complete(24000, choice.gpu, j < 2, 1800, 24000, 26000);
    }
    // The old policy could stay on the CPU forever after two slow jobs.
    for (unsigned j = 0; j < 47; ++j) {
        assert(cost.choose(12000).gpu == 0);
        cost.cpu(12000, 2400);
    }
    assert(cost.choose(12000).probe && cost.choose(12000).gpu == 6000);
    cost.complete(12000, 6000, false, 2000, 3000, 4000);
    assert(!cost.choose(12000).probe);
    PackCost fast;
    for (unsigned j = 0; j < 4; ++j)
        fast.complete(40000, 20000, j < 2, j < 2 ? 22000 : 13000, 5400, j < 2 ? 23000 : 14500);
    const auto best = fast.choose(40000);
    assert(!best.probe && best.gpu > 0 && best.gpu < 40000 && best.predicted_us < best.cpu_us);
    // A consistently fast GPU fills both alternating worker slots, while a
    // larger frame leaves useful CPU work to overlap with the GPU.
    for (unsigned j = 0; j < 12; ++j)
        fast.complete(40000, 20000, false, 22000, 1500, 22500);
    assert(fast.choose(40000).gpu == PackCost::max_gpu_blocks);
    assert(fast.choose(86400).gpu <= PackCost::max_gpu_blocks);
    const RgbRows all(0, 86399), top(0, 479), bottom(85920, 86399), middle(480, 959);
    assert(all.y_bytes + all.uv_bytes == 2073600);
    assert(top.y_offset == 0 && top.uv_bytes == 3*1920);
    assert(bottom.uv_offset + bottom.uv_bytes == 2073600 && bottom.uv_bytes == 3*1920);
    assert(middle.y_bytes == 4*1920 && middle.uv_bytes == 4*1920);
}

int main(int argc, char **argv)
{
    if (argc == 1 && (std::string(argv[0]) == "/proc/self/exe" || std::getenv("CRS_FAKE_RGB_WORKER")))
        return fake_worker();
    policy_test();
    RgbProcess bad;
    assert(!bad.start("/nonexistent/cluster-rgb-worker") && bad.failed());
    std::string exit_folder;
    const std::string exit_worker = startup_worker(false, &exit_folder);
    RgbProcess exited;
    assert(exited.start(exit_worker));
    for (int i = 0; i < 500 && !exited.failed(); ++i) {
        assert(!exited.ready());
        usleep(10000);
    }
    assert(exited.failed() && exited.failure().find("status 23") != std::string::npos);
    remove_startup_worker(exit_worker, exit_folder);
    RgbProcess slow;
    assert(slow.start("/proc/self/exe"));
    RgbChannel *job = nullptr;
    for (int i = 0; i < 500 && !(job = slow.ready()); ++i)
        usleep(10000);
    assert(job);
    assert((job->capabilities & RgbChannel::DmaBufInput) && job->dma_active);
    job->count = 1;
    assert(slow.submit() && !slow.finish(10) && slow.failed() && slow.timed_out() && !slow.ready());

    const bool mesa = argc == 2;
    if (mesa) {
        RgbProcess worker;
        assert(worker.start(argv[1]));
        RgbChannel *channel = nullptr;
        for (int i = 0; i < 2000 && !(channel = worker.ready()); ++i)
            usleep(10000);
        assert(channel);
        assert(channel->capabilities & RgbChannel::FusedDetection);
        for (unsigned i = 0; i < sizeof channel->atlas; ++i)
            channel->atlas[i] = (i * 37 + (i >> 7)) & 255;
        std::vector<uint8_t> expected(RgbChannel::blocks*8);
        crk::pack_blocks(channel->atlas, 1920, 720, expected.data(), 3);
        for (unsigned i = 0; i < RgbChannel::blocks; ++i)
            channel->ids[i] = i;
        // Tail chunks, slot reuse, and stale telemetry on unmeasured jobs.
        for (unsigned n : {16384u, 16385u, 32769u, 86400u}) {
            channel->count = n;
            // The test worker backs the DMA sampler with a regular RGBA
            // texture, exercising byteAt() without requiring a DRM device.
            const bool synthetic = !(channel->capabilities & RgbChannel::DmaBufInput) && n == 16385;
            channel->dma_active = synthetic ? RgbChannel::DmaSynthetic : RgbChannel::DmaDisabled;
            channel->measure_gpu = n % 2;
            channel->gpu_ns = 123;
            std::memset(channel->output, 0xa5, n*8);
            assert(worker.submit() && worker.finish(channel->dma_active == RgbChannel::DmaSynthetic ? 10000 : 2000));
            const bool async = channel->capabilities & RgbChannel::AsyncPipeline;
            assert(channel->chunks == (async ? (n+8191)/8192 : 1));
            assert(channel->measure_gpu || !channel->gpu_ns);
            assert(channel->dma_used == unsigned(synthetic ? RgbChannel::DmaSynthetic
                                                           : RgbChannel::DmaDisabled));
            assert(!std::memcmp(channel->output, expected.data(), n*8));
        }
        if (!(channel->capabilities & RgbChannel::DmaBufWorkerMap)) {
            // A driver can lose worker-side mapping at runtime. The same job
            // falls back to staged shared memory and the process stays usable.
            channel->count = 16384;
            channel->dma_active = RgbChannel::DmaWorkerMap;
            std::memset(channel->output, 0xa5, channel->count*8);
            assert(worker.submit() && worker.finish(2000));
            assert(channel->dma_active == RgbChannel::DmaDisabled);
            assert(channel->dma_used == RgbChannel::DmaDisabled);
            assert(!std::memcmp(channel->output, expected.data(), channel->count*8));
            std::memset(channel->output, 0xa5, channel->count*8);
            assert(worker.submit() && worker.finish(2000));
            assert(!std::memcmp(channel->output, expected.data(), channel->count*8));
        }
        channel->dma_active = RgbChannel::DmaDisabled;
        // Include both image boundaries and the filter taps shared with
        // adjacent 4x4 blocks, in both halves of the UV plane.
        std::memcpy(channel->reference, channel->atlas, sizeof channel->atlas);
        for (unsigned k : {0u, 1919u, 1920*720-1u, 1920*720+2u, 1920*721+960u,
                           1920*722+4u, 1920*723+959u, 1920*1080-1u})
            channel->reference[k] ^= 17;
        channel->detect_changes = 1;
        channel->count = RgbChannel::blocks;
        assert(worker.submit() && worker.finish(2000));
        unsigned total = 0;
        for (unsigned i = 0; i < RgbChannel::blocks; ++i) {
            const bool changed = crk::block_differs(channel->atlas, channel->reference, 1920, 720, i%480, i/480);
            assert(channel->changed[i] == unsigned(changed));
            total += changed;
            if (changed)
                assert(!std::memcmp(channel->output + i*8, expected.data() + i*8, 8));
        }
        assert(total > 8 && total == channel->changed_count);
    }
    HybridPack hybrid(mesa ? argv[1] : "/proc/self/exe", 2000);
    std::vector<uint8_t> atlas(1920*720*3/2), mask(RgbChannel::blocks);
    std::vector<uint8_t> out(mask.size()*8, 77), ref(out);
    if (!mesa) {
        // A startup failure gets one retry. A second failure leaves the
        // worker off even when more large updates arrive.
        std::string bounded_folder;
        const std::string bounded_path = startup_worker(false, &bounded_folder);
        HybridPack bounded_retry(bounded_path, 2000);
        std::fill_n(mask.begin(), 16384, 1);
        for (unsigned retry = 0; retry < 250; ++retry) {
            assert(!bounded_retry.pack(atlas.data(), mask, 16384, out, nullptr));
            usleep(10000);
        }
        struct stat starts{};
        assert(stat((bounded_folder + "/starts").c_str(), &starts) == 0 && starts.st_size == 2);
        remove_startup_worker(bounded_path, bounded_folder);

        std::string startup_folder;
        const std::string startup_path = startup_worker(true, &startup_folder);
        HybridPack startup_retry(startup_path, 2000);
        std::fill_n(mask.begin(), 16384, 1);
        crk::pack_marked(atlas.data(), 1920, 720, mask.data(), ref.data(), 3);
        bool started = false;
        for (unsigned retry = 0; retry < 400 && !started; ++retry) {
            started = startup_retry.pack(atlas.data(), mask, 16384, out, nullptr);
            if (!started)
                usleep(10000);
        }
        assert(started && out == ref);
        remove_startup_worker(startup_path, startup_folder);

        std::string restart_folder;
        const std::string restart_path = counted_worker(&restart_folder);
        HybridPack restart(restart_path, 250);
        std::fill_n(mask.begin(), 16384, 1);
        crk::pack_marked(atlas.data(), 1920, 720, mask.data(), ref.data(), 3);
        // Each fake worker hangs on its third result. The circuit breaker
        // repairs that interval on CPU and restarts repeatedly after a short
        // test delay, without ever trusting stale shared output.
        unsigned restart_count = 0;
        for (unsigned j = 0; j < 400 && restart_count < 4; ++j) {
            std::fill(out.begin(), out.end(), 77);
            if (!restart.pack(atlas.data(), mask, 16384, out, nullptr))
                crk::pack_marked(atlas.data(), 1920, 720, mask.data(), out.data(), 3);
            assert(out == ref);
            struct stat state{};
            if (stat((restart_folder + "/starts").c_str(), &state) == 0)
                restart_count = state.st_size;
            usleep(10000);
        }
        assert(restart_count >= 4);
        remove_startup_worker(restart_path, restart_folder);
    }
    {
        HybridPack detector(mesa ? argv[1] : "/proc/self/exe", 2000);
        std::fill(mask.begin(), mask.end(), 1);
        crk::pack_blocks(atlas.data(), 1920, 720, out.data(), 3);
        for (unsigned pass = 0; pass < 3; ++pass) {
            bool captured = false;
            for (unsigned retry = 0; retry < 2000 && !captured; ++retry) {
                captured = detector.capture_reference(atlas.data());
                if (!captured)
                    usleep(10000);
            }
            assert(captured);
            for (unsigned i = pass; i < atlas.size(); i += 197)
                atlas[i] ^= 123;
            crk::pack_blocks(atlas.data(), 1920, 720, ref.data(), 3);
            assert(detector.pack(atlas.data(), mask, mask.size(), out, nullptr, captured));
            assert(out == ref);
        }
        // The fake worker corrupts a live change flag. CPU repairs the
        // assigned interval and stops using the untrusted worker.
        if (!mesa)
            assert(!detector.pack(atlas.data(), mask, mask.size(), out, nullptr));
        std::fill(out.begin(), out.end(), 77);
        ref = out;
    }
    unsigned seed = 192;
    for (unsigned pass = 0; pass < 4; ++pass) {
        for (auto &a : atlas) {
            seed = seed*1664525u + 1013904223u;
            a = seed >> 24;
        }
        for (unsigned j = 0; j < mask.size(); ++j)
            mask[j] = pass == 3 ? 1 : j % 5 == 0 || j == 1 ? 0 : j % 9 == 0 ? 2 : 1;
        const unsigned changed = std::count(mask.begin(), mask.end(), 1);
        crk::pack_marked(atlas.data(), 1920, 720, mask.data(), ref.data(), 3);
        const auto before = out;
        bool done = false;
        for (unsigned retry = 0; retry < (pass ? 1u : 2000u); ++retry) {
            done = hybrid.pack(atlas.data(), mask, changed, out, nullptr);
            if (done)
                break;
            usleep(10000);
        }
        // Pass 2 of the fake worker is corrupt. The CPU repairs the
        // uncommitted interval and the next call bypasses the worker.
        if (pass == 3 && !mesa) {
            assert(!done && out == before);
            continue;
        }
        assert(done && out == ref);
        if (pass == 1) {
            std::fill(mask.begin(), mask.end(), 0);
            mask[0] = 1;
            assert(!hybrid.pack(atlas.data(), mask, 1, out, nullptr) && out == ref);
        }
    }
    puts("hybrid_pack_test: ok");
}
