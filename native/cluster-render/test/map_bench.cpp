// SPDX-License-Identifier: GPL-3.0-or-later
// Native panel simulation. Only the decoded input and the RAMSES endpoint
// are synthetic. No sleeping, dropped offers or extrapolation from a still.
#include "video_layer.h"
#include "fake_graph.h"
#include "yuv_atlas.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <numeric>

namespace {
using namespace crs;
using Bytes = std::vector<uint8_t>;
constexpr int W = 1920, H = 720, fps = 25, tick = 1000 / fps;
constexpr int rate = 5500 * 1024, reserve = rate / 10, warm = 12;
struct Scene {
    const char *name;
    int dx, dy;
    double radians;
    bool dense;
    bool night = false;
};

// Fixed-point sampling of streets, parcels, label strokes and a route.
// The stress case adds low-amplitude, frame-dependent decoder residuals.
void synthesize(Bytes &a, const Scene &s, int t, int noise)
{
    const int c = std::lround(256 * std::cos(t * s.radians));
    const int d = std::lround(256 * std::sin(t * s.radians));
    unsigned seed = (s.night ? 81231u : 12345u) + t;
    for (int y = 0; y < H; ++y) {
        int u = 256 * (2048 + t * s.dx) - W/2 * c - (y-H/2) * d;
        int v = 256 * (2048 + t * s.dy) - W/2 * d + (y-H/2) * c;
        for (int x = 0; x < W; ++x, u += c, v += d) {
            const int i = u >> 8, j = v >> 8;
            const int z = i + j/3;
            const int bx = z & (s.dense ? 127 : 255), by = j & (s.dense ? 63 : 127);
            const bool park = ((z / 256 + 3 * (j / 128)) % 7) == 0;
            const bool road = bx < 9 || by < 7;
            const bool line = bx == 9 || by == 7;
            const bool label = by >= 16 && by < 27 && bx >= 24 && bx < 78 &&
                               (bx % 7 < 2 || by % 5 == 1);
            const int dist = std::abs(2*i - 3*j + 2048);
            const bool route = dist < 22;
            const int day = route ? 105 : label ? 52 : road ? 246 : line ? 162 : park ? 188 : 218;
            const int luma = s.night ? (route ? 154 : label ? 224 : road ? 81 : line ? 112 : park ? 49 : 33) : day;
            seed = seed * 1664525 + 1013904223;
            a[y*W+x] = luma + (noise ? int(seed >> 29) - 4 : 0);
            if (!(x & 1) && !(y & 1)) {
                const int at = (H+y/2)*W + x/2;
                a[at] = route ? 201 : park && !road ? 108 : 128;
                a[at+W/2] = route ? 98 : park && !road ? 111 : 128;
                if (noise > 1) {
                    a[at] += int((seed >> 18) & 3)-2;
                    a[at+W/2] += int((seed >> 12) & 3)-2;
                }
            }
        }
    }
    if (noise == 3) // match the producer's default tex_level_bits
        crk::round_levels(a.data(), a.data(), a.size(), 2);
    // Alternating, block-aligned high-contrast centre marker. A successful
    // flush of a stale frame must not count as a new update.
    for (int y = H/2; y < H/2 + 16; ++y)
        std::fill_n(&a[y*W+W/2], 16, t % 2 ? 15 : 242);
}

// Check every block against the scalar encode of the atlas actually
// admitted by the planner. Low-contrast chroma can settle separately from
// luma. Check the moving marker's luma independently and measure sampled
// RGB against the original input. At rest require the entire original.
struct Quality {
    uint64_t squared = 0, samples = 0;
    double psnr() const
    {
        return squared ? 10*std::log10(255.*255*samples/squared) : HUGE_VAL;
    }
};

bool matches(const FakeGraph &g, const Bytes &src, const uint8_t *shown, Quality *motion)
{
    if (motion) {
        for (int y = H/2; y < H/2 + 16; ++y)
            if (std::memcmp(shown+y*W+W/2, &src[y*W+W/2], 16))
                return false;
    }
    Bytes ref(W*H/2);
    crk::pack_blocks_scalar(shown, W, H, ref.data());
    for (const auto &quad : g.shown.quads) {
        const auto &q = quad.second;
        const float layout = q.uniforms.at("u_indexed")[0];
        const bool indexed = layout != 0;
        const auto &buf = g.shown.buffers.at(q.textures.at("u_image")).px;
        const size_t count = ref.size()/8;
        for (size_t i = 0; i < count; ++i) {
            size_t pos = 2*i;
            if (layout == 3) {
                const size_t entry = (i/960 * 240 + i%480/2)*2;
                const size_t square = buf[entry] + 256*buf[entry+1];
                if (square >= 33*480)
                    return false;
                pos = 12*3840 + 8*square + 4*(i/480%2) + 2*(i%2);
            } else if (layout == 2) {
                const size_t entry = (i/2)*2;
                const size_t pair = buf[entry] + 256*buf[entry+1];
                if (pair >= 22*960)
                    return false;
                pos = 23*3840 + 4*pair + 2*(i%2);
            }
            const size_t off = indexed ? W*H/8 + 8*(buf[pos] + 256*buf[pos+1]) : 8*i;
            if (off+8 > buf.size())
                return false;
            if (std::memcmp(&buf[off], &ref[i*8], 8)) {
                std::fprintf(stderr, "mismatched block %zu (%s)\n", i, indexed ? "indexed" : "direct");
                return false;
            }
            if (motion && !(i % 53)) {
                const unsigned x = i % (W/4), y = i / (W/4);
                uint8_t original[8];
                crk::pack_block_rect(src.data(), W, H, x, y, x+1, y+1, original);
                motion->samples += 16*3;
                if (!std::memcmp(&buf[off], original, 8))
                    continue;
                for (unsigned j = 0; j < 16; ++j) {
                    uint8_t actual[3], expected[3];
                    crk::block_rgb(&buf[off], 4, j%4, j/4, actual);
                    crk::block_rgb(original, 4, j%4, j/4, expected);
                    for (int k = 0; k < 3; ++k) {
                        const int delta = int(actual[k])-expected[k];
                        motion->squared += delta*delta;
                    }
                }
            }
        }
        return true;
    }
    return false;
}

bool run(const Scene &s, int noise = 0, int frames = 120)
{
    FakeGraph graph;
    crk::UploadPacer pacer(rate, 250);
    VideoParams p;
    p.w = W;
    p.h = H;
    p.fps = fps;
    p.level_bits = 0;
    p.always_packed = p.map_updates = p.native_detail = p.stats = true;
    int64_t now = 50000;
    VideoLayer layer(1, 0, 1, pacer, 1, 2, p, now, true, true);
    std::string error;
    if (!layer.attach(&graph, now, &error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return false;
    }
    layer.arrange(true, 0);
    Bytes atlas(W*H*3/2);
    std::vector<double> work, total;
    VideoLayer::Timing start;
    uint64_t bytes = 0;
    int presented = 0;
    Quality quality;
    bool valid = true;
    using Clock = std::chrono::steady_clock;
    for (int t = 0; t < warm + frames + 1200 / tick; ++t, now += tick) {
        const bool moving = t < warm + frames;
        if (moving)
            synthesize(atlas, s, t, noise);
        if (t == warm)
            start = layer.timing();
        const auto before = graph.flushed_bytes;
        pacer.ready(now);
        pacer.spend(reserve/fps);
        const auto begin = Clock::now();
        if (moving)
            layer.offer(atlas.data(), now);
        const auto status = layer.stage(now);
        if (status == Stage::Failed)
            return false;
        if (status == Stage::Wrote)
            layer.committed(graph.flush(t+1), now);
        const double ms = std::chrono::duration<double, std::milli>(Clock::now()-begin).count();
        if (t >= warm && moving) {
            work.push_back(ms);
            bytes += graph.flushed_bytes - before;
            total.push_back(ms + 1000.*(graph.flushed_bytes - before)/(rate-reserve));
            if (status == Stage::Wrote) {
                ++presented;
                if (!matches(graph, atlas, layer.taken(), &quality)) {
                    std::fprintf(stderr, "%s frame %d failed\n", s.name, t);
                    valid = false;
                }
            }
        }
        if (t == warm + frames - 1) {
            const auto &end = layer.timing();
            std::printf("%-12s plan %.2f pack %.2f index %.2f ms ", s.name,
                        (end.plan-start.plan)/(1000.*frames), (end.pack-start.pack)/(1000.*frames),
                        (end.index-start.index)/(1000.*frames));
        }
    }
    const bool settled = matches(graph, atlas, atlas.data(), nullptr);
    std::printf("motion %s settled %s ", valid ? "ok" : "FAIL", settled ? "ok" : "FAIL");
    valid &= settled && quality.samples && quality.psnr() >= 32;
    std::sort(work.begin(), work.end());
    std::sort(total.begin(), total.end());
    std::printf("combined p95 %.2f p99 %.2f ms, over %d/%d, ", total[(frames*95+99)/100-1],
                total[(frames*99+99)/100-1], int(total.end()-std::upper_bound(total.begin(), total.end(), tick)), frames);
    const double cpu = std::accumulate(work.begin(), work.end(), 0.)/frames;
    const double updates = std::max(1, presented);
    const double transfer = 1000.*bytes/updates/(rate-reserve);
    // Count every offer against the host CPU. Require room for the transfer
    // even without any overlap, in addition to passing the live byte pacer.
    const double hz = std::min(double(fps)*presented/frames, 1000./(cpu*frames/updates + transfer));
    std::printf("PSNR %.1f dB work %.2f p95 %.2f ms, %.1f KiB/update, %.2f ms wire, %d/%d, %.2f fps, pixels %s\n",
                quality.psnr(), cpu, work[frames*95/100-1], bytes/1024./updates, transfer,
                presented, frames, hz, valid ? "ok" : "FAIL");
    return valid && presented == frames && cpu + transfer <= tick;
}
} // namespace

int main(int argc, char **argv)
{
    const Scene dense{"city-turn", 3, 2, .018, true};
    if (argc == 2 && !std::strcmp(argv[1], "--soak"))
        return run({"rounded", 3, 2, .018, true}, 3, 60*fps) ? 0 : 1;
    if (argc == 2 && !std::strcmp(argv[1], "--extra")) {
        bool ok = run({"reverse", -3, 4, -.021, true}, 3);
        ok &= run({"night", 4, -2, -.014, true, true}, 2);
        ok &= run({"night-fast", -5, 3, .029, true, true}, 3);
        return ok ? 0 : 1;
    }
    if (argc != 1) {
        std::fprintf(stderr, "usage: %s [--soak|--extra]\n", argv[0]);
        return 2;
    }
    bool ok = run({"pan", 2, 1, 0, false});
    ok &= run({"turn", 1, 2, .008, false});
    ok &= run(dense);
    ok &= run({"residuals", 3, 2, .018, true}, 1);
    ok &= run({"chroma", 3, 2, .018, true}, 2);
    ok &= run({"rounded", 3, 2, .018, true}, 3);
    return ok ? 0 : 1;
}
