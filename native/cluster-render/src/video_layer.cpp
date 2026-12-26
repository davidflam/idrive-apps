/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Robert Nisipeanu */
#include "video_layer.h"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <system_error>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "block_pack.h"
#include "cluster_render/protocol.h"
#include "hybrid_pack.h"
#include "map_denoise.h"
#include "map_rd.h"
#include "yuv_atlas.h"

namespace crs {

using crk::PixelRect;
using crk::UploadPlan;

static int64_t steady_us_now();

static int64_t thread_cpu_us()
{
#ifdef CLOCK_THREAD_CPUTIME_ID
    timespec ts;
    if (!clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts))
        return int64_t(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
#endif
    return -1;
}

static uint64_t cpu_delta(int64_t start, int64_t end)
{
    return start >= 0 && end > start ? uint64_t(end - start) : 0;
}

/* An edge quad (VideoEdge): rgb_at(x) is the picture's colour at x on row
 * u_edge.x (a pixel centre), as its own shader draws it; d, the distance
 * past the rect, runs from u_edge.y at the quad's top to u_edge.z at its
 * bottom (negative: inside, where the picture fades into the edge over
 * u_edge.w px); u_look is dim and the blur's sigma in the frame's pixels:
 * nine taps sigma / 2 apart. The two differ in rgb_at only. */

/* yuv_atlas.cpp's colour at a point of the row */
const char *const kEdgeAtlasFragmentShader = R"(#version 100
precision highp float;
uniform sampler2D u_image;
uniform vec2 u_size;
uniform vec4 u_edge;
uniform vec2 u_look;
uniform float u_opacity;
varying vec2 v_uv;
vec3 rgb_at(float px, float inv_x, float ly_uv, float cy_uv, float xmax, float cmax) {
    float lx = clamp(px, 0.5, xmax);
    float cx = clamp(lx * 0.5 + 0.25, 0.5, cmax) * inv_x;
    float y = texture2D(u_image, vec2(lx * inv_x, ly_uv)).r;
    float u = texture2D(u_image, vec2(cx, cy_uv)).r - 128.0 / 255.0;
    float v = texture2D(u_image, vec2(0.5 + cx, cy_uv)).r - 128.0 / 255.0;
    return clamp(vec3(y + 1.402 * v, y - 0.344136 * u - 0.714136 * v, y + 1.772 * u), 0.0, 1.0);
}
void main() {
    float d = mix(u_edge.y, u_edge.z, v_uv.y);
    float x = v_uv.x * u_size.x;
    float s = u_look.y;
    vec2 inv = 1.0 / vec2(u_size.x, u_size.y * 1.5);
    float ly_uv = u_edge.x * inv.y;
    float cy_uv = (u_size.y + clamp(u_edge.x * 0.5, 0.5, u_size.y * 0.5 - 0.5)) * inv.y;
    float xmax = u_size.x - 0.5;
    float cmax = u_size.x * 0.5 - 0.5;
    vec3 c;
    if (s <= 0.0) {
        c = rgb_at(x, inv.x, ly_uv, cy_uv, xmax, cmax);
    } else {
        c = 0.20416369 * rgb_at(x, inv.x, ly_uv, cy_uv, xmax, cmax)
          + 0.18017382 * (rgb_at(x - 0.5 * s, inv.x, ly_uv, cy_uv, xmax, cmax) + rgb_at(x + 0.5 * s, inv.x, ly_uv, cy_uv, xmax, cmax))
          + 0.12383154 * (rgb_at(x - 1.0 * s, inv.x, ly_uv, cy_uv, xmax, cmax) + rgb_at(x + 1.0 * s, inv.x, ly_uv, cy_uv, xmax, cmax))
          + 0.06628225 * (rgb_at(x - 1.5 * s, inv.x, ly_uv, cy_uv, xmax, cmax) + rgb_at(x + 1.5 * s, inv.x, ly_uv, cy_uv, xmax, cmax))
          + 0.02763055 * (rgb_at(x - 2.0 * s, inv.x, ly_uv, cy_uv, xmax, cmax) + rgb_at(x + 2.0 * s, inv.x, ly_uv, cy_uv, xmax, cmax));
    }
    float dim = u_look.x > 0.0 ? max(0.25, 1.0 - max(d, 0.0) / u_look.x) : 1.0;
    float a = d >= 0.0 ? 1.0 : clamp(1.0 + d / max(u_edge.w, 1.0), 0.0, 1.0);
    gl_FragColor = vec4(c * dim, a * u_opacity);
})";

/* block_pack.cpp's colour at a point of the row */
std::string edge_block_shader(bool indexed)
{
    return std::string(R"(#version 100
precision highp float;
uniform sampler2D u_image;
uniform vec2 u_size;
uniform vec4 u_edge;
uniform vec2 u_look;
uniform float u_opacity;
varying vec2 v_uv;
float byte_of(float s) { return floor(s * 255.0 + 0.5); }
vec3 rgb565(float lo, float hi) {
    float r = floor(hi * 0.125);
    float g_hi = hi - r * 8.0;
    float g_lo = floor(lo * 0.03125);
    float b = lo - g_lo * 32.0;
    float g = g_hi * 8.0 + g_lo;
    return vec3(r * (1.0 / 31.0), g * (1.0 / 63.0), b * (1.0 / 31.0));
}
)") + (indexed ? crk::kMapLookup : "vec2 map_block(vec2 b) { return b; }") + R"(
vec3 rgb_at(float px, float inv_tx, float by, float qy, float xmax) {
    float x = clamp(floor(px), 0.0, xmax);
    float blkx = floor(x * 0.25);
    float qx = x - blkx * 4.0;
)" + (indexed ? R"(    vec4 texels = map_texels(vec2(blkx, by));
    vec2 inv_tex = vec2(inv_tx, 4.0 / u_size.y);
    vec4 e = texture2D(u_image, (texels.xy + 0.5) * inv_tex);
    vec4 s = texture2D(u_image, (texels.zw + 0.5) * inv_tex);
)" : R"(    vec2 block = map_block(vec2(blkx, by));
    blkx = block.x;
    float ty = (block.y + 0.5) * 4.0 / u_size.y;
    vec4 e = texture2D(u_image, vec2((blkx * 2.0 + 0.5) * inv_tx, ty));
    vec4 s = texture2D(u_image, vec2((blkx * 2.0 + 1.5) * inv_tx, ty));
)") + R"(    vec3 c0 = rgb565(byte_of(e.r), byte_of(e.g));
    vec3 c1 = rgb565(byte_of(e.b), byte_of(e.a));
    float row = byte_of(qy < 1.0 ? s.r : qy < 2.0 ? s.g : qy < 3.0 ? s.b : s.a);
    float mul = qx < 1.0 ? 1.0 : qx < 2.0 ? 0.25 : qx < 3.0 ? 0.0625 : 0.015625;
    float shifted = floor(row * mul);
    float sel = shifted - floor(shifted * 0.25) * 4.0;
    float w = sel < 0.5 ? 0.0 : sel < 1.5 ? 1.0 : sel < 2.5 ? (1.0 / 3.0) : (2.0 / 3.0);
    return mix(c0, c1, w);
}
void main() {
    float d = mix(u_edge.y, u_edge.z, v_uv.y);
    float x = v_uv.x * u_size.x;
    float s = u_look.y;
    float py = clamp(floor(u_edge.x), 0.0, u_size.y - 1.0);
    float blky = floor(py * 0.25);
    float qy = py - blky * 4.0;
    vec2 inv_tex = vec2(2.0, 4.0) / u_size;
    float ty = blky;
    float xmax = u_size.x - 1.0;
    vec3 c;
    if (s <= 0.0) {
        c = rgb_at(x, inv_tex.x, ty, qy, xmax);
    } else {
        c = 0.20416369 * rgb_at(x, inv_tex.x, ty, qy, xmax)
          + 0.18017382 * (rgb_at(x - 0.5 * s, inv_tex.x, ty, qy, xmax) + rgb_at(x + 0.5 * s, inv_tex.x, ty, qy, xmax))
          + 0.12383154 * (rgb_at(x - 1.0 * s, inv_tex.x, ty, qy, xmax) + rgb_at(x + 1.0 * s, inv_tex.x, ty, qy, xmax))
          + 0.06628225 * (rgb_at(x - 1.5 * s, inv_tex.x, ty, qy, xmax) + rgb_at(x + 1.5 * s, inv_tex.x, ty, qy, xmax))
          + 0.02763055 * (rgb_at(x - 2.0 * s, inv_tex.x, ty, qy, xmax) + rgb_at(x + 2.0 * s, inv_tex.x, ty, qy, xmax));
    }
    float dim = u_look.x > 0.0 ? max(0.25, 1.0 - max(d, 0.0) / u_look.x) : 1.0;
    float a = d >= 0.0 ? 1.0 : clamp(1.0 + d / max(u_edge.w, 1.0), 0.0, 1.0);
    gl_FragColor = vec4(c * dim, a * u_opacity);
})";
}

VideoLayer::VideoLayer(uint32_t id, int target, uint64_t seq, crk::UploadPacer &pacer, int atlas_effect,
                       int block_effect, const VideoParams &p, int64_t now_ms, bool dictionary, bool cache)
    : Layer(id, target, seq, pacer), p_(p), atlas_effect_(atlas_effect), block_effect_(block_effect),
      atlas_bytes_((size_t)p.w * crk::atlas_height(p.h)), atlas_h_(crk::atlas_height(p.h)),
      planner_(p.w, crk::atlas_height(p.h), 1, p.native_panel() ? 16 : crk::kTileSize,
               p.native_panel() ? 16 : crk::kTileSize,
               // Admit a four-level chroma step before it accumulates on a moving edge.
               p.pair_ids() && p.can_filter() && dictionary && cache ? 3 : p.dirty_threshold, p.dirty_settle_ms,
               p.native_panel() ? 0 : 1),
      motion_(p.w, crk::atlas_height(p.h), 1, crk::kTileSize, crk::kTileSize, p.dirty_threshold, 0),
      dictionary_(dictionary), cache_(cache), map_(p.w, p.h, p.palette, p.pair_ids(), p.rd != 0),
      sides_(p.w / 2, p.h / 2, true)
{
    p_.native_detail = p.native_panel();
    if (p_.h % 4)
        p_.pan_blocks = p_.palette = false;
    if (p_.w % 4)
        p_.palette = false;
    if (p_.palette)
        p_.pan_blocks = p_.always_packed = true;
    if (!p_.palette)
        p_.scroll = p_.smooth = p_.fovea = p_.upscale = false;
    if (!p_.scroll)
        p_.smooth = false;
    if (p_.w % 8 || p_.h % 8)
        p_.fovea = false;
    if (p_.fovea) {
        fx0_ = (p_.w / 4) & ~7u;
        fx1_ = p_.w - fx0_;
        half_packed_.resize(crk::palette_bytes(p_.w / 2, p_.h / 2));
    } else {
        fx1_ = p_.w;
    }
    if (!p_.pan_blocks)
        p_.always_packed = false;
    if (p_.always_packed)
        packed_.resize(packed_bytes());
    clock_.configure(p_.fps);
    clock_.reset(now_ms);
}

void VideoLayer::cap_fps(uint32_t cap, int64_t now_ms)
{
    const uint32_t fps = cap && (p_.fps == 0 || p_.fps > cap) ? cap : p_.fps;
    if (fps != clock_.fps())
        clock_.retime(fps, now_ms);
}

const char *VideoLayer::size_error(uint32_t w, uint32_t h)
{
    if (w < 64 || h < 32)
        return "video smaller than 64x32";
    if (w > 1920 || h > 720)
        return "video larger than 1920x720";
    if (w % 4 || h % 2)
        return "video width must be a multiple of 4 and its height even";
    return nullptr;
}

void VideoLayer::release_slot()
{
    if (slot_) {
        __atomic_store_n(slot_.get(), 0u, __ATOMIC_RELEASE);
        slot_.reset();
        shared_frame_ = nullptr;
    }
}

void VideoLayer::copy_offer(const uint8_t *atlas)
{
    front_.resize(atlas_bytes_);
    if (filter_changes_)
        filter_changes_->replace(front_.data(), atlas, p_.level_bits, false);
    else
        crk::round_levels(front_.data(), atlas, atlas_bytes_, p_.level_bits);
}

void VideoLayer::take_slot()
{
    if (slot_) {
        const StageTimes::Mark m = step_start();
        copy_offer(shared_frame_);
        step_end(Step::Take, m);
        release_slot();
    }
}

