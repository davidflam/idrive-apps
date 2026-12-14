// SPDX-License-Identifier: GPL-3.0-or-later
#include "hybrid_pack.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

using namespace crs;

// The test binary doubles as a worker that corrupts its third result.
static int fake_worker()
{
    auto *job = static_cast<RgbChannel *>(mmap(nullptr, sizeof(RgbChannel), PROT_READ|PROT_WRITE, MAP_SHARED, 0, 0));
    if (job == MAP_FAILED || send(1, "R", 1, MSG_NOSIGNAL) != 1)
        return 1;
    char c;
    for (unsigned i = 0; recv(1, &c, 1, 0) == 1 && c == 'P'; ++i) {
        if (job->count == 1) {
            sleep(3);
            return 1;
        }
        std::vector<uint8_t> ref(RgbChannel::blocks*8);
        crk::pack_blocks(job->atlas, 1920, 720, ref.data(), 3);
        for (unsigned j = 0; j < job->count; ++j)
            memcpy(job->output + j*8, ref.data() + job->ids[j]*8, 8);
        if (i == 2)
            job->output[0] ^= 1;
        if (send(1, "D", 1, MSG_NOSIGNAL) != 1)
            break;
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 1 && std::string(argv[0]) == "/proc/self/exe")
        return fake_worker();
    RgbProcess bad;
    assert(!bad.start("/nonexistent/cluster-rgb-worker") && bad.failed());
    RgbProcess slow;
    assert(slow.start("/proc/self/exe"));
    RgbChannel *job = nullptr;
    for (int i = 0; i < 500 && !(job = slow.ready()); ++i)
        usleep(10000);
    assert(job);
    job->count = 1;
    assert(slow.submit() && !slow.finish(10) && slow.failed() && !slow.ready());

    const bool mesa = argc == 2;
    HybridPack hybrid(mesa ? argv[1] : "/proc/self/exe", 2000);
    std::vector<uint8_t> atlas(1920*720*3/2), mask(RgbChannel::blocks);
    std::vector<uint8_t> out(mask.size()*8, 77), ref(out);
    unsigned seed = 192;
    for (unsigned pass = 0; pass < 4; ++pass) {
        for (auto &a : atlas) {
            seed = seed*1664525u + 1013904223u;
            a = seed >> 24;
        }
        for (unsigned j = 0; j < mask.size(); ++j)
            mask[j] = pass == 3 ? 1 : j % 5 == 0 ? 0 : j % 9 == 0 ? 2 : 1;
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
        if (pass >= 2 && !mesa) {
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
