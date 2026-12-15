// SPDX-License-Identifier: GPL-3.0-or-later
// Native panel simulation with generated maps or decoded NV12 video.
// The RAMSES endpoint and frame clock are simulated.
#include "video_layer.h"
#include "fake_graph.h"
#include "yuv_atlas.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <numeric>
#include <iostream>

namespace {
using namespace crs;
using Bytes = std::vector<uint8_t>;
constexpr int W = 1920, H = 720;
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
bool masked(size_t i);

struct Quality {
    bool visible_only = false, marker = true;
    uint64_t squared = 0, samples = 0;
    double psnr() const
    {
        return squared ? 10*std::log10(255.*255*samples/squared) : HUGE_VAL;
    }
};

bool matches(const FakeGraph &g, const Bytes &src, const uint8_t *shown, Quality *motion)
{
    if (motion && motion->marker) {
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
            if (motion && !(i % 53) && (!motion->visible_only || !masked(i))) {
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

// dashboard.js COVER after panel_cover's native inset. The 39 separate
// spans in the producer coalesce to these 11 rectangles (387344 pixels).
const crk::PixelRect cover[] = {
    {0,0,88,112}, {104,0,112,52}, {232,0,124,20}, {784,0,28,64}, {828,0,288,92},
    {1612,0,140,28}, {1768,0,76,72}, {1860,0,60,124}, {208,140,308,364},
    {1404,140,308,364}, {0,668,1920,52}
};

bool masked(size_t i)
{
    const unsigned x = i % (W/4) * 4, y = i / (W/4) * 4;
    for (auto r : cover)
        if (x >= r.x && x < r.x+r.w && y >= r.y && y < r.y+r.h)
            return true;
    return false;
}

void mask_panel(Bytes &a)
{
    for (auto r : cover) {
        for (unsigned y = r.y; y < r.y+r.h; ++y)
            std::fill_n(&a[y*W+r.x], r.w, 0);
        for (unsigned y = r.y/2; y < (r.y+r.h)/2; ++y)
            for (int x : {0, W/2})
                std::fill_n(&a[(H+y)*W+x+r.x/2], r.w/2, 128);
    }
}

struct Profile {
    // Spatial thresholds out of 256, patch side and active band in pixels.
    int active, size, height, wide, quiet, detail;
};

void texture(Bytes &a, const Profile &p, int t)
{
    // Decoder residuals on a subset of the map. Use a
    // fixed spatial seed and vary the residual independently per frame.
    static const Bytes background = [] {
        Bytes base(W*H*3/2);
        synthesize(base, {"static", 0, 0, 0, true}, 0, 0);
        return base;
    }();
    unsigned seed = 8191u*t;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            seed = seed*1664525u + 1013904223u;
            unsigned tile = (y/p.size * (W/p.size) + x/p.size) * 2654435769u;
            tile ^= tile >> 16;
            tile *= 0x85ebca6bu;
            const bool active = int(tile >> 24) < p.active && std::abs(y-H/2) <= p.height/2;
            const int band = (tile >> 8) & 255;
            const int spread = band < p.wide ? 15 : band >= 256-p.quiet ? 3 : 7;
            if (!active)
                a[y*W+x] = background[y*W+x];
            else {
                // Fine, low-contrast strokes remain after rounding. Vary the
                // amount separately from the temporal decoder residuals.
                int luma = a[y*W+x] + int((seed >> 28) & spread) - (spread+1)/2;
                if (int(tile & 255) < p.detail)
                    luma += ((x*3+y*5+t) & 15) - 8;
                a[y*W+x] = std::min(255, luma);
            }
            if (!(x%2 || y%2)) {
                int uv = (H+y/2)*W + x/2;
                if (!active) {
                    a[uv] = background[uv];
                    a[uv+W/2] = background[uv+W/2];
                } else {
                    a[uv] += int((seed >> 18) & spread) - spread/2;
                    a[uv+W/2] += int((seed >> 12) & spread) - spread/2;
                }
            }
        }
    crk::round_levels(a.data(), a.data(), a.size(), 2);
    mask_panel(a);
    // Encode the offer number in the marker, including after budget holds.
    for (int y = H/2; y < H/2+16; ++y)
        for (int x = 0; x < 16; ++x)
            a[y*W+W/2+x] = (t >> ((y-H/2)/4*4+x/4)) & 1 ? 16 : 240;
}

// Replay the observed heavy-window controls separately from normal host
// measurements. Do not sleep, change the frame clock or count the injected
// 0.7.199 costs as measurements of this build.
struct ReplayLayer : VideoLayer {
    using VideoLayer::VideoLayer;
    void heavy(int64_t now, unsigned fps)
    {
        if (load_.due(now))
            load_.sample(now, now * 660);
        load_.frame(76800, fps);
    }
};

bool run(const Scene &s, int noise = 0, int frames = 120, int fps = 25,
         const std::vector<Profile> &sequence = {}, std::istream *video = nullptr, bool heavy = false)
{
    const double tick = 1000./fps;
    const bool profile = video || !sequence.empty();
    FakeGraph graph;
    crk::UploadPacer pacer(rate, 250);
    VideoParams p;
    p.w = W;
    p.h = H;
    p.fps = fps;
    p.level_bits = 0;
    p.always_packed = p.map_updates = p.native_detail = p.stats = true;
    int64_t now = 50000;
    ReplayLayer layer(1, 0, 1, pacer, 1, 2, p, now, true, true);
    std::string error;
    if (!layer.attach(&graph, now, &error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return false;
    }
    layer.arrange(true, 0);
    if (profile) {
        std::string hint;
        for (auto r : cover) {
            if (!hint.empty())
                hint += ';';
            hint += std::to_string(r.x)+","+std::to_string(r.y)+","+std::to_string(r.w)+","+std::to_string(r.h);
        }
        if (!layer.map_cover(hint))
            return false;
    }
    Bytes atlas(W*H*3/2), raw(video ? atlas.size() : 0), previous;
    std::vector<double> work, total;
    VideoLayer::Timing start;
    uint64_t bytes = 0;
    double offer_ms = 0;
    int presented = 0, layouts[4] = {};
    VideoLayer::Timing last;
    uint64_t holds = 0;
    Quality quality;
    quality.visible_only = profile;
    quality.marker = !video;
    int changed = 0;
    uint64_t fresh = 0;
    int64_t last_fresh = -1;
    std::vector<int> gaps;
    bool valid = true;
    using Clock = std::chrono::steady_clock;
    for (int t = 0; t < warm + frames + (1200*fps+999)/1000; ++t) {
        // Match FrameClock's absolute grid, including the 41/42 ms cadence at 24 fps.
        now = 50000 + int64_t(t)*1000/fps;
        const bool moving = t < warm + frames;
        bool offer = moving;
        if (moving && video) {
            if (!video->read(reinterpret_cast<char *>(raw.data()), raw.size()))
                return false;
            crk::pack_nv12_atlas(raw.data(), W, raw.data()+W*H, W, W, H, atlas.data(), 2);
            mask_panel(atlas);
            // Repeated samples consume a tick. Avoid inventing motion with
            // the synthetic marker or treating a refinement as a fresh frame.
            offer = atlas != previous;
            if (offer) {
                previous = atlas;
                changed += t >= warm;
            }
        } else if (moving) {
            synthesize(atlas, s, t, noise);
            if (profile)
                texture(atlas, sequence.at(std::max(0, t-warm)), t);
        }
        if (t == warm) {
            start = layer.timing();
            holds = layer.budget_holds();
        }
        const auto before = graph.flushed_bytes;
        const auto sent = video ? layer.write_stats().frames : 0;
        pacer.ready(now);
        pacer.spend(int64_t(t+1)*reserve/fps - int64_t(t)*reserve/fps);
        if (heavy && moving)
            layer.heavy(now, fps);
        const auto begin = Clock::now();
        if (offer)
            layer.offer(atlas.data(), now);
        // The replay supplies local pictures, so copying and comparing
        // the new input happens in offer(). The service normally takes
        // its shared slot inside stage(). Charge both paths to planning.
        if (video && offer && t >= warm && moving)
            offer_ms += std::chrono::duration<double, std::milli>(Clock::now()-begin).count();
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
                if (video && layer.write_stats().frames > sent) {
                    if (last_fresh >= 0)
                        gaps.push_back(now-last_fresh);
                    last_fresh = now;
                    ++fresh;
                }
                if (profile) {
                    const auto layout = graph.shown.quads.begin()->second.uniforms.at("u_indexed")[0];
                    if (!(layout >= 0 && layout <= 3) || layout != int(layout))
                        return false;
                    ++layouts[int(layout)];
                }
                if (!matches(graph, atlas, layer.taken(), &quality)) {
                    std::fprintf(stderr, "%s frame %d failed\n", s.name, t);
                    valid = false;
                }
            }
        }
        if (t == warm + frames - 1) {
            last = layer.timing();
            holds = layer.budget_holds() - holds;
        }
    }
    const bool settled = matches(graph, atlas, atlas.data(), nullptr);
    const auto &a = last.blocks, &b = start.blocks;
    const double rgb = a.rgb-b.rgb;
    const double blocks = rgb + (a.flat-b.flat) + (a.two-b.two) + (a.luma-b.luma);
    const double n = std::max(1, presented);
    if (video) {
        const double seconds = double(frames)/fps;
        const double kib = bytes/1024.;
        std::sort(gaps.begin(), gaps.end());
        const int p95 = gaps.empty() ? 0 : gaps[(gaps.size()*95+99)/100-1];
        const double mean = std::accumulate(work.begin(), work.end(), 0.0)/work.size();
        std::sort(work.begin(), work.end());
        std::puts("target,ticks,changed,fresh,writes,holds,fresh_fps,kib_s,kib_write,psnr,"
                  "pixels,settled,single,pair,square,direct,gap_p95_ms,gap_max_ms,"
                  "blocks,plan,pack,index,stage_mean,stage_p95,rgb_pct,contended,batched_rows");
        std::printf("%d,%d,%d,%llu,%d,%llu,%.2f,%.2f,%.2f,%.2f,%d,%d,%d,%d,%d,%d,%d,%d,"
                    "%.2f,%.4f,%.4f,%.4f,%.4f,%.4f,%.2f,%llu,%llu\n",
                    fps, frames, changed, (unsigned long long)fresh, presented, (unsigned long long)holds,
                    fresh/seconds, kib/seconds, kib/std::max(1,presented), quality.psnr(), valid, settled,
                    layouts[1], layouts[2], layouts[3], layouts[0], p95, gaps.empty() ? 0 : gaps.back(),
                    blocks/n, ((last.plan-start.plan)/1000.0 + offer_ms)/n, (last.pack-start.pack)/(1000*n),
                    (last.index-start.index)/(1000*n), mean, work[(work.size()*95+99)/100-1],
                    100*rgb/std::max(1., blocks), (unsigned long long)(last.contended-start.contended),
                    (unsigned long long)(last.blocks.batched-start.blocks.batched));
        return valid && settled && fresh && quality.samples && quality.psnr() >= 32;
    }
    if (profile) {
        const auto &r = last.regions.sizes[0], &r0 = start.regions.sizes[0];
        uint64_t eligible = 0;
        for (unsigned i = 0; i < 5; ++i)
            eligible += last.chroma.bins[i].count - start.chroma.bins[i].count;
        const double samples = r.samples - r0.samples;
        if (!samples)
            return false;
        std::printf("%s,%d,%d,%d,%.2f,%.1f,%.2f,%.2f,%.3f,%.3f,%.3f,%d,%d,%d,%d,%.2f,%d,%d,%llu,%.1f,%.1f,%.1f\n",
                    s.name, fps, frames, presented, bytes/1024./n, blocks/n, 100*rgb/std::max(1.,blocks),
                    100*(a.tail-b.tail)/std::max(1.,blocks), (last.plan-start.plan)/(1000*n),
                    (last.pack-start.pack)/(1000*n), (last.index-start.index)/(1000*n),
                    layouts[0], layouts[1], layouts[2], layouts[3], quality.psnr(), valid, settled, (unsigned long long)holds,
                    100.*eligible/samples, 100.*(r.flat-r0.flat)/samples, 100.*(r.within8-r0.within8)/samples);
        std::fflush(stdout);
        return presented && settled && valid && quality.samples && quality.psnr() >= 32;
    }
    std::printf("%-12s plan %.2f pack %.2f index %.2f ms ", s.name,
                (last.plan-start.plan)/(1000.*frames), (last.pack-start.pack)/(1000.*frames),
                (last.index-start.index)/(1000.*frames));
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
    const bool heavy = argc == 5 && !std::strcmp(argv[4], "--heavy");
    if ((argc == 4 || heavy) && !std::strcmp(argv[1], "--nv12") &&
        (!std::strcmp(argv[2], "20") || !std::strcmp(argv[2], "24") || !std::strcmp(argv[2], "25"))) {
        const int fps = std::atoi(argv[2]);
        std::ifstream input(argv[3], std::ios::binary | std::ios::ate);
        const std::streamoff size = input.tellg(), stride = W*H*3/2;
        if (size <= warm*stride || size%stride || size/stride > 3600*fps || !input.seekg(0)) {
            std::fprintf(stderr, "expected 13 frames to one hour of 1920x720 NV12 video\n");
            return 2;
        }
        return run({"video", 0, 0, 0, true}, 0, size/stride-warm, fps, {}, &input, heavy) ? 0 : 1;
    }
    const bool soak = argc == 4 && !std::strcmp(argv[3], "--soak");
    const bool trace = argc == 4 && !std::strcmp(argv[3], "--trace");
    if ((argc == 3 || soak || trace) && !std::strcmp(argv[1], "--car") &&
        (!std::strcmp(argv[2], "20") || !std::strcmp(argv[2], "24") || !std::strcmp(argv[2], "25"))) {
        const int fps = std::atoi(argv[2]);
        // Fixed for all three renderers. See tools/map_trace.py for the
        // measured blocks/write bands and the legacy calibration errors.
        const Profile profiles[] = {
            {16, 12, 392, 70, 35, 190}, {34, 24, 660, 40, 45, 170},
            {74, 24, 660, 26, 45, 150}, {138, 20, 660, 25, 154, 88},
            {174, 20, 660, 25, 165, 64}
        };
        const char *names[] = {"light", "medium", "busy", "heavy", "peak"};
        std::puts("scene,fps,offers,writes,kib,blocks,rgb,tail,plan,pack,index,direct,single,pair,square,psnr,pixels,settled,holds,uv8,flat,le8");
        if (trace) {
            // Round cumulative elapsed time so short windows do not drift.
            std::vector<Profile> sequence;
            std::string name;
            int elapsed = 0, ms;
            while (std::cin >> name) {
                int i = 0;
                while (i < 5 && name != names[i])
                    ++i;
                if (i == 5 || !(std::cin >> ms) || ms <= 0 || ms > 3600000-elapsed)
                    return 2;
                elapsed += ms;
                sequence.resize((elapsed*fps+500)/1000, profiles[i]);
            }
            if (!std::cin.eof() || sequence.empty())
                return 2;
            return run({"trace", 3, 2, .018, true}, 0, sequence.size(), fps, sequence) ? 0 : 1;
        }
        bool ok = true;
        const int count = (soak ? 60 : 5)*fps;
        for (int i = soak ? 3 : 0; i < (soak ? 4 : 5); ++i)
            ok &= run({names[i], 3, 2, .018, true}, 0, count, fps, std::vector<Profile>(count, profiles[i]));
        return ok ? 0 : 1;
    }
    const Scene dense{"city-turn", 3, 2, .018, true};
    if (argc == 2 && !std::strcmp(argv[1], "--soak"))
        return run({"rounded", 3, 2, .018, true}, 3, 60*25) ? 0 : 1;
    if (argc == 2 && !std::strcmp(argv[1], "--extra")) {
        bool ok = run({"reverse", -3, 4, -.021, true}, 3);
        ok &= run({"night", 4, -2, -.014, true, true}, 2);
        ok &= run({"night-fast", -5, 3, .029, true, true}, 3);
        return ok ? 0 : 1;
    }
    if (argc != 1) {
        std::fprintf(stderr, "usage: %s [--soak|--extra|--nv12 {20|24|25} FILE [--heavy]|--car {20|24|25} [--soak|--trace]]\n", argv[0]);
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