void VideoLayer::prefetch_next(bool early)
{
    if (!published_slots_ || slot_)
        return;
    auto map = mapping_.lock();
    if (!map)
        return;
    auto *busy = reinterpret_cast<uint32_t *>(map.get());
    // The producer publishes only after copying. If several slots are
    // ready we cannot infer their order, so let the socket decide.
    unsigned next = published_slots_;
    for (unsigned k = 0; k < published_slots_; ++k) {
        if (__atomic_load_n(busy + k, __ATOMIC_ACQUIRE) != 1)
            continue;
        if (next != published_slots_)
            return;
        next = k;
    }
    if (next == published_slots_)
        return;
    if (!prefetch_) {
        try {
            prefetch_.reset(new SlotPrefetch(atlas_bytes_, p_.level_bits));
        } catch (const std::system_error &) {
            return; // No spare thread. take_slot still has the normal path.
        }
    }
    if (prefetch_->start(std::shared_ptr<uint32_t>(map, busy + next),
                         map.get() + cr::kShmHeader + next * atlas_bytes_)) {
        ++timing_.prefetched;
        timing_.prefetch_early += early;
    }
}

void VideoLayer::offer(const uint8_t *atlas, int64_t now_ms, std::shared_ptr<uint32_t> slot,
                       const std::shared_ptr<uint8_t> &mapping, unsigned published_slots)
{
    if (front_pending_)
        superseded_++;
    if (p_.map_updates && p_.always_packed) {
        offered_us_ = steady_us_now();
        if (p_.native_detail && p_.stats) {
            if (!front_pending_ || repeated_)
                cycle_.consumed();
            cycle_.offer(offered_us_);
        }
    }
    if (slot_.get() != slot.get())
        release_slot();
    if (packed_front_) {
        block_src_.swap(front_);
        packed_front_ = false;
    }
    repeated_ = front_stale_ = false;
    mapping_ = mapping;
    published_slots_ = p_.native_detail && slot && published_slots <= cr::kShmMaxSlots ? published_slots : 0;
    bool ready = false;
    if (prefetch_ && prefetch_->take(slot.get(), atlas, front_, ready, filter_changes_.get())) {
        ++timing_.prefetch_used;
        timing_.prefetch_ready += ready;
        __atomic_store_n(slot.get(), 0u, __ATOMIC_RELEASE);
    } else if (slot) {
        slot_ = std::move(slot);
        shared_frame_ = atlas;
    } else {
        const StageTimes::Mark m = step_start();
        copy_offer(atlas);
        step_end(Step::Take, m);
    }
    front_pending_ = true;
    front_ms_ = last_frame_ms_ = picture_ms_ = now_ms;
    have_ = true;
}

void VideoLayer::on_screen_again(int64_t now_ms)
{
    if (p_.fresh_ms > 0 && front_pending_ && !repeated_ && !source_ && (shown_ms_ >= 0 || wrote_) &&
        picture_ms_ < now_ms) {
        hold_from_ms_ = picture_ms_;
        hold_until_ms_ = now_ms + p_.fresh_ms;
    }
}

void VideoLayer::repeat(int64_t now_ms)
{
    if (!have_)
        return;
    if (front_stale_) {
        front_ = shown_;   /* once after each whole write */
        front_stale_ = false;
    }
    if (front_pending_)
        superseded_++;
    else
        repeated_ = true;
    front_pending_ = true;
    if (p_.map_updates && p_.always_packed)
        offered_us_ = steady_us_now();
    front_ms_ = last_frame_ms_ = now_ms;
}

void VideoLayer::to_source()
{
    take_slot();
    filter_changes_.reset();
    source_ = true;
    /* The newest frame into front_, as attach() finds it. */
    if (detail_due_ms_ < 0 && !front_pending_ && !planner_.quiet() && !held_n_ && shown_.size() == atlas_bytes_) {
        front_.swap(shown_);
        front_ms_ = shown_ms_;
    }
    repeated_ = front_stale_ = false;
    front_pending_ = false;
}

void VideoLayer::direct()
{
    source_ = false;
    repeated_ = false;
    front_pending_ = front_.size() == atlas_bytes_ && front_ms_ >= 0;
}

uint8_t *VideoLayer::taken()
{
    if (shown_.size() != atlas_bytes_)
        shown_.assign(atlas_bytes_, 0);
    return shown_.data();
}

uint8_t *VideoLayer::canvas()
{
    filter_changes_.reset();
    if (front_.size() != atlas_bytes_) {
        front_.assign(atlas_bytes_, 128);   /* black: Y 0, U and V neutral */
        std::fill(front_.begin(), front_.begin() + (size_t)p_.w * p_.h, 0);
    } else if (front_stale_) {
        front_ = shown_;   /* once after each whole write */
    }
    front_stale_ = false;
    return front_.data();
}

void VideoLayer::canvas_changed(int64_t now_ms)
{
    if (front_pending_)
        superseded_++;
    repeated_ = front_stale_ = false;
    front_pending_ = true;
    front_ms_ = last_frame_ms_ = picture_ms_ = now_ms;
    have_ = true;
}

bool VideoLayer::due(int64_t now_ms)
{
    const bool uncover = uncovering();
    return (clock_.due(now_ms) || parked_ || uncover) && (pacer_.ready(now_ms) || (force_ && uncover));
}

void VideoLayer::hide(const uint8_t *tiles)
{
    hiding_ = false;
    shown_drawn_ = g_ && drawn_;
    if (!tiles || no_hide_ || p_.always_packed)   /* the packed quad hides nothing */
        return;
    hidden_.assign(tiles, tiles + planner_.tiles());
    hiding_ = std::find(hidden_.begin(), hidden_.end(), 1) != hidden_.end();
}

bool VideoLayer::map_cover(const std::string &text)
{
    if (!p_.always_packed || !p_.map_updates || p_.palette || text.size() > 12288)
        return false;
    std::vector<PixelRect> rects;
    size_t pos = 0;
    while (pos < text.size()) {
        PixelRect r{};
        int used = 0;
        if (rects.size() >= 528 || std::sscanf(text.c_str() + pos, "%4u,%4u,%4u,%4u%n",
                                               &r.x, &r.y, &r.w, &r.h, &used) != 4 ||
            !r.w || !r.h || r.x >= p_.w || r.y >= p_.h || r.w > p_.w - r.x || r.h > p_.h - r.y ||
            ((r.x | r.y | r.w | r.h) & 3))
            return false;
        rects.push_back(r);
        pos += used;
        if (pos < text.size() && (text[pos++] != ';' || pos == text.size()))
            return false;
    }
    planner_.set_cover(rects, p_.h);
    return true;
}

void VideoLayer::occluded(const Coverage &cov, const Shown &s)
{
    shown_drawn_ = g_ && s.drawn;
    if (!shown_drawn_ || cov.empty() || s.turned || no_hide_ || p_.always_packed) {
        hiding_ = false;
        return;
    }
    hiding_ = hidden_tiles(cov, p_.w, p_.h, s.rect, &hidden_);
}

void VideoLayer::occlude(Coverage *cov, const Shown &s)
{
    /* Drawn at u_opacity, 0 until its first frame is written. */
    if (g_ && s.drawn && opaque_ && s.opacity * s.fade >= 1.0f && !s.turned)
        cov->add(box_of(s.rect));
}

bool VideoLayer::uncovering() const
{
    if (!held_n_ || !g_ || !shown_drawn_ || blocks_shown_)
        return false;
    if (!hiding_)
        return true;
    for (size_t i = 0; i < held_.size(); i++)
        if (held_[i] && !hidden_[i])
            return true;
    return false;
}

bool VideoLayer::held_differ()
{
    const uint32_t T = crk::kTileSize, cols = (p_.w + T - 1) / T;
    bool any = false;
    for (size_t i = 0; i < held_.size(); i++) {
        if (!held_[i] || (hiding_ && hidden_[i]))
            continue;
        const uint32_t x0 = (uint32_t)(i % cols) * T, y0 = (uint32_t)(i / cols) * T;
        const uint32_t w = std::min(T, p_.w - x0), h = std::min(T, atlas_h_ - y0);
        bool differs = false;
        for (uint32_t y = y0; y < y0 + h && !differs; y++) {
            const size_t off = (size_t)y * p_.w + x0;
            differs = crk::max_abs_diff(&front_[off], &shown_[off], w) > p_.dirty_threshold;
        }
        if (differs) {
            any = true;
        } else {
            held_[i] = 0;
            held_n_--;
        }
    }
    return any;
}

void VideoLayer::planned_hidden(bool whole)
{
    if (!held_n_ && !hiding_)
        return;
    held_n_ = 0;
    if (whole || !hiding_) {
        std::fill(held_.begin(), held_.end(), 0);
        return;
    }
    for (size_t i = 0; i < held_.size(); i++) {
        held_[i] = hidden_[i] ? held_plan_[i] : 0;
        held_n_ += held_[i];
    }
}

bool VideoLayer::ready(int64_t now_ms) const
{
    return have_ && now_ms - last_frame_ms_ <= p_.stall_ms;
}

bool VideoLayer::attach(Graph *g, int64_t now_ms, std::string *err)
{
    take_slot();
    filter_changes_.reset();
    g_ = g;
    /* The scene starts from the newest frame: one not yet written, the
     * newest partly written (quiet or held tiles), or what the last scene's
     * buffer held. The first stage() writes it whole, checked like any other
     * write; a layer whose frames have stopped is not ready, so not drawn. */
    if (detail_due_ms_ < 0 && !front_pending_ && !planner_.quiet() && !held_n_ && shown_.size() == atlas_bytes_) {
        front_.swap(shown_);
        front_ms_ = shown_ms_;
    }
    repeated_ = front_stale_ = false;
    front_pending_ = front_.size() == atlas_bytes_ && front_ms_ >= 0;
    shown_.assign(atlas_bytes_, 0);
    wrote_ = wrote_ || shown_ms_ >= 0;
    shown_ms_ = -1;
    planner_.reset();
    held_.assign(planner_.tiles(), 0);
    held_n_ = 0;
    hiding_ = shown_drawn_ = false;
    buffer_stale_ = true;
    opaque_ = false;
    blocks_shown_ = parked_ = false;
    first_ = true;
    elapsed_us_ = skip_shift_ = 0;
    load_ = MapLoad{};
    encoded_tile_bytes_q8_ = kInitialTileBytesQ8;
    cost_ = MapCost();
    diagnostic_due_ms_ = 0;
    pressure_until_ = detail_due_ms_ = -1;
    over_bytes_ = false;
    refine_due_ms_ = -1;
    drawn_ = false;

    bool good = true;
    if (!p_.always_packed) {
        atlas_buf_ = g->buffer(TexFormat::R8, p_.w, atlas_h_, Sampling::Bilinear);
        good = atlas_buf_ && make_atlas_quads(g);
    } else if (p_.palette) {
        good = (block_buf_[0] = g->buffer(TexFormat::R8, crk::palette_texels_w(p_.w), p_.h, Sampling::Nearest)) != 0;
        good = good && (palette_buf_ = g->buffer(TexFormat::RGBA8, crk::kPaletteColours, 1, Sampling::Nearest)) != 0;
        if (p_.fovea)
            good = good && (half_buf_ = g->buffer(TexFormat::R8, crk::palette_texels_w(p_.w / 2), p_.h / 2,
                                                  Sampling::Nearest)) != 0;
        roll_ = 0;   /* the first write is whole */
        glide_anim_ = 0;
        good = good && make_block_quads(g);
        block_bank_ = 0;
    } else {
        const uint32_t bw = crk::block_texels_w(p_.w), bh = crk::block_texels_h(p_.h);
        good = (block_buf_[0] = g->buffer(TexFormat::RGBA8, bw, bh, Sampling::Nearest)) != 0;
        good = good && make_block_quads(g);
        block_bank_ = 0;
    }
    if (!good) {
        *err = p_.always_packed ? "video buffers, samplers or quads refused" : "video buffer, sampler or quad refused";
        detach(true);
        return false;
    }
    make_edge_quads();
    clock_.reset(now_ms);
    return true;
}

size_t VideoLayer::packed_bytes() const
{
    return p_.palette ? crk::palette_bytes(p_.w, p_.h) : crk::block_bytes(p_.w, p_.h);
}

bool VideoLayer::ensure_block_resources()
{
    if (p_.palette)   /* made by attach; never the two banks */
        return block_buf_[0] != 0 && palette_buf_ != 0;
    if (packed_.empty())
        packed_.resize(crk::block_bytes(p_.w, p_.h));
    if (block_buf_[0])
        return true;
    const uint32_t bw = crk::block_texels_w(p_.w), bh = crk::block_texels_h(p_.h);
    const int banks = p_.always_packed ? 1 : 2;
    bool good = true;
    for (int k = 0; k < banks && good; k++)
        good = (block_buf_[k] = g_->buffer(TexFormat::RGBA8, bw, bh, Sampling::Nearest)) != 0;
    good = good && make_block_quads(g_);
    if (!good) {
        if (block_quad_) {
            g_->drop_quad(block_quad_);
            block_quad_ = 0;
        }
        for (int k = 0; k < 2; k++)
            if (block_buf_[k]) {
                g_->drop_buffer(block_buf_[k]);
                block_buf_[k] = 0;
            }
        return false;
    }
    block_bank_ = 0;
    if (edge_.on()) {
        drop_edge_quads();
        make_edge_quads();
    }
    set_opacity();
    return true;
}

bool VideoLayer::make_atlas_quads(Graph *g)
{
    const float size[2] = {(float)p_.w, (float)p_.h}, zero = 0.0f;
    atlas_quad_ = g->quad(atlas_effect_, drawn_params().rect);
    return atlas_quad_ && g->turn(atlas_quad_, drawn_params().turn()) && g->texture(atlas_quad_, "u_image", atlas_buf_) &&
           g->uniform(atlas_quad_, "u_size", size, 2) && g->uniform(atlas_quad_, "u_opacity", &zero, 1) &&
           g->show(atlas_quad_, false) && g->order(atlas_quad_, order_);
}

bool VideoLayer::make_block_quads(Graph *g)
{
    const float size[2] = {(float)p_.w, (float)p_.h}, zero = 0.0f;
    block_quad_ = g->quad(block_effect_, drawn_params().rect);
    return block_quad_ && g->turn(block_quad_, drawn_params().turn()) && g->texture(block_quad_, "u_image", block_buf_[0]) &&
           (!p_.palette || g->texture(block_quad_, "u_palette", palette_buf_)) &&
           (!motion() || (g->texture(block_quad_, "u_half", half_buf_ ? half_buf_ : block_buf_[0]) &&
                          g->uniform(block_quad_, "u_glide", &zero, 1) && set_motion_on(g))) &&
           (!dictionary_ || g->uniform(block_quad_, "u_indexed", &zero, 1)) &&
           (!dictionary_ || !motion() || g->uniform(block_quad_, "u_side_indexed", &zero, 1)) &&
           g->uniform(block_quad_, "u_size", size, 2) && g->uniform(block_quad_, "u_opacity", &zero, 1) &&
           g->show(block_quad_, false) && g->order(block_quad_, order_ + 1);
}

bool VideoLayer::set_motion_on(Graph *g)
{
    const float roll = (float)roll_, fovea[2] = {(float)fx0_, (float)fx1_};
    return g->uniform(block_quad_, "u_roll", &roll, 1) && g->uniform(block_quad_, "u_fovea", fovea, 2);
}

bool write_rolled(Graph &g, int buf, uint32_t tx, uint32_t tw, uint32_t y0, uint32_t n, const uint8_t *px,
                  uint32_t roll, uint32_t rows, size_t &accepted)
{
    const uint32_t t0 = (y0 + roll) % rows, first = std::min(n, rows - t0);
    if (!g.write(buf, tx, t0, tw, first, px))
        return false;
    accepted += (size_t)first * tw;
    if (first == n)
        return true;
    if (!g.write(buf, tx, 0, tw, n - first, px + (size_t)first * tw))
        return false;
    accepted += (size_t)(n - first) * tw;
    return true;
}

void VideoLayer::glide(int dy, int64_t now_ms)
{
    /* from where the picture shows now: what is left of a glide playing,
     * and the rows it moved */
    int from = dy;
    if (glide_anim_ && glide_ms_ >= 0 && now_ms - glide_ms_ < glide_len_ms_)
        from += (int)((double)glide_from_ * (1.0 - (double)(now_ms - glide_ms_) / glide_len_ms_) + 0.5);
    from = std::min(from, kGlideMax);
    const int64_t len = interval_ms_ < 0 ? kGlideMaxMs
                                         : std::max(kGlideMinMs, std::min(kGlideMaxMs, (int64_t)interval_ms_));
    Animation a;
    a.property = Animated::Uniform;
    a.uniform = "u_glide";
    a.width = 1;
    a.t = {0, (uint32_t)len};
    a.v = {(float)from, 0.0f};
    glide_anim_ = glide_anim_ ? g_->replace(glide_anim_, block_quad_, a) : g_->animate(block_quad_, a);
    if (!glide_anim_) {
        const float zero = 0.0f;
        g_->uniform(block_quad_, "u_glide", &zero, 1);
        return;
    }
    glide_ms_ = now_ms;
    glide_len_ms_ = len;
    glide_from_ = from;
    glides_++;
}

void VideoLayer::stop_glide()
{
    if (!g_ || !glide_anim_)
        return;
    g_->stop(glide_anim_);
    glide_anim_ = 0;
    const float zero = 0.0f;
    g_->uniform(block_quad_, "u_glide", &zero, 1);
}

void VideoLayer::drop_quads()
{
    if (atlas_quad_) g_->drop_quad(atlas_quad_);
    if (block_quad_) g_->drop_quad(block_quad_);
    drop_edge_quads();
}

bool VideoLayer::set_edge(const VideoEdge &e, int atlas_effect, int block_effect)
{
    if (e == edge_ && (!e.on() || (atlas_effect == edge_fx_[0] && block_effect == edge_fx_[1])))
        return false;
    edge_ = e;
    edge_fx_[0] = atlas_effect;
    edge_fx_[1] = block_effect;
    if (g_) {
        drop_edge_quads();
        make_edge_quads();
    }
    return true;
}

/* Over the picture (its order + 2), each sampling what its kind's quad
 * does, shown and faded as that is; a kind or side the renderer refuses is
 * not drawn. */
void VideoLayer::make_edge_quads()
{
    if (!g_ || !edge_.on() || p_.palette)   /* the edge shaders read the atlas or the blocks, not indexes */
        return;
    const Rect r = edge_at_ = drawn_params().rect;
    const float size[2] = {(float)p_.w, (float)p_.h}, zero = 0.0f;
    const float indexed = map_.layout(block_bank_);
    const float look[2] = {(float)edge_.dim, r.w ? (float)edge_.blur * p_.w / r.w : 0.0f};
    const uint32_t in = std::min(kEdgeInset, p_.h - 1);
    for (int k = p_.always_packed ? 1 : 0; k < (p_.pan_blocks && block_buf_[0] ? 2 : 1); k++)
        for (int side = 0; side < 2; side++) {
            const uint32_t past = side ? edge_.bottom : edge_.top;
            if (!past || !edge_fx_[k])
                continue;
            const Rect er = side ? Rect{r.x, r.y + (int32_t)(r.h - edge_.fade), r.w, edge_.fade + past}
                                 : Rect{r.x, r.y - (int32_t)past, r.w, past + edge_.fade};
            const float e[4] = {(float)(side ? p_.h - 1 - in : in) + 0.5f, side ? -(float)edge_.fade : (float)past,
                                side ? (float)past : -(float)edge_.fade, (float)edge_.fade};
            int &q = edge_quad_[k][side];
            q = g_->quad(edge_fx_[k], er);
            if (q && !(g_->texture(q, "u_image", k ? block_buf_[block_bank_] : atlas_buf_) &&
                       (!k || !dictionary_ || g_->uniform(q, "u_indexed", &indexed, 1)) &&
                       g_->uniform(q, "u_size", size, 2) && g_->uniform(q, "u_edge", e, 4) &&
                       g_->uniform(q, "u_look", look, 2) && g_->uniform(q, "u_opacity", &zero, 1) &&
                       g_->order(q, order_ + 2))) {
                g_->drop_quad(q);
                q = 0;
            }
        }
    show_quads(blocks_shown_);
    set_opacity();
}

void VideoLayer::drop_edge_quads()
{
    for (auto &kind : edge_quad_)
        for (int &q : kind) {
            if (q && g_)
                g_->drop_quad(q);
            q = 0;
        }
}

void VideoLayer::drop_objects()
{
    if (!g_)
        return;
    drop_quads();
    if (atlas_buf_) g_->drop_buffer(atlas_buf_);
    for (int k = 0; k < 2; k++)
        if (block_buf_[k]) g_->drop_buffer(block_buf_[k]);
    if (palette_buf_) g_->drop_buffer(palette_buf_);
    if (half_buf_) g_->drop_buffer(half_buf_);
}

void VideoLayer::detach(bool drop)
{
    if (drop)
        drop_objects();
    /* A frame the packed quad showed never reached the atlas: the next scene
     * starts from it. With always_packed shown_ is what the packed quad
     * shows, taken as the atlas's would be (attach, to_source). */
    if (blocks_shown_ && !p_.always_packed)
        front_pending_ = true;
    packed_front_ = false;
    map_.reset();
    sides_.reset();
    refined_rows_ = 0;
    spacing_due_ms_ = -1;
    waiting_clock_ = false;
    cycle_.reset(timing_.cycle);
    g_ = nullptr;
    hiding_ = shown_drawn_ = forced_write_ = false;
    atlas_buf_ = atlas_quad_ = block_quad_ = 0;
    edge_quad_[0][0] = edge_quad_[0][1] = edge_quad_[1][0] = edge_quad_[1][1] = 0;
    block_buf_[0] = block_buf_[1] = palette_buf_ = half_buf_ = glide_anim_ = 0;
    blocks_shown_ = parked_ = false;
    drawn_ = false;
    refine_due_ms_ = -1;
    staged_ = Staged();
}

void VideoLayer::show_blocks(bool on)
{
    blocks_shown_ = on;
    if (!g_)
        return;
    show_quads(on);
}

void VideoLayer::show_quads(bool blocks)
{
    if (atlas_quad_)
        g_->show(atlas_quad_, drawn_ && !blocks);
    if (block_quad_)
        g_->show(block_quad_, drawn_ && blocks);
    for (int side = 0; side < 2; side++)
        for (int k = 0; k < 2; k++)
            if (edge_quad_[k][side])
                g_->show(edge_quad_[k][side], drawn_ && blocks == (k == 1));
}

bool VideoLayer::bank_quads(int buf)
{
    const float indexed = map_.layout(buf == block_buf_[1]);
    bool ok = g_->texture(block_quad_, "u_image", buf);
    if (dictionary_)
        ok = g_->uniform(block_quad_, "u_indexed", &indexed, 1) && ok;
    for (int side = 0; side < 2; side++)
        if (edge_quad_[1][side])
            ok = g_->texture(edge_quad_[1][side], "u_image", buf) &&
                 (!dictionary_ || g_->uniform(edge_quad_[1][side], "u_indexed", &indexed, 1)) && ok;
    return ok;
}

void VideoLayer::set_opacity()
{
    const float a = opaque_ ? drawn_params().opacity * fade_ : 0.0f;
    if (atlas_quad_)
        g_->uniform(atlas_quad_, "u_opacity", &a, 1);
    if (block_quad_)
        g_->uniform(block_quad_, "u_opacity", &a, 1);
    for (auto &kind : edge_quad_)
        for (int q : kind)
            if (q)
                g_->uniform(q, "u_opacity", &a, 1);
}

void VideoLayer::arrange(bool drawn, int32_t order)
{
    order_ = order;
    if (!g_)
        return;
    drawn_ = drawn;
    show_blocks(blocks_shown_);
    if (atlas_quad_)
        g_->order(atlas_quad_, order);
    if (block_quad_)
        g_->order(block_quad_, order + 1);
    for (auto &kind : edge_quad_)
        for (int q : kind)
            if (q)
                g_->order(q, order + 2);
}

void VideoLayer::place()
{
    if (!g_)
        return;
    if (atlas_quad_) {
        g_->place(atlas_quad_, drawn_params().rect);
        g_->turn(atlas_quad_, drawn_params().turn());
    }
    if (block_quad_) {
        g_->place(block_quad_, drawn_params().rect);
        g_->turn(block_quad_, drawn_params().turn());
    }
    if (edge_.on() && drawn_params().rect != edge_at_) {   /* the edge's quads and blur follow the rect */
        drop_edge_quads();
        make_edge_quads();
    }
    set_opacity();
}

Stage VideoLayer::stage(int64_t now_ms)
{
    staged_ = Staged();
    if (!g_ || !drawn_)
        return Stage::Idle;
    /* On screen again: the frame from before waits for a newer one, unless
     * the target waits on this layer (tiles a change uncovers, a buffer left
     * half written): then it goes, so only this frame is ever held. */
    if (hold_until_ms_ >= 0) {
        if (front_pending_ && picture_ms_ == hold_from_ms_ && now_ms < hold_until_ms_ && !uncovering() &&
            !holds_flush())
            return Stage::Idle;
        hold_until_ms_ = -1;
    }
    /* Quiet tiles due to settle are written from front_, still the newest
     * frame, when no newer one waits; the packed quad gives way to the exact
     * atlas when no newer frame needed it for kRefineMs. */
    const int64_t settle_ms = planner_.settle_due_ms();
    const bool restore = detail_due_ms_ >= 0 && now_ms >= detail_due_ms_;
    const bool settle = restore || (!front_pending_ && settle_ms >= 0 && now_ms >= settle_ms);
    const bool refine = !p_.always_packed && blocks_shown_ && !front_pending_ && now_ms >= refine_due_ms_;
    /* Held tiles no longer hidden go now, whatever the frame clock. */
    const bool uncover = uncovering();
    const bool due = clock_.due(now_ms) && now_ms >= spacing_due_ms_;
    waiting_clock_ = p_.native_detail && p_.always_packed && p_.map_updates &&
                     front_pending_ && !due && !parked_ && !uncover;
    if (!(front_pending_ || settle || refine || uncover) || (!due && !parked_ && !uncover))
        return Stage::Idle;
    const bool paced = pacer_.ready(now_ms);
    if (!paced && !(force_ && uncover)) {
        held_budget_++;
        if (p_.native_detail)
            pressure_until_ = now_ms + 250;
        return Stage::Idle;
    }
    /* A forced write (compositor.h) hides nothing. With packed blocks it is
     * the newest frame packed, the atlas hidden until a write the budget
     * allows brings it back exact; without, every changed tile, the held
     * ones with it. */
    if (p_.native_detail || (p_.stats && p_.map_updates && p_.always_packed))
        stage_us_ = steady_us_now();
    if (p_.native_detail && p_.stats)
        stage_cpu_ = thread_cpu_us();
    if (p_.native_detail && published_slots_ && load_.due(now_ms)) {
        int64_t wait_us = -1;
        if (FILE *f = std::fopen("/proc/thread-self/schedstat", "re")) {
            unsigned long long run, wait;
            if (std::fscanf(f, "%llu %llu", &run, &wait) == 2) {
                wait_us = wait / 1000;
                ++timing_.sampled;
            }
            std::fclose(f);
        }
        load_.sample(now_ms, wait_us);
    }
    const StageTimes::Mark m = step_start();
    const Stage s = stage_write(now_ms, paced);
    step_end(Step::Stage, m);
    return s;
}

/* A forced write (compositor.h) hides nothing. With packed blocks it is the
 * newest frame packed, the atlas hidden until a write the budget allows
 * brings it back exact; without, every changed tile, the held ones with
 * it. */
Stage VideoLayer::stage_write(int64_t now_ms, bool paced)
{
    const bool restore = detail_due_ms_ >= 0 && now_ms >= detail_due_ms_;
    const bool use_rd = p_.rd && p_.pair_ids() && p_.can_filter() && dictionary_ && cache_ &&
                        front_pending_ && !repeated_ && !first_ && !buffer_stale_ && paced && !hiding_ && !restore;
    // With three published slots the original can stay immutable until
    // superseded. The producer still has its two normal slots. A retry,
    // settle, source transition or reattach materializes the original.
    if (!use_rd || published_slots_ < 3 || p_.level_bits || filter_changes_)
        take_slot();
    if (p_.native_detail)
        plan_slot_us_ = steady_us_now() - stage_us_;
    forced_write_ = !paced;
    if (forced_write_) {
        /* Held tiles the newest frame no longer differs from past the
         * threshold are as the planner leaves quiet ones: no write. */
        const StageTimes::Mark m = step_start();
        const bool differ = held_differ();
        step_end(Step::Tiles, m);
        if (!differ) {
            forced_write_ = false;
            return Stage::Idle;
        }
        hiding_ = false;
        if (p_.pan_blocks && !first_ && !p_.always_packed)
            return stage_blocks(now_ms, front_pending_);
    }
    if (restore) {
        // A deadline also applies if the producer only sends repeats.
        buffer_stale_ = true;
        repeated_ = false;
        detail_due_ms_ = -1;
        over_bytes_ = false;
    }
    if (use_rd) {
        block_src_.resize(atlas_bytes_);
        block_mask_.resize(MapRD::cols * MapRD::height / 4);
        crk::PackRun run;
        auto prepare = [](void *context, unsigned first, unsigned end) {
            auto &v = *static_cast<VideoLayer *>(context);
            const auto *src = v.slot_ ? v.shared_frame_ : v.front_.data();
            MapRD::prepare(src, v.shown_.data(), v.block_src_.data(), v.block_mask_.data(),
                           v.rd_cost_, first, end);
            // The Y and both chroma strips for these rows are complete.
            // Fit them in the same job before claiming another strip.
            // Keep the full fit when entering RD or recovering the bank.
            if (CR_MAP_FUSE_ROWS && v.rd_packed_)
                crk::pack_motion_rows(v.block_src_.data(), v.block_mask_.data(),
                                      v.packed_.data(), first, end);
        };
        if (!rd_scan_.share()) {
            run.caller_rows = MapRD::height / 4;
            prepare(this, 0, run.caller_rows);
        } else {
            crk::run_map_rows(prepare, this, run);
            rd_scan_.observe(run.elapsed_us, run.join_us, run.helper_rows, run.caller_rows + run.helper_rows);
            timing_.scan_p95 = rd_scan_.p95;
            timing_.scan_p99 = rd_scan_.p99;
        }
        timing_.scan_caller_rows += run.caller_rows;
        timing_.scan_helper_rows += run.helper_rows;
        timing_.scan_join_us += run.join_us;
        timing_.scan_helper_cpu_us += run.helper_cpu_us;
        timing_.scan_helper_wait_us += run.helper_wait_us;
        timing_.plan_parallel += run.threads > 1;
        ++timing_.rd_plans;
        timing_.rd_borrowed += slot_ != nullptr;
        front_.swap(block_src_);
        rd_ready_ = true;
        const auto status = stage_exact(now_ms, true);
        rd_ready_ = false;
        front_.swap(block_src_);
        staged_.filtered = true;
        if (status == Stage::Wrote || detail_due_ms_ < 0)
            detail_due_ms_ = now_ms + std::min(250, p_.dirty_settle_ms);
        return status;
    }
    if (p_.can_filter() && dictionary_ && cache_ && front_pending_ && !repeated_ && !first_ && !buffer_stale_ &&
        (over_bytes_ || detail_due_ms_ >= 0)) {
        const auto start = steady_us_now();
        // block_src_ is otherwise unused for an always-packed panel.
        block_src_.resize(atlas_bytes_);
        // A large direct upload can just be decoder noise. First let the
        // narrow filter rebuild the dictionary. Escalate only if indexed
        // traffic exceeds the budget, then keep the same grid until rest.
        compact_filter_ = (detail_due_ms_ >= 0 && compact_filter_) ||
                          (p_.pair_ids() && over_bytes_ && map_.indexed(0));
        if (!filter_changes_)
            filter_changes_.reset(new map_denoise::Changes);
        timing_.filter_reused += filter_changes_->apply(front_.data(), block_src_.data(), compact_filter_);
        front_.swap(block_src_);
        // Rebase once on entering the filter after an expensive direct
        // picture. Otherwise quiet chroma retains decoder noise for up to
        // a second, filling the dictionary even after filtering starts.
        if (p_.pair_ids() && detail_due_ms_ < 0 && !map_.indexed(0))
            buffer_stale_ = true;
        timing_.filter_us += steady_us_now() - start;
        ++timing_.filtered;
        const auto status = stage_exact(now_ms, true);
        front_.swap(block_src_);
        staged_.filtered = true;
        // Even when filtering made a new frame identical, its original
        // may still differ. Repeated idle offers must not move the deadline.
        if (status == Stage::Wrote || detail_due_ms_ < 0)
            detail_due_ms_ = now_ms + std::min(250, p_.dirty_settle_ms);
        return status;
    }
    return stage_exact(now_ms, front_pending_);
}

/* always_packed: the blocks of the picture the plan's atlas rects touch (one
 * block more on every side, which their colours reach) that pack otherwise
 * from front_ than from shown_, packed into the packed buffer in place, in
 * as few rects as their rows give and at most kPackedRects; fill: every
 * block. They are packed from shown_ with the rects copied in (whole: from
 * front_), so the packed buffer stays shown_'s packing. The bytes written;
 * *written false on a refusal. */
static int64_t steady_us_now()
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

/* The marked blocks' rects: each row's runs, a run under one of the same
 * columns in the row above extending its rect; past kPackedRects every cell
 * of 2, then 4, 8 ... blocks a side with a mark is marked whole. */
static void block_runs(std::vector<uint8_t> &mask, uint32_t bw, uint32_t bh, std::vector<PixelRect> *outp,
                       std::vector<size_t> *openp, std::vector<size_t> *nextp)
{
    std::vector<PixelRect> &out = *outp;
    std::vector<size_t> &open = *openp, &next = *nextp;
    for (uint32_t s = 2;; s *= 2) {
        out.clear();
        open.clear();
        // Extending later runs never reduces the rectangle count.
        for (uint32_t by = 0; by < bh && out.size() <= VideoLayer::kPackedRects; by++) {
            next.clear();
            for (uint32_t bx = 0; bx < bw;) {
                if (!mask[(size_t)by * bw + bx]) {
                    bx++;
                    continue;
                }
                const uint32_t x0 = bx;
                while (bx < bw && mask[(size_t)by * bw + bx])
                    bx++;
                size_t i = 0;
                while (i < open.size() && !(out[open[i]].x == x0 && out[open[i]].w == bx - x0))
                    i++;
                if (i < open.size()) {
                    out[open[i]].h++;
                    next.push_back(open[i]);
                } else {
                    out.push_back(PixelRect{x0, by, bx - x0, 1});
                    next.push_back(out.size() - 1);
                }
            }
            open.swap(next);
        }
        if (out.size() <= VideoLayer::kPackedRects)
            break;
        for (uint32_t cy = 0; cy < bh; cy += s)
            for (uint32_t cx = 0; cx < bw; cx += s) {
                const uint32_t x1 = std::min(bw, cx + s), y1 = std::min(bh, cy + s);
                bool any = false;
                for (uint32_t by = cy; by < y1 && !any; by++) {
                    const uint8_t *row = mask.data() + (size_t)by * bw;
                    any = std::find(row + cx, row + x1, 1) != row + x1;
                }
                for (uint32_t by = cy; by < y1 && any; by++)
                    std::fill(mask.data() + (size_t)by * bw + cx, mask.data() + (size_t)by * bw + x1, 1);
            }
    }
}

bool VideoLayer::refit_due(int64_t now_ms) const
{
    if (!p_.palette)
        return false;
    if (palette_.empty() || fit_ms_ < 0 || base_err_ < 0)
        return true;
    if (now_ms - fit_ms_ < kRefitMinMs || recent_px_ < (double)p_.w * p_.h / 8)
        return false;
    return recent_err_ / recent_px_ > base_err_ * 1.5 + kRefitSlack;
}

bool VideoLayer::patch_map(MapUpload &plane, int buffer, const std::vector<PixelRect> &blocks,
                           const std::vector<uint8_t> &source, uint32_t roll, size_t &bytes, const uint8_t *mask)
{
    if (blocks.empty())
        return true;
    const int64_t start = p_.native_detail ? steady_us_now() : 0;
    const int64_t cpu = p_.native_detail && p_.stats ? thread_cpu_us() : -1;
    const bool single = mask && load_.contended();
    timing_.single_pass += single;
    const StageTimes::Mark map_mark = step_start();
    const auto plan = plane.patch(source, blocks, roll, dictionary_, mask, single, p_.stats,
                                  load_.conserve_workers(), rd_ready_);
    step_end(Step::Map, map_mark);
    if (p_.native_detail) {
        timing_.index += steady_us_now() - start;
        if (p_.stats)
            timing_.cpu_index += cpu_delta(cpu, thread_cpu_us());
        timing_.dictionary = plane.index_stats();
        timing_.grouped_writes += plan.grouped_writes;
        timing_.grouped_extra_bytes += plan.grouped_extra_bytes;
    }
    bool ok;
    const size_t accepted = crk::write_rects(
        plane.pixels(0).data(), plane.width(), plane.bpp(), plan.rects, &rect_scratch_,
        [this, buffer](const uint8_t *px, const PixelRect &r) { return g_->write(buffer, r.x, r.y, r.w, r.h, px); },
        &ok);
    bytes += accepted;
    const bool side = &plane == &sides_;
    if (side)
        half_bytes_ += accepted;
    if (!ok || !dictionary_)
        return ok;
    const float indexed = plane.layout(0);
    if (!side && !p_.palette)
        for (int q : edge_quad_[1])
            if (q && !g_->uniform(q, "u_indexed", &indexed, 1))
                return false;
    return g_->uniform(block_quad_, side ? "u_side_indexed" : "u_indexed", &indexed, 1);
}

// Look for a vertical move on changed luma samples. The vote only
// selects a candidate. Never copy a block on the strength of a vote.
static int vertical_offset(const uint8_t *old, const uint8_t *cur, int w, int h)
{
    int score[25] = {}, best = 0, dy = 0, samples = 0;
    for (int y = 48; y < h - 48; y += 37)
        for (int x = w / 4; x < 3 * w / 4; x += 79) {
            const int at = w * y + x;
            if (!std::memcmp(old + at, cur + at, 8))
                continue;
            ++samples;
            for (int i = -12; i <= 12; ++i)
                if (!std::memcmp(old + at + i * 4 * w, cur + at, 8) && ++score[i + 12] > best) {
                    best = score[i + 12];
                    dy = 4 * i;
                }
        }
    // A few accidental matches should not trigger a panel-wide scan.
    return best >= 8 && best * 4 >= samples ? dy : 0;
}

// For a native panel each 16x16 tile is either taken from the new
// atlas or retained from shown_. Check the actual mixture, including
// every chroma neighbour read by rgb_row_span. Copy in source-safe
// order. Mask 2 means upload this block but skip fitting its colours.
static size_t reuse_shift(const uint8_t *old, const uint8_t *cur, int w, int h,
                          const std::vector<PixelRect> &rects, uint8_t *mask, uint8_t *packed)
{
    const int dy = vertical_offset(old, cur, w, h);
    if (!dy)
        return 0;
    const int cols = w / 16;
    std::vector<uint8_t> changed(cols * ((h * 3 / 2 + 15) / 16));
    for (const auto &r : rects)
        for (uint32_t y = r.y; y < r.y + r.h; y += 16)
            std::fill_n(changed.data() + y / 16 * cols + r.x / 16, r.w / 16, 1);
    auto same = [&](int x, int y, int len, int shift) {
        const int at = y * w + x;
        const auto *src = changed[y / 16 * cols + x / 16] ? cur : old;
        return !std::memcmp(src + at, old + at + shift * w, len);
    };
    size_t reused = 0;
    const int bw = w / 4;
    for (int row = 0; row < h / 4; ++row) {
        const int by = dy > 0 ? row : h / 4 - 1 - row;
        const int y = 4 * by;
        if (y == 0 || y + 4 >= h || y + dy <= 0 || y + dy + 4 >= h)
            continue;   // clamped chroma at the boundaries
        for (int x = 0; x < w; x += 16) {
            const int i = by * bw + x / 4;
            if (!mask[i] && !mask[i+1] && !mask[i+2] && !mask[i+3])
                continue;
            bool match = true;
            for (int j = 0; match && j < 4; ++j)
                match = same(x, y+j, 16, dy);
            for (int j = -1; match && j <= 2; ++j) {
                const int cy = h + y / 2 + j;
                for (int cx : {x / 2, x / 2 + w / 2}) {
                    if (!same(cx, cy, 8, dy / 2) || (x + 16 < w && !same(cx + 8, cy, 1, dy / 2))) {
                        match = false;
                        break;
                    }
                }
            }
            if (!match)
                continue;
            std::memcpy(packed + i * 8, packed + (i + dy / 4 * bw) * 8, 32);
            for (int j = 0; j < 4; ++j)
                if (mask[i+j]) {
                    mask[i+j] = 2;
                    ++reused;
                }
        }
    }
    return reused;
}

void VideoLayer::begin_diagnostics(size_t changed)
{
    const int64_t start = steady_us_now();
    diagnostic_blocks_.clear();
    diagnostic_blocks_.reserve(std::min<size_t>(changed, 64));
    const size_t step = std::max<size_t>(1, (changed + 63) / 64);
    size_t ordinal = 0;
    for (size_t i = 0; i < block_mask_.size(); ++i) {
        if (!block_mask_[i])
            continue;
        if (ordinal++ % step)
            continue;
        uint64_t original;
        std::memcpy(&original, packed_.data() + i * 8, 8);
        diagnostic_blocks_.push_back({i, original});
    }
    ++timing_.diagnostic_samples;
    staged_.diagnostic_us = steady_us_now() - start;
}

void VideoLayer::end_diagnostics(const uint8_t *src)
{
    const int64_t start = steady_us_now();
    const unsigned bw = p_.w / 4;
    for (const auto &b : diagnostic_blocks_)
        timing_.chroma.sample(src, p_.w, p_.h, b.index % bw, b.index / bw,
                              packed_.data() + 8 * b.index,
                              reinterpret_cast<const uint8_t *>(&b.original));
    const int64_t region_start = steady_us_now();
    timing_.chroma_us += region_start - start;
    for (const auto &b : diagnostic_blocks_)
        timing_.regions.sample(packed_.data(), p_.w, p_.h, b.index % bw, b.index / bw);
    const int64_t done = steady_us_now();
    timing_.region_us += done - region_start;
    staged_.diagnostic_us += done - start;
}

size_t VideoLayer::write_packed(const std::vector<PixelRect> &rects, bool whole, bool fill, bool refit, int64_t now_ms,
                                 bool *written)
{
    const StageTimes::Mark pack_mark = step_start();
    uint64_t helpers_ns = 0;
    const uint32_t bw = p_.w / 4, bh = p_.h / 4, cw = p_.w / 2;
    const int64_t mark_start = p_.native_detail ? steady_us_now() : 0;
    const bool measure = p_.native_detail && p_.stats;
    int64_t cpu = measure ? thread_cpu_us() : -1;
    size_t marked = 0;
    const bool fused = p_.map_updates && !p_.palette && !fill && !block_mask_.empty();
    if (fused)
        marked = rd_ready_ ? staged_.planned_tiles : std::count(block_mask_.begin(), block_mask_.end(), uint8_t(1));
    else
        block_mask_.assign((size_t)bw * bh, fill ? 1 : 0);
    // The CPU already filters the admitted blocks. Avoid a second atlas
    // snapshot and a redundant GPU comparison on production frames.
    auto mark = [&](uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) {   /* a picture rect */
        const uint32_t bx0 = x0 / 4 ? x0 / 4 - 1 : 0, by0 = y0 / 4 ? y0 / 4 - 1 : 0;
        const uint32_t bx1 = std::min(bw, (x1 + 3) / 4 + 1), by1 = std::min(bh, (y1 + 3) / 4 + 1);
        for (uint32_t by = by0; by < by1; by++)
            for (uint32_t bx = bx0; bx < bx1; bx++) {
                uint8_t &m = block_mask_[(size_t)by * bw + bx];
                if (!m && crk::block_differs(front_.data(), shown_.data(), p_.w, p_.h, bx, by)) {
                    m = 1;
                    ++marked;
                }
            }
    };
    for (const PixelRect &r : rects) {
        if (fill || fused)
            break;
        if (r.y < p_.h)
            mark(r.x, r.y, r.x + r.w, std::min(r.y + r.h, p_.h));
        if (r.y + r.h > p_.h) {   /* chroma rows, U then V side by side: 2 pixels a sample */
            const uint32_t y0 = 2 * (std::max(r.y, p_.h) - p_.h), y1 = 2 * (r.y + r.h - p_.h);
            if (r.x < cw)
                mark(2 * r.x, y0, 2 * std::min(r.x + r.w, cw), y1);
            if (r.x + r.w > cw)
                mark(2 * (std::max(r.x, cw) - cw), y0, 2 * (r.x + r.w - cw), y1);
        }
    }
    // The two encoders share a wire layout but fit different colours.
    // Rebuild all positions when changing encoder, including on recovery.
    if (rd_ready_ != rd_packed_) {
        std::fill(block_mask_.begin(), block_mask_.end(), 1);
        marked = block_mask_.size();
    }
    const bool compact = p_.map_updates && p_.always_packed && !p_.palette && !fill;
    const bool diagnostics = p_.stats && compact && staged_.fresh && !first_ && marked &&
                             now_ms >= diagnostic_due_ms_;
    if (diagnostics) {
        diagnostic_due_ms_ = now_ms + 500;
        begin_diagnostics(marked);
    }
    size_t moved = 0;
    int64_t pack_start = 0;
    if (p_.native_detail) {
        const int64_t shift_start = steady_us_now();
        timing_.mark += shift_start - mark_start - staged_.diagnostic_us;
        if (!rd_ready_ && !rd_packed_ && staged_.fresh && !fill && marked >= block_mask_.size() / 16) {
            // After a miss skip three ordinary updates. A large pan can
            // start at any time and is worth sampling immediately.
            if (skip_shift_ && marked < block_mask_.size() / 2) {
                --skip_shift_;
            } else {
                ++timing_.searches;
                moved = reuse_shift(shown_.data(), front_.data(), p_.w, p_.h, rects,
                                    block_mask_.data(), packed_.data());
                skip_shift_ = moved * 16 < marked ? 3 : 0;
            }
        }
        pack_start = steady_us_now();
        timing_.shift += pack_start - shift_start;
        if (measure) {
            const int64_t next = thread_cpu_us();
            timing_.cpu_prepare += cpu_delta(cpu, next);
            cpu = next;
        }
    }
    // An RD atlas already contains the committed pixels on every skipped
    // block. Transfer ownership without copying the full atlas. The caller
    // restores the unfiltered offer for a retry or the final exact refresh.
    if (rd_ready_)
        shown_.swap(front_);
    else if (!whole)
        crk::copy_rects(shown_.data(), front_.data(), p_.w, 1, rects);
    const uint8_t *src = whole ? front_.data() : shown_.data();
    /* palette: fitted anew from the picture the buffer is to hold, which
     * then is written whole with it (fill) */
    if (p_.palette && refit) {
        const int64_t t0 = steady_us_now();
        palette_.fit(src, p_.w, p_.h);
        fit_us_ += (uint64_t)(steady_us_now() - t0);
        fits_++;
        refitting_ = true;
    }
    /* fovea: the blocks outside the middle columns go to the half-size
     * picture, an 8x8 pixel block there marked where any of its four is */
    const uint32_t hbw = bw / 2, hbh = bh / 2;
    if (p_.fovea) {
        half_mask_.assign((size_t)hbw * hbh, fill ? 1 : 0);
        const uint32_t c0 = fx0_ / 4, c1 = fx1_ / 4;
        for (uint32_t by = 0; by < bh; by++) {
            uint8_t *row = block_mask_.data() + (size_t)by * bw;
            for (uint32_t bx = 0; bx < bw; bx++) {
                if (bx == c0) {
                    bx = c1 - 1;
                    continue;
                }
                if (row[bx])
                    half_mask_[(size_t)(by / 2) * hbw + bx / 2] = 1;
                row[bx] = 0;
            }
        }
    }
    // Keep the previous compact pixels in packed_. A gap merged into
    // a larger upload rectangle does not need a second RGB conversion.
    // Dense frames stay on the parallel full-frame path.
    bool prepared = false;
    size_t converted = 0;
    auto *stats = p_.stats ? &timing_.blocks : nullptr;
    auto pack_cpu = [&](const uint8_t *mask, size_t count) {
        if (!p_.native_detail) {
            crk::PackRun run;
            crk::pack_marked(src, p_.w, p_.h, mask, packed_.data(),
                             mask ? load_.threads(count) : kPackThreads, stats, mask && load_.batch(),
                             times_ ? &run : nullptr);
            if (times_)
                helpers_ns += run.helper_cpu_us * 1000;
            return;
        }
        crk::PackRun run;
        const int64_t start = steady_us_now();
        crk::pack_marked(src, p_.w, p_.h, mask, packed_.data(), load_.choose(count),
                         stats, mask && load_.batch(), &run,
                         load_.severe() ? 2 : load_.contended() ? 1 : 0, count,
                         p_.fit_cache && p_.fit_cache->bytes() ? p_.fit_cache.get() : nullptr);
        if (p_.fit_cache && p_.fit_cache->bytes()) {
            timing_.fit_hits = p_.fit_cache->hits();
            timing_.fit_probes = p_.fit_cache->probes();
        }
        if (run.threads > 1)
            timing_.chunk_rows += run.chunk_rows;
        const uint64_t us = steady_us_now() - start;
        load_.packed(count, run.threads, us);
        auto &totals = timing_.pack_runs[run.threads - 1];
        ++totals.calls;
        totals.blocks += count;
        totals.wall_us += us;
        auto &path = timing_.pack_paths[mask ? (load_.batch() ? 2 : 1) : 0];
        ++path.calls;
        path.blocks += count;
        path.wall_us += us;
        timing_.join_us += run.join_us;
        timing_.pack_helper_cpu_us += run.helper_cpu_us;
        timing_.pack_helper_wait_us += run.helper_wait_us;
        helpers_ns += run.helper_cpu_us * 1000;
        if (load_.severe())
            ++timing_.severe_calls[run.threads - 1];
        if (run.threads == 2) {
            timing_.dual_caller_rows += run.caller_rows;
            timing_.helper_rows += run.helper_rows;
            timing_.late_helpers += !run.helper_rows;
        }
    };
    const bool indexed = compact && cache_ && dictionary_ && map_.indexed(0);
    const bool fitted = CR_MAP_FUSE_ROWS && rd_ready_ && rd_packed_ && fused;
    rd_packed_ = rd_ready_;
    if (rd_packed_) {
        if (!fitted && marked >= 8192 && rd_fit_.share()) {
            struct Fit { const uint8_t *src, *mask; uint8_t *out; } fit{src, block_mask_.data(), packed_.data()};
            crk::PackRun run;
            crk::run_map_rows([](void *context, unsigned first, unsigned end) {
                const auto &v = *static_cast<Fit *>(context);
                crk::pack_motion_rows(v.src, v.mask, v.out, first, end);
            }, &fit, run);
            rd_fit_.observe(run.elapsed_us, run.join_us, run.helper_rows, run.caller_rows + run.helper_rows);
            timing_.fit_p95 = rd_fit_.p95;
            timing_.fit_p99 = rd_fit_.p99;
            timing_.pack_helper_cpu_us += run.helper_cpu_us;
            timing_.pack_helper_wait_us += run.helper_wait_us;
            helpers_ns += run.helper_cpu_us * 1000;
            timing_.join_us += run.join_us;
            timing_.dual_caller_rows += run.caller_rows;
            timing_.helper_rows += run.helper_rows;
            timing_.late_helpers += run.threads > 1 && !run.helper_rows;
        } else if (!fitted) {
            crk::pack_map_motion(src, block_mask_.data(), packed_.data(), true);
        }
        if (stats)
            stats->rgb += marked;
        prepared = true;
        converted = marked;
    } else if (compact) {
        // A published successor can already be rounded during the current
        // fit and index pass. Retry at flush if the producer is still busy.
        if (staged_.fresh && p_.native_detail && marked >= 8192 && !load_.contended())
            prefetch_next(true);
        const size_t changed = marked - moved;
        if (p_.hybrid && p_.w == 1920 && p_.h == 720 && staged_.fresh &&
            p_.hybrid->pack(src, block_mask_, changed, packed_, stats, false, load_)) {
            prepared = true;
            converted = changed + moved;
            moved_ += moved;
        } else if (changed * 4 < block_mask_.size() * 3) {
            // Split large sparse fits across disjoint rows with the existing pool.
            pack_cpu(block_mask_.data(), changed);
            prepared = true;
            converted = changed + moved;
            moved_ += moved;
        }
        if (moved && !indexed)
            std::replace(block_mask_.begin(), block_mask_.end(), uint8_t(2), uint8_t(1));
    }
    // Indexed uploads plan their own rectangles in dictionary space.
    // Keep the exact mask and skip widening and re-hashing its gaps.
    if (indexed)
        packed_out_.assign(1, PixelRect{0, 0, bw, bh});
    else
        block_runs(block_mask_, bw, bh, &packed_out_, &packed_open_, &packed_next_);
    if (p_.fovea)
        block_runs(half_mask_, hbw, hbh, &half_out_, &packed_open_, &packed_next_);
    const std::vector<PixelRect> &out = packed_out_;
    /* Into packed_: all of it on the packing threads, else the marked
     * spans (palette rows still use a single span). */
    const size_t pstride = crk::palette_texels_w(p_.w);   /* palette: an index row's bytes */
    uint64_t err = 0, err_px = 0;
    if (p_.palette) {
        for (uint32_t by = 0; by < bh; by++) {
            const uint8_t *row = block_mask_.data() + (size_t)by * bw;
            uint32_t x0 = 0, x1 = bw;
            while (x0 < bw && !row[x0])
                x0++;
            while (x1 > x0 && !row[x1 - 1])
                x1--;
            if (x0 < x1) {
                err += palette_.pack_rect(src, p_.w, p_.h, x0, by, x1, by + 1,
                                          packed_.data() + (size_t)by * 4 * pstride + (size_t)x0 * 3, pstride);
                err_px += (uint64_t)(x1 - x0) * 16;
            }
        }
        if (p_.fovea && std::find(half_mask_.begin(), half_mask_.end(), 1) != half_mask_.end()) {
            half_src_.resize((size_t)(p_.w / 2) * crk::atlas_height(p_.h / 2));
            crk::half_atlas(src, p_.w, p_.h, half_src_.data());
            const size_t hstride = crk::palette_texels_w(p_.w / 2);
            for (uint32_t hy = 0; hy < hbh; hy++) {
                const uint8_t *row = half_mask_.data() + (size_t)hy * hbw;
                uint32_t x0 = 0, x1 = hbw;
                while (x0 < hbw && !row[x0])
                    x0++;
                while (x1 > x0 && !row[x1 - 1])
                    x1--;
                if (x0 < x1) {
                    err += palette_.pack_rect(half_src_.data(), p_.w / 2, p_.h / 2, x0, hy, x1, hy + 1,
                                              half_packed_.data() + (size_t)hy * 4 * hstride + (size_t)x0 * 3, hstride);
                    err_px += (uint64_t)(x1 - x0) * 16;
                }
            }
        }
    } else if (prepared) {
        size_t covered = 0;
        for (const PixelRect &b : out)
            covered += (size_t)b.w * b.h;
        reused_ += covered - converted;
    } else if (out.size() == 1 && out[0].w == bw && out[0].h == bh) {
        pack_cpu(nullptr, size_t(bw) * bh);
    } else {
        // Two distant changes on a row need not convert or fit the
        // unchanged blocks between them. Use the final merged write runs.
        for (const PixelRect &b : out)
            for (uint32_t by = b.y; by < b.y + b.h; ++by)
                crk::pack_block_rect(src, p_.w, p_.h, b.x, by, b.x + b.w, by + 1,
                                     packed_.data() + ((size_t)by * bw + b.x) * 8, stats);
    }
    if (p_.native_detail && staged_.fresh && marked >= 8192 && !load_.contended())
        prefetch_next(true);
    if (p_.native_detail)
        timing_.pack += steady_us_now() - pack_start;
    if (measure)
        timing_.cpu_pack += cpu_delta(cpu, thread_cpu_us());
    if (diagnostics)
        end_diagnostics(src);
    step_end(Step::Pack, pack_mark, helpers_ns);
    const StageTimes::Mark write_mark = step_start();
    size_t bytes = 0;
    const auto finish_write = [&](size_t result) {
        step_end(Step::Write, write_mark);
        return result;
    };
    *written = true;
    if (p_.palette) {
        /* the recent writes' error, decaying; a fit's first write sets the
         * error the next fit is measured against */
        const int64_t now = now_ms;
        if (refitting_) {
            base_err_ = err_px ? (double)err / err_px : 0;
            recent_err_ = recent_px_ = 0;
            fit_ms_ = palette_at_ms_ = now;
            refitting_ = false;
        } else {
            const double keep = palette_at_ms_ < 0 ? 0 : std::exp2(-(double)(now - palette_at_ms_) / kRefitHalfLifeMs);
            recent_err_ = recent_err_ * keep + (double)err;
            recent_px_ = recent_px_ * keep + (double)err_px;
            palette_at_ms_ = now;
        }
        /* the palette with every write of the whole picture, so a failed
         * one's next write brings it back too */
        if (fill) {
            if (!g_->write(palette_buf_, 0, 0, crk::kPaletteColours, 1, palette_.rgba())) {
                *written = false;
                return finish_write(bytes);
            }
            bytes += crk::kPaletteTextureBytes;
        }
        if (cache_) {
            *written = patch_map(map_, block_buf_[0], out, packed_, roll_, bytes) &&
                       (!p_.fovea || patch_map(sides_, half_buf_, half_out_, half_packed_, roll_ / 2, bytes)) &&
                       (!motion() || set_motion_on(g_));
            return finish_write(bytes);
        }
        /* scroll: the rows rolled (u_roll, set with them); the half-size
         * picture's by half as many */
        auto put = [&](int buf, const std::vector<PixelRect> &rects, const std::vector<uint8_t> &from, size_t stride,
                       uint32_t blocks_w, uint32_t roll, uint32_t rows) {
            for (const PixelRect &b : rects) {
                const size_t rw = (size_t)b.w * 3, n = rw * 4 * b.h;
                const uint8_t *px = from.data() + (size_t)b.y * 4 * stride;   /* whole rows: in place */
                if (b.w < blocks_w) {
                    block_scratch_.resize(n);
                    for (uint32_t y = 0; y < 4 * b.h; y++)
                        std::memcpy(block_scratch_.data() + (size_t)y * rw,
                                    from.data() + (size_t)(4 * b.y + y) * stride + (size_t)b.x * 3, rw);
                    px = block_scratch_.data();
                }
                if (!write_rolled(*g_, buf, 3 * b.x, 3 * b.w, 4 * b.y, 4 * b.h, px, roll, rows, bytes))
                    return false;
            }
            return true;
        };
        if (!put(block_buf_[block_bank_], out, packed_, pstride, bw, roll_, p_.h) ||
            (p_.fovea && !put(half_buf_, half_out_, half_packed_, crk::palette_texels_w(p_.w / 2), hbw, roll_ / 2,
                              p_.h / 2)) ||
            (motion() && !set_motion_on(g_))) {
            *written = false;
            return finish_write(bytes);
        }
        if (p_.fovea)
            for (const PixelRect &b : half_out_)
                half_bytes_ += (size_t)b.w * 3 * 4 * b.h;
        return finish_write(bytes);
    }
    if (cache_) {
        *written = patch_map(map_, block_buf_[0], out, packed_, 0, bytes, indexed ? block_mask_.data() : nullptr);
        return finish_write(bytes);
    }
    for (const PixelRect &b : out) {
        const size_t n = (size_t)b.w * b.h * 8;
        const uint8_t *px = packed_.data() + (size_t)b.y * bw * 8;   /* whole rows: in place */
        if (b.w < bw) {
            block_scratch_.resize(n);
            for (uint32_t y = 0; y < b.h; y++)
                std::memcpy(block_scratch_.data() + (size_t)y * b.w * 8,
                            packed_.data() + ((size_t)(b.y + y) * bw + b.x) * 8, (size_t)b.w * 8);
            px = block_scratch_.data();
        }
        if (!g_->write(block_buf_[block_bank_], 2 * b.x, b.y, 2 * b.w, b.h, px)) {
            *written = false;
            break;
        }
        bytes += n;
    }
    return finish_write(bytes);
}

/* Whether a new frame whose exact write costs raw goes packed: from a share
 * (the HUD's) while the budget's other side is in debt, so the two do not
 * starve each other and a share writing alone goes exact into debt; from
 * the budget itself when raw is more than it allows at that moment. */
static bool pack_now(const crk::UploadPacer &pacer, size_t raw)
{
    return pacer.share() ? pacer.contended() : pacer.allowance() < (int64_t)raw;
}

/* The plan's rectangles go into the one buffer in place; the compositor's
 * one flush then shows them, so the cluster never shows a frame half
 * written. setData's bytes travel raw in the flush: what the budget
 * charges. A new frame whose exact write costs more than the packed one goes
 * packed instead when pack_now() says so, except the layer's first frame in
 * a scene: that goes whole and exact, its bytes charged as debt. */
Stage VideoLayer::stage_exact(int64_t now_ms, bool fresh)
{
    /* A repeat of the picture last staged: its plan would find what that
     * picture's found, nothing to write, unless tiles are due to settle.
     * transient: pan_blocks' packed quad shows (with always_packed the
     * packed quad is the only one, written as the atlas would be). */
    const bool transient = blocks_shown_ && !p_.always_packed;
    const int64_t settle_ms = planner_.settle_due_ms();
    const bool uncover = uncovering();
    if (fresh && repeated_ && !uncover &&
        (transient || (opaque_ && !buffer_stale_ && (settle_ms < 0 || now_ms < settle_ms)))) {
        repeated_ = false;
        ((transient ? motion_.quiet() : planner_.quiet()) ? quiet_ : same_)++;
        if (!transient)
            shown_ms_ = front_ms_;
        front_pending_ = false;
        if (!p_.map_updates || !transient || now_ms < refine_due_ms_)
            return Stage::Idle;
        fresh = false;
    }
    repeated_ = false;
    const bool refine = transient;
    const uint8_t *hidden = hiding_ ? hidden_.data() : nullptr;
    const size_t blk_bytes = crk::block_bytes(p_.w, p_.h);
    if (transient && fresh) {
        const StageTimes::Mark tm = step_start();
        const UploadPlan m = motion_.plan(block_src_.data(), front_.data(), now_ms, nullptr, nullptr, false);
        step_end(Step::Tiles, tm);
        if (m.rects.empty()) {
            (m.quiet_tiles ? quiet_ : same_)++;
            front_pending_ = false;
            if (!p_.map_updates || now_ms < refine_due_ms_)
                return Stage::Idle;
            fresh = false;
        }
    }
    if (fresh)
        refined_rows_ = 0;
    if (fresh && !first_ && p_.pan_blocks && !p_.always_packed && buffer_stale_ && !hidden &&
        front_.size() > blk_bytes && pack_now(pacer_, front_.size())) {
        planner_.reset();
        return stage_blocks(now_ms, fresh);
    }
    /* scroll: a picture that moved up or down is compared with what the
     * buffer holds rolled as far (and the buffer's rows rolled with it) */
    int scrolled = 0;
    if (p_.scroll && fresh && !buffer_stale_ && !first_ && opaque_ && !hidden) {
        scrolled = crk::scroll_estimate(shown_.data(), front_.data(), p_.w, p_.h, kScrollMax);
        if (scrolled) {
            crk::roll_atlas(shown_.data(), p_.w, p_.h, scrolled, &roll_scratch_);
            roll_ = (uint32_t)(((int64_t)roll_ - scrolled) % (int64_t)p_.h + p_.h) % p_.h;
            planner_.reset();   /* its quiet tiles were the picture's before it moved */
        }
    }
    if (hidden)
        held_plan_.assign(planner_.tiles(), 0);
    UploadPlan p;
    const bool pressure = p_.native_detail && fresh && !first_ && !buffer_stale_ && now_ms < pressure_until_;
    size_t budget = 0;
    if (pressure && clock_.fps()) {
        // Keep ten percent for overlays. After a slow write scale down
        // the optional work towards 60% of a frame interval (30 ms at
        // 20 fps). Never defer a deadline, a strong edge or the centre.
        budget = pacer_.limited() ? size_t(pacer_.bytes_per_second()) * 9 / (10 * clock_.fps()) : blk_bytes;
        const uint64_t target = 600000 / clock_.fps();
        if (elapsed_us_ > target)
            // A very heavy frame needs more than one halving to recover.
            // Settling still guarantees that deferred moderate side detail
            // is refreshed, while strong edges, deadlines and the centre
            // remain outside this optional budget.
            budget = std::max(budget / 4, budget * target / elapsed_us_);
    }
    if (!refined_rows_) {
        const StageTimes::Mark m = step_start();
        const unsigned compute = pressure && p_.map_v2 ? cost_.tiles(clock_.fps()) : 0;
        timing_.compute_plans += compute != 0;
        if (rd_ready_) {
            p.dirty_tiles = MapRD::count(block_mask_);
            if (p.dirty_tiles) {
                p.rects.push_back({0, 0, p_.w, atlas_h_});
                p.bytes = front_.size();
            }
        } else {
            p = planner_.plan(shown_.data(), front_.data(), now_ms, hidden, hidden ? held_plan_.data() : nullptr,
                              false, pressure ? p_.h : 0, budget,
                              p_.map_updates && p_.always_packed && !p_.palette ? p_.h : 0,
                              p_.map_updates && p_.always_packed && !p_.palette ? &block_mask_ : nullptr,
                              p_.palette ? 0 : encoded_tile_bytes_q8_, load_.contended(),
                              p_.native_detail && p_.stats, !load_.conserve_workers(), compute);
        }
        if (p_.native_detail) {
            ++timing_.plan_calls;
            timing_.contended += load_.contended();
            timing_.plan_slot += plan_slot_us_;
            timing_.plan_idle += p.rects.empty();
            timing_.plan_parallel += p.parallel_scan;
            timing_.scan_caller_rows += p.scan_caller_rows;
            timing_.scan_helper_rows += p.scan_helper_rows;
            timing_.scan_helper_cpu_us += p.scan_helper_cpu_us;
            timing_.scan_helper_wait_us += p.scan_helper_wait_us;
            timing_.scan_join_us += p.scan_join_us;
            timing_.plan_total[p.parallel_scan] += p.total_us;
            timing_.plan_sample += p.sample_us;
            timing_.plan_scan += p.scan_us;
            timing_.plan_policy += p.policy_us;
            timing_.fast_policy_tiles += p.fast_policy_tiles;
            timing_.plan_merge += p.merge_us;
        }
        step_end(Step::Tiles, m, p.scan_helper_cpu_us * 1000);
    }
    deferred_ += p.deferred;
    if (p_.map_updates && !p_.always_packed && !buffer_stale_ && !p.rects.empty()) {
        const StageTimes::Mark m = step_start();
        trim_map(&p, shown_.data(), front_.data(), p_.w, p_.h);
        step_end(Step::Trim, m);
    }
    hidden_tiles_ += p.hidden_tiles;
    if (p.rects.empty() && opaque_ && !refine && !buffer_stale_ && !scrolled) {
        planned_hidden(false);
        if (uncover)
            uncovers_++;
        if (fresh)
            (p.quiet_tiles ? quiet_ : same_)++;
        shown_ms_ = front_ms_;   /* the buffer is front_ to within the threshold */
        front_pending_ = false;
        return Stage::Idle;
    }
    /* Whole: a plan of most tiles, or a buffer a failed write (or a new
     * scene) left unlike shown_. */
    const bool whole = p.whole || buffer_stale_ || refined_rows_ != 0;
    const size_t raw = whole ? front_.size() : p.bytes;
    /* A repeat arriving as quiet tiles settle can count as a sent
     * frame without showing a second picture. */
    staged_.settle_only = p.settled_tiles && p.settled_tiles == p.dirty_tiles;
    if (fresh && !first_ && p_.pan_blocks && !p_.always_packed && raw > blk_bytes &&
        pack_now(pacer_, raw)) {
        planner_.reset();   /* the atlas is not written: no tile of it is left quiet */
        /* Nor are the held ones written: they stay held, with the hidden
         * tiles this plan found changed. */
        for (size_t i = 0; hidden && i < held_.size(); i++)
            if (hidden_[i] && held_plan_[i] && !held_[i]) {
                held_[i] = 1;
                held_n_++;
            }
        return stage_blocks(now_ms, fresh);
    }
    const std::vector<PixelRect> all{PixelRect{0, 0, p_.w, atlas_h_}};
    staged_.kind = Kind::Exact;
    staged_.fresh = fresh;
    staged_.offered_ms = front_ms_;
    staged_.whole = whole;
    staged_.refine = refine;
    staged_.raw = raw;
    staged_.planned_tiles = p.dirty_tiles;
    if (pressure) {
        staged_.budget_target = budget;
        staged_.budget_tiles = p.optional_admitted;
        staged_.budget_deferred = p.deferred;
    }
    staged_.rects = whole ? all : p.rects;
    staged_.scrolled = scrolled;
    // A whole refine can exceed even a full burst. Keep showing the packed
    // bank until the last strip commits. A new picture invalidates the prefix.
    if (p_.map_updates && refine && !fresh && whole && !pacer_.share()) {
        // Persistent sub-threshold noise could otherwise restart the first
        // strip forever. Fall back to one exact write if its prefix changed.
        const bool changed = refined_rows_ && std::memcmp(shown_.data(), front_.data(), (size_t)refined_rows_ * p_.w);
        if (changed)
            refined_rows_ = 0;
        const uint32_t left = atlas_h_ - refined_rows_;
        const int64_t affordable = changed ? left : pacer_.allowance() / p_.w;
        const uint32_t rows = (uint32_t)std::min<int64_t>(left, std::max<int64_t>(1, affordable));
        staged_.rects[0] = PixelRect{0, refined_rows_, p_.w, rows};
        staged_.raw = (size_t)rows * p_.w;
        if (rows < left)
            staged_.kind = Kind::Refining;
    }
    if (staged_.kind == Kind::Exact)
        settled_ += p.settled_tiles;
    bool written = true;
    if (p_.always_packed) {
        /* the blocks that changed, the buffer whole when stale */
        staged_.packed = true;
        const bool refit = refit_due(now_ms);
        const int64_t start = p_.native_detail ? steady_us_now() : 0;
        const uint64_t pack_before = timing_.pack, index_before = timing_.index;
        const uint64_t before = timing_.mark + timing_.shift + pack_before + index_before;
        const int64_t cpu = p_.native_detail && p_.stats ? thread_cpu_us() : -1;
        const auto tracked = [&] { return timing_.cpu_prepare + timing_.cpu_pack + timing_.cpu_index; };
        const uint64_t tracked_before = tracked();
        staged_.raw = staged_.accepted = write_packed(staged_.rects, whole, buffer_stale_ || refit, refit, now_ms, &written);
        if (p_.native_detail || (p_.stats && p_.map_updates))
            staged_us_ = steady_us_now();
        if (p_.native_detail) {
            if (p_.stats) {
                staged_cpu_ = thread_cpu_us();
                timing_.cpu_plan += cpu_delta(stage_cpu_, cpu);
                const uint64_t total = cpu_delta(cpu, staged_cpu_);
                const uint64_t accounted = tracked() - tracked_before;
                if (total > accounted)
                    timing_.cpu_upload += total - accounted;
            }
            ++timing_.writes;
            timing_.plan += start - stage_us_;
            const uint64_t render_us = staged_us_ - start - staged_.diagnostic_us;
            staged_.planning_us = start - stage_us_;
            staged_.render_us = render_us;
            staged_.pack_us = timing_.pack - pack_before;
            staged_.index_us = timing_.index - index_before;
            pack_us_ += render_us;
            timing_.upload += render_us + before -
                              (timing_.mark + timing_.shift + timing_.pack + timing_.index);
        }
    } else {
        const StageTimes::Mark m = step_start();
        staged_.accepted = crk::write_rects(
            front_.data(), p_.w, 1, staged_.rects, &rect_scratch_,
            [this](const uint8_t *px, const PixelRect &r) { return g_->write(atlas_buf_, r.x, r.y, r.w, r.h, px); },
            &written);
        step_end(Step::Write, m);
    }
    if (!written) {
        refused_++;
        return Stage::Failed;
    }
    if (staged_.kind == Kind::Refining)
        return Stage::Wrote;
    if (p_.scroll) {
        if (scrolled) {
            scrolls_++;
            scroll_rows_ += (uint64_t)std::abs(scrolled);
        }
        if (last_write_ms_ >= 0 && fresh) {
            const double dt = (double)(now_ms - last_write_ms_);
            interval_ms_ = interval_ms_ < 0 ? dt : interval_ms_ * 0.75 + dt * 0.25;
        }
        if (fresh)
            last_write_ms_ = now_ms;
        if (p_.smooth && scrolled > 0 && scrolled <= kGlideMax)
            glide(scrolled, now_ms);
        else if (p_.smooth && (scrolled || whole))
            stop_glide();
    }
    /* A failed flush makes the next write whole, and until it goes the
     * target holds or the packed quad shows: the held tiles can be taken as
     * written now. */
    planned_hidden(whole);
    if (uncover)
        uncovers_++;
    if (!opaque_) {
        opaque_ = true;   /* undone in committed() if the flush fails */
        set_opacity();
    }
    parked_ = false;
    show_blocks(p_.always_packed || (refine ? false : blocks_shown_));
    if (fresh && p_.native_detail)
        prefetch_next();
    return Stage::Wrote;
}

/* Update the bank that is not shown. A refused write or flush leaves
 * the visible bank intact and invalidates the other bank's reference. */
Stage VideoLayer::stage_blocks(int64_t, bool fresh)
{
    if (!ensure_block_resources()) {
        refused_++;
        return Stage::Failed;
    }
    const StageTimes::Mark pack_mark = step_start();
    crk::PackRun run;
    crk::pack_marked(front_.data(), p_.w, p_.h, nullptr, packed_.data(), kPackThreads,
                     nullptr, false, times_ ? &run : nullptr);
    step_end(Step::Pack, pack_mark, run.helper_cpu_us * 1000);
    staged_.kind = Kind::Blocks;
    staged_.fresh = fresh;
    staged_.offered_ms = front_ms_;
    staged_.next_bank = 1 - block_bank_;
    staged_.was_shown = blocks_shown_;
    staged_.was_parked = parked_;
    bool written;
    const int buf = block_buf_[staged_.next_bank];
    if (map_banks()) {
        const StageTimes::Mark map_mark = step_start();
        const UploadPlan plan = map_.plan(packed_, staged_.next_bank, dictionary_);
        step_end(Step::Map, map_mark);
        staged_.raw = plan.bytes;
        const StageTimes::Mark m = step_start();
        staged_.accepted = crk::write_rects(
            map_.pixels(staged_.next_bank).data(), map_.width(), 4, plan.rects, &rect_scratch_,
            [this, buf](const uint8_t *px, const PixelRect &r) { return g_->write(buf, r.x, r.y, r.w, r.h, px); },
            &written);
        step_end(Step::Write, m);
    } else {
        staged_.raw = packed_.size();
        const StageTimes::Mark m = step_start();
        written = g_->write(buf, 0, 0, crk::block_texels_w(p_.w), crk::block_texels_h(p_.h), packed_.data());
        step_end(Step::Write, m);
        staged_.accepted = written ? packed_.size() : 0;
    }
    if (!written)
        refused_++;
    if (written)
        written = bank_quads(block_buf_[staged_.next_bank]);
    if (!written)
        return Stage::Failed;
    if (!opaque_) {
        opaque_ = true;
        set_opacity();
    }
    parked_ = false;   /* the stale atlas is hidden in this flush */
    show_blocks(true);
    return Stage::Wrote;
}

void VideoLayer::committed(bool ok, int64_t now_ms)
{
    const Staged s = std::move(staged_);
    staged_ = Staged();
    const bool forced = forced_write_;
    forced_write_ = false;
    if (s.kind != Kind::None && ok) {
        /* After a forced write nothing is hidden until a write the budget
         * allowed has gone: it started from a positive allowance, so the
         * forced write's debt was repaid. */
        if (forced) {
            no_hide_ = true;
            forced_++;
        } else {
            no_hide_ = false;
        }
    }
    if (s.kind == Kind::None)
        return;
    /* A failed update is retried with the newest frame: packed blocks at the
     * next deadline, an exact write as soon as the budget allows. */
    clock_.sent(now_ms);
    if (!ok && cache_ && p_.always_packed) {
        map_.reset();
        sides_.reset();
    }
    if (s.kind == Kind::Blocks && map_banks())
        map_.commit(s.next_bank, ok);
    if (!ok) {
        cycle_.reset(timing_.cycle);
        failed_++;
        detail_due_ms_ = -1;
        refined_rows_ = 0;
        pacer_.spend(s.accepted);
        if (s.kind == Kind::Blocks) {
            bank_quads(block_buf_[block_bank_]);
            parked_ = s.was_parked;
            show_blocks(s.was_shown);
        } else {
            /* Part of front_ may be in the buffer, unflushed: the next write
             * is whole, and until it goes the target holds its flushes
             * (holds_flush), so the cluster keeps showing the last frame
             * and never a half-written one. The packed quad keeps showing
             * if it was. */
            buffer_stale_ = true;
            stop_glide();   /* the next write is whole, rows as u_roll is now */
            parked_ = !s.refine;
            show_blocks(s.refine ? true : blocks_shown_);
            /* A settle write that failed still has a frame to show: the next
             * deadline writes it whole. */
            if (!s.refine)
                front_pending_ = true;
        }
        if (shown_ms_ < 0 && !blocks_shown_) {
            opaque_ = false;
            set_opacity();
        }
        return;
    }
    if (p_.map_updates && clock_.fps())
        spacing_due_ms_ = now_ms + std::min<int64_t>(16, 500 / clock_.fps());
    const int64_t done = p_.map_updates && p_.always_packed ? steady_us_now() : 0;
    if (p_.native_detail) {
        if (done && p_.stats) {
            const int64_t due_ms = std::max(now_ms + clock_.ms_until_due(now_ms), spacing_due_ms_);
            cycle_.commit(timing_.cycle, s.fresh, stage_us_, done, due_ms * 1000, s.diagnostic_us,
                          timing_.join_us + timing_.scan_join_us + timing_.dictionary.pair_prepare_join_us);
        }
        if (p_.history && s.kind == Kind::Exact && s.packed)
            p_.history->add(id(), done, s.fresh, s.raw, s.planned_tiles, s.planning_us, s.pack_us,
                            s.index_us, s.planning_us + s.render_us, done - staged_us_, held_budget_,
                            load_.severe() ? 2 : load_.contended() ? 1 : 0);
        timing_.flush += done - staged_us_;
        if (p_.stats)
            timing_.cpu_flush += cpu_delta(staged_cpu_, thread_cpu_us());
        if (s.fresh && clock_.fps() && (!first_ || p_.pair_ids()))
            over_bytes_ = pacer_.limited() && s.raw * clock_.fps() > (uint64_t)pacer_.bytes_per_second() * 9 / 10;
        if (s.fresh && !first_ && clock_.fps()) {
            const uint64_t work = staged_us_ - stage_us_ - s.diagnostic_us;
            elapsed_us_ = elapsed_us_ ? (3 * elapsed_us_ + work) / 4 : work;
            load_.frame(elapsed_us_, clock_.fps());
            if (work * clock_.fps() > 600000)
                ++timing_.over;
            if (elapsed_us_ * clock_.fps() > 600000 || over_bytes_)
                pressure_until_ = now_ms + 250;
        }
        if (p_.rd && s.fresh && s.packed && s.filtered && !s.whole)
            rd_cost_.observe(s.raw, s.planning_us + s.render_us, clock_.fps(),
                             pacer_.limited() ? pacer_.bytes_per_second() : 0);
        if (s.fresh && s.packed && !p_.palette && s.planned_tiles) {
            if (p_.map_v2 && !s.whole) {
                timing_.cost_tiles += s.planned_tiles;
                cost_.observe(s.planning_us, s.render_us, s.planned_tiles);
            }
            const uint64_t observed = s.raw * 256 / s.planned_tiles;
            const uint64_t bounded = std::max<uint64_t>(16 * 256, std::min<uint64_t>(1024 * 256, observed));
            encoded_tile_bytes_q8_ = (3 * encoded_tile_bytes_q8_ + bounded) / 4;
            if (s.budget_target) {
                timing_.budget_target += s.budget_target;
                timing_.budget_actual += s.raw;
                timing_.budget_tiles += s.budget_tiles;
                timing_.budget_deferred += s.budget_deferred;
            }
        }
    }
    if (s.fresh) {
        if (p_.stats && p_.map_updates && p_.always_packed)
            timing_.work_us += staged_us_ - stage_us_ - s.diagnostic_us;
        sent_++;
        // now_ms is the loop timestamp from before staging and flush.
        // Use the monotonic clock at both ends for compact map offers.
        age_ms_ += done && offered_us_ >= 0 ? (done - offered_us_ + 500) / 1000
                                           : std::max<int64_t>(0, now_ms - s.offered_ms);
    }
    bytes_ += s.raw;
    pacer_.spend(s.raw);
    if (times_)
        times_->wrote(s.raw, s.fresh);
    if (s.kind == Kind::Refining) {
        crk::copy_rects(shown_.data(), front_.data(), p_.w, 1, s.rects);
        refined_rows_ += s.rects[0].h;
        return;
    }
    refined_rows_ = 0;
    if (s.kind == Kind::Blocks) {
        block_bank_ = s.next_bank;
        if (p_.map_updates)
            packed_front_ = true;
        else
            block_src_.assign(front_.begin(), front_.end());
        motion_.reset();   /* the packed frame is front_: nothing of it is left quiet */
        refine_due_ms_ = now_ms + kRefineMs;
        packed_writes_++;
        front_pending_ = false;   /* buffer_stale_ stays: the atlas still needs a whole write */
        return;
    }
    packed_front_ = false;
    buffer_stale_ = false;
    first_ = false;
    /* shown_ is what the buffer holds: all of front_, or front_ in the
     * written rectangles; front_ stays the newest frame while quiet tiles
     * are left (planner_.quiet()). */
    if (s.whole) {
        // A whole swap displaces either the original or its cached output.
        if (filter_changes_)
            filter_changes_->reset();
        shown_.swap(s.filtered ? block_src_ : front_);
        front_stale_ = !s.filtered;
        if (!s.filtered)
            detail_due_ms_ = -1;
        planner_.reset();
    } else if (!s.packed) {   /* a packed write copied its rects into shown_ (write_packed) */
        crk::copy_rects(shown_.data(), front_.data(), p_.w, 1, s.rects);
    }
    if (s.refine) {
        refine_due_ms_ = -1;
        refines_++;
    }
    if (s.packed) {   /* always_packed: shown_ is what the packed buffer holds */
        packed_writes_++;
    } else {
        (s.whole ? whole_writes_ : partial_writes_)++;
        rects_ += s.rects.size();
    }
    shown_ms_ = front_ms_;
    front_pending_ = false;
}

int64_t VideoLayer::wake_in_ms(int64_t now_ms) const
{
    if (!g_ || !drawn_)
        return -1;
    int64_t best = -1;
    auto at = [&](int64_t w) {
        if (w > 0 && (best < 0 || w < best))
            best = w;
    };
    const int64_t cw = std::max(clock_.ms_until_due(now_ms), spacing_due_ms_ - now_ms);
    if (hold_until_ms_ >= 0 && front_pending_ && picture_ms_ == hold_from_ms_ && now_ms < hold_until_ms_ &&
        !uncovering() && !holds_flush()) {
        at(hold_until_ms_ - now_ms);
    } else if (front_pending_) {
        // The last render saw a future deadline, but other layers or
        // reporting may have crossed it before poll. Request one short
        // wake, respecting any upload debt. stage clears the hint when
        // due, even when the pacer then refuses the frame.
        at(waiting_clock_ && !cw ? std::max<int64_t>(1, pacer_.wait_ms(now_ms)) : cw);
    }
    const int64_t settle_ms = planner_.settle_due_ms();
    if (detail_due_ms_ >= 0)
        at(std::max(detail_due_ms_ - now_ms, cw));
    if (!front_pending_ && settle_ms >= 0)
        at(std::max(settle_ms - now_ms, cw));
    if (!p_.always_packed && blocks_shown_ && !front_pending_ && refine_due_ms_ >= 0)
        at(std::max(refine_due_ms_ - now_ms, cw));
    return best;
}

WriteStats VideoLayer::write_stats() const
{
    WriteStats w;
    w.frames = sent_;
    w.age_ms = age_ms_;
    w.bytes = bytes_;
    w.failed = failed_;
    w.holds = held_budget_;
    return w;
}

size_t VideoLayer::buffer_bytes() const
{
    if (!g_)
        return 0;
    if (p_.palette)
        return (block_buf_[0] ? crk::palette_bytes(p_.w, p_.h) : 0) + (palette_buf_ ? crk::kPaletteTextureBytes : 0) +
               (half_buf_ ? crk::palette_bytes(p_.w / 2, p_.h / 2) : 0);
    const size_t b = crk::block_bytes(p_.w, p_.h);
    if (p_.always_packed)
        return block_buf_[0] ? b : 0;
    return atlas_bytes_ + (block_buf_[0] ? b : 0) + (block_buf_[1] ? b : 0);
}

std::string VideoLayer::stats() const
{
    char b[400];
    std::snprintf(b, sizeof b,
                  "%s%llu sent, %llu unchanged, %llu within threshold, %llu superseded, %llu settled, %llu failed "
                  "(%llu refused), %llu KB, %llu whole, %llu partial, %llu rects, %llu packed, %llu back to exact, "
                  "%llu budget holds",
                  source_ ? "drawn by the target's composite; " : "", (unsigned long long)sent_,
                  (unsigned long long)same_, (unsigned long long)quiet_,
                  (unsigned long long)superseded_, (unsigned long long)settled_, (unsigned long long)failed_,
                  (unsigned long long)refused_, (unsigned long long)(bytes_ / 1024),
                  (unsigned long long)whole_writes_, (unsigned long long)partial_writes_, (unsigned long long)rects_,
                  (unsigned long long)packed_writes_, (unsigned long long)refines_,
                  (unsigned long long)held_budget_);
    std::string s = b;
    if (p_.native_detail) {
        s += ", native: " + std::to_string(deferred_) + " side tiles deferred, " +
             std::to_string(reused_) + " merged blocks reused, " + std::to_string(moved_) +
             " shifted blocks reused, " + std::to_string(pack_us_ / 1000) +
             " ms packing and staging";
    }
    if (p_.map_updates) {
        s += ", map: ";
        s += !cache_ ? "direct" : map_.layout(block_bank_) == 4 ? "temporal" :
             map_.layout(block_bank_) == 3 ? "squares" :
             map_.paired(block_bank_) ? "paired" : map_.indexed(block_bank_) ? "indexed" : "sparse";
        if (p_.fovea && cache_)
            s += sides_.indexed(0) ? ", sides indexed" : ", sides sparse";
    }
    if (p_.palette) {
        char q[200];
        std::snprintf(q, sizeof q,
                      ", palette: %u colours, %llu fits (%.1f ms on average, %zu bins the last), error %.1f after "
                      "the last fit, %.1f in recent writes",
                      palette_.size(), (unsigned long long)fits_, fits_ ? fit_us_ / 1000.0 / fits_ : 0.0,
                      palette_.bins(), base_err_ < 0 ? 0.0 : base_err_,
                      recent_px_ > 0 ? recent_err_ / recent_px_ : 0.0);
        s += q;
        if (motion()) {
            std::snprintf(q, sizeof q, ", %llu scrolled (%llu rows), %llu glides, %llu KB of borders at half size",
                          (unsigned long long)scrolls_, (unsigned long long)scroll_rows_, (unsigned long long)glides_,
                          (unsigned long long)(half_bytes_ / 1024));
            s += q;
        }
    }
    if (clock_.fps() != p_.fps)
        s += ", at most " + std::to_string(clock_.fps()) + " a second for another client (others_fps)";
    if (!hidden_tiles_)
        return s;
    char h[96];
    std::snprintf(h, sizeof h, ", %llu tiles left hidden, %llu uncovered (%llu forced)",
                  (unsigned long long)hidden_tiles_, (unsigned long long)uncovers_, (unsigned long long)forced_);
    return s + h;
}

}  // namespace crs
