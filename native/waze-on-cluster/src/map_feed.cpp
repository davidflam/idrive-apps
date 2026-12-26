// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
#include "map_feed.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

#include "log.h"
#include "map_geometry.h"
#include "turn_card.h"
#include "yuv_atlas.h"

namespace woc {

const char *const MapFeed::kWaiting = "Waiting for the phone's map";
const char *const MapFeed::kHostHidden = "hidden by the app it is shown in";

namespace {

/* The size of a target in the renderer's hello ("map:1088x480,panel:..."). */
bool target_size(const std::string &targets, const std::string &name, uint32_t *w, uint32_t *h)
{
    std::stringstream ss(targets);
    std::string t;
    while (std::getline(ss, t, ',')) {
        const size_t colon = t.find(':');
        if (colon == std::string::npos || t.compare(0, colon, name) != 0 || colon != name.size())
            continue;
        return std::sscanf(t.c_str() + colon + 1, "%ux%u", w, h) == 2;
    }
    return false;
}

/* The HUD map's widest size on the renderer's backend. */
unsigned hud_max_pct(const std::string &backend)
{
    return backend == "id8" ? kId8HudMaxPct : kHudMaxPct;
}

/* Why always_packed does not apply to a layer (MapFeed::unpacked_why_). */
const char *const kOddSize = "its size is not a multiple of 4";
/* The turn card over a map scaled on the panel (cluster_target = panel, the
 * map in the centre or on the whole panel): its own size, centred over the
 * map. The upper position is never above kPanelCardMinY. The
 * iDrive 7 cluster's hood covers the panel's top centre down to about y 130
 * (on a car's cluster, iX3, 2026-12-11), and its turn signals' arrows, just
 * beside the hood, down to about y 160 (2026-12-12). */
const int kPanelCardTop = 16, kPanelCardMinY = 176;
/* The compact card ends 16 px above the instrument band at y 624. */
const int kPanelCardBottomY = 560;
/* In the band instead (TurnCardSetting::Band), the 504x48 card in the
 * app's black middle strip, x 680-1196, y 658-720: clear of the belt
 * warning on its left and the driving mode on its right, both the
 * cluster's own, and its text on the band's line. */
const int kPanelCardBandX = 686, kPanelCardBandY = 660;
const char *const kNotTaken = "the cluster renderer does not take it";

}  // namespace

MapFeed::MapFeed(const FeedConfig &cfg)
    : cfg_(cfg), tex_w_(cfg.video.w), tex_h_(cfg.video.h), client_("waze-on-cluster", cfg.socket), placed_x_(cfg.hud_offset_x), placed_y_(cfg.hud_offset_y)
{
    client_.on_ready = [this] {
        connected_ = true;
        /* The layer is made again on this connection, so only a refusal on it
         * counts, and no status request is outstanding on it. */
        refused_.clear();
        status_asked_ = false;
        target_states_.clear();   /* each target's comes again on this connection */
        log_info("render: connected to the cluster renderer (%s; %s)", client_.backend.c_str(), client_.targets.c_str());
        /* the target's size in this hello other than the one the layer was
         * made for (cluster-render's HUD found to be the F Series one) */
        uint32_t tw = 0, th = 0;
        const bool resized = layer_ && target_size(client_.targets, cfg_.target, &tw, &th) &&
                             (tw != made_w_ || th != made_h_);
        if (resized)
            log_info("render: %s is %ux%u now (was %ux%u): the map's layer made again for it", cfg_.target.c_str(),
                     tw, th, made_w_, made_h_);
        if (!layer_) {
            make_layer();
        } else if (resized ||
                   (cfg_.always_packed && unpacked_why_ != kOddSize &&
                    (unpacked_why_ == nullptr) != client_.takes_always_packed()) ||
                   layer_fresh_ != client_.takes_fresh_ms() ||
                   layer_motion_ != client_.takes_motion()) {
            /* a cluster-render that takes always_packed or fresh_ms now, or
             * no longer: the layer made again for it, its next write whole */
            remake_layer();
        }
    };
    client_.on_layer = [this](uint32_t ref, const std::string &state, const std::string &reason) {
        if (ref != layer_)
            return;
        if (state != layer_state_ || reason != layer_reason_)
            log_info("render: map %s%s%s", state.c_str(), reason.empty() ? "" : " - ", reason.c_str());
        const bool changed = state != layer_state_;
        layer_state_ = state;
        layer_reason_ = reason;
        if (changed)
            sync_card();   /* the card follows the video's state */
    };
    client_.on_video_work = [this](uint32_t ref, uint64_t work) {
        if (ref == layer_)
            work_us_ = work;
    };
    client_.on_video_holds = [this](uint32_t ref, uint64_t holds) {
        if (ref == layer_)
            holds_ = holds;
    };
    client_.on_video_stats = [this](uint32_t ref, uint64_t frames, uint64_t bytes, uint64_t ms) {
        if (ref != layer_ || !ms)
            return;
        if (cfg_.perf.stats && (cover_ms_ += ms) >= 5000) {
            if (skipped_px_ || masked_px_)
                log_info("render: cover skipped %llu px/s (CPU scale or VPP copy), native masked %llu px/s",
                         (unsigned long long)(skipped_px_ * 1000 / cover_ms_),
                         (unsigned long long)(masked_px_ * 1000 / cover_ms_));
            skipped_px_ = masked_px_ = cover_ms_ = 0;
        }
        map_fps_ = (double)frames * 1000.0 / (double)ms;
        map_kb_ = frames ? (double)bytes / (double)frames / 1024.0 : 0.0;
        if (!adapting_ || resize_due_ || outgoing_ || layer_state_ != "shown" || !lo_.visible)
            return;
        const unsigned target = fps_cap() ? std::min(layer_fps_, fps_cap()) : layer_fps_;
        resize_due_ = resolution_.sample(cap_kb_, target, frames, bytes, ms, holds_, work_us_);
        if (resize_due_)
            log_info("render: adaptive map %u%% -> %u%%, %.1f fps, %.1f KiB/frame, %.1f ms prep/frame, %llu holds, cap %u KiB/s, next step back after %llu s",
                     effective_scale_, resolution_.scale(), map_fps_, map_kb_,
                     frames ? work_us_ / (1000.0 * frames) : 0.0, (unsigned long long)holds_, cap_kb_,
                     (unsigned long long)(resolution_.wait_ms() / 1000));
    };
    client_.on_target = [this](const std::string &t, const std::string &state, const std::string &holder,
                               const std::string &) {
        target_states_[t] = state;
        if (t != drawn_target())
            return;
        target_state_ = state;
        holder_ = holder;
    };
    client_.on_host = [this](const cr::Host &h) {
        if (cfg_.accept_host && h.target == cfg_.target)
            set_host(h);
    };
    client_.on_budget = [this](unsigned cap, unsigned max, const std::string &reason) {
        cap_kb_ = cap;
        max_kb_ = max;
        budget_reason_ = reason;
    };
    client_.on_error = [this](const std::string &op, uint32_t ref, const std::string &reason) {
        if (card_layer_ && ref == card_layer_) {
            /* the map stays as it is without its card */
            log_warn("render: turn card: %s refused: %s", op.c_str(), reason.c_str());
            client_.drop(card_layer_);
            card_layer_ = 0;
            card_refused_ = true;
            return;
        }
        log_error("render: %s refused: %s", op.c_str(), reason.c_str());
        if (op == "layer") {
            refused_ = reason;
            /* the hosted layer refused: on the feed's own target (poll) */
            if (hosted() && ref == layer_) {
                host_unusable_ = true;
                remake_ = true;
            }
        }
    };
    client_.on_status = [this](const std::string &text) {
        report_ = text;
        status_asked_ = false;
    };
}

void MapFeed::make_layer()
{
    part_ = OutputPart();
    gpu_part_ = false;
    uint32_t tw = 0, th = 0;
    if (!target_size(client_.targets, cfg_.target, &tw, &th)) {
        refused_ = "the cluster renderer has no target " + cfg_.target;
        log_error("render: %s", refused_.c_str());
        return;
    }
    made_w_ = tw;
    made_h_ = th;
    show_due_ = false;
    refused_.clear();
    layer_state_ = "stalled";
    layer_reason_.clear();
    target_state_.clear();
    holder_.clear();
    /* Hidden by its host: no layer anywhere, nothing sent. */
    if (hosted() && !host_.shown)
        return;
    /* a new layer: the newest frame whole again, the cover made anew below */
    if (held_new_)
        unmask(&held_);
    cover_v_.clear();
    shape_.cover.reset();
    under_ok_ = false;
    /* The map area: all of the map slot's scene, the centred 1088x480 of a
     * whole-panel one, a fitted centre on the HUD. */
    crk::QuadRect q = quad(tw, th);
    if (cfg_.rect.set() && cfg_.rect.fits(tw, th))
        q = crk::QuadRect{cfg_.rect.x, cfg_.rect.y, cfg_.rect.w, cfg_.rect.h};
    else if (cfg_.rect.set())
        log_warn("render: map_rect %u,%u,%u,%u is outside %s (%ux%u); the map area instead", cfg_.rect.x,
                 cfg_.rect.y, cfg_.rect.w, cfg_.rect.h, cfg_.target.c_str(), tw, th);
    /* The HUD, shown smaller than the decoded frame: the frame is scaled to
     * the size it is shown at (a multiple of 4 wide and high, as the
     * renderer and packed motion need), drawn 1:1 centred where the quad
     * was. On the cluster the KOMBI scales a map_rect itself. */
    cr::VideoOptions vo = cfg_.video;
    scaling_ = panel_scale_ = false;
    const uint32_t sw = q.w & ~3u, sh = q.h & ~3u;
    /* the whole panel's map sent smaller (the app's scale), the frame
     * scaled on the head unit by the worker and enlarged by the renderer
     * to the quad, which stays the panel */
    const bool panel = cfg_.full_panel && !hosted() && cfg_.target == "panel" &&
                       !cfg_.rect.set() && vo.w == tw && vo.h == th;
    adapting_ = panel && cfg_.perf.adaptive && client_.takes_motion();
    resolution_.reset(cfg_.perf.profile);
    resize_due_ = false;
    if (panel) {
        const unsigned goal = adapting_ ? AdaptiveResolution::fps(cfg_.perf.profile) : cfg_.perf.fixed_fps;
        vo.fps = vo.fps ? std::min(vo.fps, goal) : goal;
    }
    panel_fps_ = panel ? vo.fps : 0;
    layer_fps_ = vo.fps;
    const unsigned scale = adapting_ ? resolution_.scale() : cfg_.perf.scale;
    const uint32_t pw = scale > 100 ? (uint32_t)((uint64_t)cfg_.video.w * 100 / scale) & ~7u : 0,
                   ph = scale > 100 ? (uint32_t)((uint64_t)cfg_.video.h * 100 / scale) & ~7u : 0;
    const bool hosted_layout = hosted() && layout();
    if (hosted_layout) {
        /* A layout's picture, hosted: all of it in the host's rect */
        q = crk::QuadRect{0, 0, host_.w, host_.h};
    } else if (hosted()) {
        /* Hosted: the part of the picture the host's src covers where the
         * map would be (q), where that part lands in the host's rect,
         * scaled on the head unit to at most that size. */
        MapRect crop, place;
        if (!host_crop(MapRect{q.x, q.y, q.w, q.h}, cfg_.video.w, cfg_.video.h,
                       MapRect{(uint32_t)host_.src_x, (uint32_t)host_.src_y, host_.src_w, host_.src_h},
                       MapRect{(uint32_t)host_.x, (uint32_t)host_.y, host_.w, host_.h}, &crop, &place)) {
            fall_back("the host's part of " + cfg_.target + " misses the map");
            return;
        }
        const uint32_t dw = (crop.w < place.w ? crop.w : place.w) & ~3u, dh = (crop.h < place.h ? crop.h : place.h) & ~1u;
        if (dw < 64 || dh < 32) {
            fall_back("the map's part in the host's rect is smaller than 64x32");
            return;
        }
        q = crk::QuadRect{place.x, place.y, place.w, place.h};
        vo.w = dw;
        vo.h = dh;
        scaling_ = true;
        shape_ = ScaleShape();
        shape_.w = cfg_.video.w;
        shape_.h = cfg_.video.h;
        shape_.dw = dw;
        shape_.dh = dh;
        shape_.crop_x = crop.x;
        shape_.crop_y = crop.y;
        shape_.crop_w = crop.w;
        shape_.crop_h = crop.h;
        shape_.level_bits = cfg_.video.level_bits;
        if (cfg_.vpp_scale)
            part_ = OutputPart{crop.x, crop.y, crop.w, crop.h, dw, dh};
        log_info("render: hosted on %s: the map's %ux%u at %u,%u, as %ux%u%s", host_.into.c_str(), crop.w,
                 crop.h, crop.x, crop.y, dw, dh, part_.set() ? ", made by VPP (hosted_vpp_scale)" : "");
    } else if (cfg_.target == "hud" && cfg_.scale_down && hud_scales(sw, sh)) {
        /* a layout's part for the HUD: at most its size */
        const MapRect src = shown_part();
        uint32_t dw = sw, dh = sh;
        if (dw > src.w || dh > src.h) {
            dw = src.w & ~3u;
            dh = (uint32_t)((uint64_t)dw * sh / sw) & ~3u;
        }
        q.x += (q.w - dw) / 2;
        q.y += (q.h - dh) / 2;
        q.w = dw;
        q.h = dh;
        vo.w = dw;
        vo.h = dh;
        scaling_ = true;
        shape_ = ScaleShape();
        shape_.w = cfg_.video.w;
        shape_.h = cfg_.video.h;
        shape_.dw = dw;
        shape_.dh = dh;
        if (src.w != cfg_.video.w || src.h != cfg_.video.h) {
            shape_.crop_x = src.x;
            shape_.crop_y = src.y;
            shape_.crop_w = src.w;
            shape_.crop_h = src.h;
        }
        shape_.level_bits = cfg_.scaled_level_bits;
        shape_.radius = cfg_.hud_round_corners ? (dh / 12 > 6 ? dh / 12 : 6) : 0;
        shape_.black = cfg_.hud_black_background;
    } else if (pw >= 64 && ph >= 32 && cfg_.full_panel && drawn_target() == "panel" && !cfg_.rect.set() &&
               cfg_.video.w == tw && cfg_.video.h == th) {
        /* The dashboard usually goes live after creation. Keep the same
         * texture and worker when only the destination quad changes. */
        vo.w = pw;
        vo.h = ph;
        scaling_ = panel_scale_ = true;
        shape_ = ScaleShape();
        shape_.w = cfg_.video.w;
        shape_.h = cfg_.video.h;
        shape_.dw = pw;
        shape_.dh = ph;
        shape_.level_bits = cfg_.video.level_bits;
        /* perf gpu: VPP makes it; the worker stays for the whole frames
         * that come while VPP has not taken the part, or refused it */
        if (cfg_.perf.gpu) {
            part_ = OutputPart{0, 0, cfg_.video.w, cfg_.video.h, pw, ph};
            gpu_part_ = true;
        }
    }
    /* a VPP-made picture is of no use to a layer of another part, or none */
    if (held_part_.set() && held_part_ != part_) {
        held_part_ = OutputPart();
        held_.clear();
        held_new_ = false;
    }
    if (cfg_.always_packed) {
        /* the size first: only the renderer's answer changes on a reconnect */
        const char *why = vo.w % 4 || vo.h % 4 ? kOddSize : !client_.takes_always_packed() ? kNotTaken : nullptr;
        if (why && why != unpacked_why_)
            log_warn("render: always_packed: the map's %ux%u not packed, %s: its updates as pan_blocks decides", vo.w,
                     vo.h, why);
        unpacked_why_ = why;
        vo.always_packed = !why;
        vo.pan_blocks = vo.pan_blocks || vo.always_packed;
    }
    // Compact blocks are the sole packed format, even with old state files.
    vo.palette = vo.scroll = vo.smooth = vo.fovea = vo.upscale = false;
    layer_motion_ = client_.takes_motion();
    effective_scale_ = panel_scale_ ? scale : 100;
    // Only the fixed native panel trades minor side changes for headroom.
    vo.native_detail = panel && !cfg_.perf.adaptive && scale == 100 && vo.always_packed && vo.map_updates;
    vo.stats = layer_motion_ && (cfg_.perf.stats || adapting_);
    map_fps_ = map_kb_ = -1;
    skipped_px_ = masked_px_ = cover_ms_ = 0;
    vo.fresh_ms = client_.takes_fresh_ms() ? kFreshMs : 0;
    layer_fresh_ = vo.fresh_ms != 0;
    lo_ = cr::LayerOptions();
    lo_.target = drawn_target();
    lo_.klass = "content";
    /* the map takes the slot back from the stock map; in a host's scene
     * the scene's owner decides that */
    lo_.contend = !hosted();
    lo_.guide_hold = cfg_.guide_hold;
    lo_.yield = hosted() || cfg_.target != "hud" || !cfg_.hud_keep_shown;
    /* marked as the hosted map, so a theme hosting it from its layers draws
     * it under them (an older renderer ignores the field) */
    lo_.hosted = hosted() ? cfg_.target : std::string();
    lo_.x = hosted_layout ? host_.x : (int)q.x;
    lo_.y = hosted_layout ? host_.y : (int)q.y;
    lo_.w = q.w;
    lo_.h = q.h;
    lo_.visible = live_ && !frozen_ && picture_ == Picture::Shown;
    layer_ = client_.video(lo_, vo);
    if (hosted())
        target_size(client_.targets, host_.into, &tw, &th);
    char sent_at[64] = "";
    if (panel_scale_)
        std::snprintf(sent_at, sizeof sent_at, ", sent at %ux%u (scale %u%%)", vo.w, vo.h, scale);
    log_info("render: map layer on %s (%ux%u), quad %ux%u at %d,%d%s%s%s, source %ux%u, texture %ux%u, sharpen requested %d",
             lo_.target.c_str(), tw, th, q.w,
             q.h, lo_.x, lo_.y,
             part_.set()    ? ", the part made to it by VPP on the GPU"
             : panel_scale_ ? sent_at
             : scaling_     ? ", the frame scaled to it on the head unit"
                            : "",
             vo.always_packed ? ", every update packed (always_packed)" : "",
             vo.stats ? ", with stats" : "", cfg_.video.w, cfg_.video.h, vo.w, vo.h, int(vo.sharpen));
    frame_w_ = vo.w;
    frame_h_ = vo.h;
    update_cover();
    sync_card();
}

void MapFeed::set_card(const std::vector<uint8_t> *rgba, unsigned w, unsigned h, TurnCardSetting::Mode position,
                       unsigned size_pct)
{
    card_refused_ = false;
    if (position == TurnCardSetting::Off || !rgba || !w || !h || rgba->size() != (size_t)w * h * 4) {
        card_px_.clear();
        card_w_ = card_h_ = 0;
        card_position_ = TurnCardSetting::Off;
        sync_card();
        return;
    }
    const bool same_shape = w == card_w_ && h == card_h_ && card_px_.size() == rgba->size();
    if (card_layer_ && same_shape) {
        /* the rows and columns that differ, as one rectangle */
        unsigned x0 = w, y0 = h, x1 = 0, y1 = 0;
        for (unsigned yy = 0; yy < h; yy++) {
            const uint8_t *a = &card_px_[(size_t)yy * w * 4], *b = &(*rgba)[(size_t)yy * w * 4];
            if (!std::memcmp(a, b, (size_t)w * 4))
                continue;
            unsigned l = 0, r = w - 1;
            while (!std::memcmp(a + l * 4, b + l * 4, 4))
                l++;
            while (std::memcmp(a + r * 4, b + r * 4, 4) == 0)
                r--;
            x0 = l < x0 ? l : x0;
            x1 = r > x1 ? r : x1;
            y0 = yy < y0 ? yy : y0;
            y1 = yy;
        }
        if (x0 <= x1) {
            const cr::FrameRect fr = {(uint16_t)x0, (uint16_t)y0, (uint16_t)(x1 - x0 + 1), (uint16_t)(y1 - y0 + 1)};
            std::vector<uint8_t> part((size_t)fr.w * fr.h * 4);
            for (unsigned yy = 0; yy < fr.h; yy++)
                std::memcpy(&part[(size_t)yy * fr.w * 4], &(*rgba)[((size_t)(y0 + yy) * w + x0) * 4], (size_t)fr.w * 4);
            client_.pixels(card_layer_, {fr}, part.data(), part.size());
        }
    } else if (card_layer_) {
        client_.drop(card_layer_);
        card_layer_ = 0;
    }
    card_px_ = *rgba;
    card_w_ = w;
    card_h_ = h;
    card_position_ = position;
    card_size_pct_ = size_pct;
    sync_card();
}

void MapFeed::sync_card()
{
    /* only over a map shown at its picture's size on a cluster target of
     * the feed's own (the card's place is in the picture's pixels) or
     * scaled on the panel, or at the place its host gives the card, and
     * only while that map is shown and its video live: not before its first
     * frame, stalled or refused. Otherwise no layer at all. */
    const bool live = lo_.visible && (outgoing_ || (layer_state_ != "stalled" && layer_state_ != "error" &&
                                                   layer_state_ != "hidden"));
    const bool on_panel = cfg_.full_panel && lo_.target == "panel";
    const bool at_size = lo_.w == cfg_.video.w && lo_.h == cfg_.video.h;
    const bool bottom = card_position_ == TurnCardSetting::Bottom || card_position_ == TurnCardSetting::Band;
    const bool placed = hosted() ? host_.card_w && (host_.card_bottom || !bottom) && layer_state_ != "waiting"
                                 : !layout() && (!scaling_ || panel_scale_) && (on_panel || at_size);
    const bool want = !card_px_.empty() && !card_refused_ && layer_ && live && placed && cfg_.target != "hud";
    if (!want || (card_layer_ && (card_lo_.target != lo_.target || card_lo_.hosted != lo_.hosted))) {
        if (card_layer_)
            client_.drop(card_layer_);
        card_layer_ = 0;
        if (!want)
            return;
    }
    /* The card never asks for the slot, holds it, holds BMW's turn box
     * hidden or keeps the target over the HMI's pop-ups: the video alone
     * decides (the renderer ORs contend and ANDs guide_hold and yield over
     * a target's layers). */
    cr::LayerOptions lo;
    lo.target = lo_.target;
    lo.klass = lo_.klass;
    lo.z = lo_.z + 1;
    lo.contend = false;
    lo.guide_hold = true;
    lo.yield = true;
    lo.w = card_w_;
    lo.h = card_h_;
    if (!hosted() && card_position_ == TurnCardSetting::Band && whole_panel() && lo_.y + (int)lo_.h <= kPanelCardBandY) {
        /* over the band's strips, the app's own layers above the map */
        lo.klass = "overlay";
        lo.z = 3;
        lo.x = kPanelCardBandX;
        lo.y = kPanelCardBandY;
    } else if (on_panel) {
        lo.x = lo_.x + ((int)lo_.w - (int)lo.w) / 2;
        lo.y = bottom && whole_panel() ? kPanelCardBottomY : std::max(lo_.y + kPanelCardTop, kPanelCardMinY);
    } else {
        lo.x = lo_.x + kTurnCardX + ((int)kTurnCardW - (int)lo.w) / 2;
        lo.y = lo_.y + (bottom ? kTurnCardBottomY : kTurnCardTopY);
    }
    // Keep the horizontal centre and the edge nearest the cluster frame fixed.
    lo.sx = lo.sy = card_size_pct_ / 100.0f;
    lo.pivot = true;
    lo.px = card_w_ / 2.0f;
    lo.py = bottom ? card_h_ : 0;
    lo.hosted = lo_.hosted;
    if (hosted()) {
        /* at most as wide as the host's place, and inside its rect */
        const int half = (card_w_ + 1) / 2;
        lo.sx = lo.sy = std::min({lo.sx, host_.card_w / (2.0f * half), host_.h / (float)card_h_});
        const int tall = std::min((int)std::ceil(card_h_ * lo.sy), (int)host_.h);
        lo.x = host_.card_x - half;
        lo.px = half;
        lo.y = bottom ? std::max(host_.card_bottom, host_.y + tall) - (int)card_h_
                                   : std::min(host_.card_top, host_.y + (int)host_.h - tall);
    }
    if (!card_layer_) {
        cr::ImageOptions io;
        io.w = card_w_;
        io.h = card_h_;
        io.fps = 5;
        io.bilinear = true;   /* scaled by the owner's size */
        card_layer_ = client_.image(lo, io);
        if (!card_layer_) {
            card_refused_ = true;
            return;
        }
        client_.pixels(card_layer_, {}, card_px_.data(), card_px_.size());
        card_lo_ = lo;
        log_info("render: turn card on %s, %ux%u at %d,%d", lo.target.c_str(), lo.w, lo.h, lo.x, lo.y);
        return;
    }
    if (lo.x != card_lo_.x || lo.y != card_lo_.y || lo.w != card_lo_.w || lo.h != card_lo_.h ||
        lo.sx != card_lo_.sx || lo.sy != card_lo_.sy || lo.px != card_lo_.px || lo.py != card_lo_.py ||
        lo.klass != card_lo_.klass || lo.z != card_lo_.z) {
        card_lo_ = lo;
        client_.set(card_layer_, lo);
    }
}

void MapFeed::fall_back(const std::string &why)
{
    log_warn("render: %s: the map on %s instead, until the host changes", why.c_str(), cfg_.target.c_str());
    host_unusable_ = true;
    make_layer();
}

void MapFeed::set_host(const cr::Host &h)
{
    if (h == host_)
        return;
    cr::Host map = h;   /* the host's, but for the card's place */
    map.card_x = host_.card_x;
    map.card_top = host_.card_top;
    map.card_bottom = host_.card_bottom;
    map.card_w = host_.card_w;
    const bool card_only = map == host_;
    host_ = h;
    if (card_only) {
        sync_card();   /* the map stays as it is */
        return;
    }
    host_unusable_ = remake_ = card_refused_ = false;
    part_ = OutputPart();   /* the next layer's, if any */
    gpu_part_ = false;
    if (!hosted())
        log_info("render: %s is not hosted any more: the map on its own target", cfg_.target.c_str());
    else
        log_info("render: %s hosted on %s at %ux%u+%d+%d%s", cfg_.target.c_str(), h.into.c_str(), h.w, h.h,
                 h.x, h.y, h.shown ? "" : ", hidden there: nothing sent");
    remake_layer();
}

void MapFeed::retire_layer()
{
    if (outgoing_)
        client_.drop(outgoing_);
    outgoing_ = 0;
    std::vector<uint8_t>().swap(outgoing_vpp_);
}

void MapFeed::uncover_outgoing()
{
    if (outgoing_ && !outgoing_vpp_.empty()) {
        client_.map_cover(outgoing_, "");
        if (client_.frame(outgoing_, &outgoing_vpp_, id_))
            outgoing_vpp_.clear();
    }
}

/* Keep the last picture until the replacement is shown. Never stack
 * transitions. A renderer without room for two layers gets one retry
 * after releasing the old one. Never feed a scaled image back as input. */
void MapFeed::adapt(int64_t now_ms)
{
    if (outgoing_) {
        if (!client_.connected() || !lo_.visible || layer_state_ == "shown")
            retire_layer();
        else if (!refused_.empty() || layer_state_ == "error" || now_ms >= retire_ms_) {
            remake_layer();
            if (!scaling_ && held_new_ && !in_worker_ && !elsewhere_ && !held_.empty()) {
                send_newest();
            }
        }
        return;
    }
    if (!resize_due_ || !sending() || layer_state_ != "shown" || !worker_.idle() ||
        in_worker_ || elsewhere_ || !layer_ || !lo_.visible)
        return;
    keep_newest();
    if (!held_new_ || held_.empty()) {
        remake_layer();
        return;
    }
    outgoing_ = layer_;
    if (gpu_part_ && held_part_.set() && shape_.cover)
        outgoing_vpp_.swap(held_);
    retire_ms_ = now_ms + 1500;
    next_send_ms_ = 0;
    make_layer();
    if (!scaling_ && held_new_)
        send_newest();
}

MapRect MapFeed::shown_part() const
{
    if (cfg_.target == "hud" && hud_part_.set() && hud_part_.x + hud_part_.w <= cfg_.video.w &&
        hud_part_.y + hud_part_.h <= cfg_.video.h)
        return MapRect{hud_part_.x, hud_part_.y, hud_part_.w, hud_part_.h};
    return MapRect{0, 0, cfg_.video.w, cfg_.video.h};
}

void MapFeed::set_frame_size(uint32_t w, uint32_t h, const HudPart &hud)
{
    const HudPart part = cfg_.target == "hud" ? hud : HudPart();
    if (w == cfg_.video.w && h == cfg_.video.h) {
        if (part != hud_part_) {
            hud_part_ = part;
            log_info("render: the HUD shows the layout's %ux%u at %u,%u", part.w, part.h, part.x, part.y);
            remake_layer();
        }
        return;
    }
    hud_part_ = part;
    log_info("render: the map's frames %ux%u (%s): its layer made again for them", w, h,
             w == tex_w_ && h == tex_h_ ? "the map's own" : "a layout's");
    cfg_.video.w = w;
    cfg_.video.h = h;
    /* nothing of the size before goes to the new layer */
    retire_layer();
    held_.clear();
    held_new_ = elsewhere_ = in_worker_ = false;
    held_part_ = OutputPart();
    if (layer_) {
        client_.drop(layer_);
        layer_ = 0;
    }
    if (client_.connected())
        make_layer();
}

void MapFeed::remake_layer()
{
    retire_layer();
    resize_due_ = false;
    if (layer_) {
        keep_newest();
        client_.drop(layer_);
        layer_ = 0;
    }
    if (client_.connected())
        make_layer();
}

/* The HUD's quad of sw x sh (multiples of 4) takes the frame scaled: the
 * whole frame when it is smaller than it, or always a layout's part. */
bool MapFeed::hud_scales(uint32_t sw, uint32_t sh) const
{
    if (sw < 64 || sh < 32)
        return false;
    if (shown_part().w != cfg_.video.w || shown_part().h != cfg_.video.h)
        return true;
    return (sw < cfg_.video.w || sh < cfg_.video.h) && sw <= cfg_.video.w && sh <= cfg_.video.h;
}

/* Where the map goes on a target of tw x th: the kit's fitted rect, or on
 * the HUD with a size set (or the F Series HUD's 480x240), that width (the
 * picture's shape kept, at most the HUD's height), centred; on the HUD then
 * moved by the offset, held inside the scene. */
crk::QuadRect MapFeed::quad(uint32_t tw, uint32_t th) const
{
    if (cfg_.target != "hud" || !cfg_.video.w || !cfg_.video.h) {
        if (cfg_.full_panel && cfg_.full_live && cfg_.full_live_rect.set() && cfg_.full_live_rect.fits(tw, th))
            return crk::QuadRect{cfg_.full_live_rect.x, cfg_.full_live_rect.y,
                                 cfg_.full_live_rect.w, cfg_.full_live_rect.h};
        return crk::map_quad(tw, th, cfg_.video.w, cfg_.video.h, cfg_.full_panel && cfg_.full_live);
    }
    /* the shape of what the HUD shows: the frame, or a layout's part of it */
    const MapRect src = shown_part();
    crk::QuadRect q;
    /* iDrive 8's HUD scene is the HUD's map box itself: a default of its
     * own, not the kit's fitted box */
    const bool f_series = tw == kFSeriesHudWidth && th == kFSeriesHudHeight;
    const unsigned max = hud_max_pct(client_.backend);
    const unsigned pct = cfg_.hud_width_pct ? cfg_.hud_width_pct
                         : client_.backend == "id8" ? kId8HudStandardPct
                         : f_series ? kHudStandardPct : 0;
    if (!pct) {
        q = crk::map_quad(tw, th, src.w, src.h);
    } else {
        uint64_t w = (uint64_t)tw * (pct > max ? max : pct) / 100;
        uint64_t h = (w * src.h + src.w / 2) / src.w;
        if (h > th) {
            h = th;
            w = (h * src.w + src.h / 2) / src.h;
        }
        q = crk::QuadRect{(uint32_t)((tw - w) / 2), (uint32_t)((th - h) / 2), (uint32_t)w, (uint32_t)h};
    }
    const long x = (long)q.x + cfg_.hud_offset_x, y = (long)q.y + cfg_.hud_offset_y;
    const long xmax = (long)tw - (long)q.w, ymax = (long)th - (long)q.h;
    const uint32_t cx = q.x, cy = q.y;
    q.x = (uint32_t)(x < 0 ? 0 : x > xmax ? xmax : x);
    q.y = (uint32_t)(y < 0 ? 0 : y > ymax ? ymax : y);
    placed_x_ = (int)q.x - (int)cx;
    placed_y_ = (int)q.y - (int)cy;
    room_x_ = (int)cx;
    room_y_ = (int)cy;
    return q;
}

void MapFeed::set_hud_offset(int dx, int dy)
{
    if (dx == cfg_.hud_offset_x && dy == cfg_.hud_offset_y)
        return;
    cfg_.hud_offset_x = placed_x_ = dx;
    cfg_.hud_offset_y = placed_y_ = dy;
    uint32_t tw, th;
    /* hosted, the host places it: the offset waits for the HUD's own */
    if (cfg_.target != "hud" || !layer_ || hosted() || !target_size(client_.targets, "hud", &tw, &th))
        return;
    const crk::QuadRect q = quad(tw, th);
    lo_.x = (int)q.x;
    lo_.y = (int)q.y;
    client_.set(layer_, lo_);
    log_info("render: HUD map moved to %u,%u (offset %+d,%+d)", q.x, q.y, placed_x_, placed_y_);
}

bool MapFeed::whole_panel() const
{
    return cfg_.full_panel && cfg_.full_live && cfg_.target == "panel";
}

void MapFeed::set_full_live(bool on)
{
    if (on == cfg_.full_live)
        return;
    cfg_.full_live = on;
    place_panel();
}

void MapFeed::set_full_live_rect(const MapRect &rect)
{
    if (cfg_.full_live_rect.x == rect.x && cfg_.full_live_rect.y == rect.y &&
        cfg_.full_live_rect.w == rect.w && cfg_.full_live_rect.h == rect.h)
        return;
    cfg_.full_live_rect = rect;
    if (cfg_.full_live)
        place_panel();
}

void MapFeed::place_panel()
{
    const bool on = cfg_.full_live;
    if (!on && !outgoing_vpp_.empty())
        uncover_outgoing();
    else
        retire_layer();
    uint32_t tw, th;
    /* a map_rect or a host places it; the HUD's is never on the panel */
    if (!cfg_.full_panel || cfg_.target == "hud" || !layer_ || hosted() || cfg_.rect.set() ||
        !target_size(client_.targets, cfg_.target, &tw, &th))
        return;
    const crk::QuadRect q = quad(tw, th);
    if (!on)
        update_cover();   /* the whole picture sent again before it is seen whole */
    lo_.x = (int)q.x;
    lo_.y = (int)q.y;
    lo_.w = q.w;
    lo_.h = q.h;
    if (outgoing_)
        client_.set(outgoing_, lo_);
    client_.set(layer_, lo_);
    log_info("render: map %s, quad %ux%u at %u,%u", on ? "on the whole panel" : "back in the centre, the gauges shown",
             q.w, q.h, q.x, q.y);
    if (on)
        update_cover();
    sync_card();
}

void MapFeed::set_perf(const FeedConfig::Perf &p)
{
    if (p == cfg_.perf)
        return;
    if (p.adaptive != cfg_.perf.adaptive)
        resolution_ = AdaptiveResolution();
    cfg_.perf = p;
    log_info("render: map performance: stats %d, scale %u%%, adaptive %d, profile %u, fixed fps %u, gpu %d",
             p.stats, p.scale, p.adaptive, p.profile, p.fixed_fps, p.gpu);
    // Explicit profile changes can otherwise allocate two native-size
    // layers simultaneously. Retire first, as for fixed scale changes.
    if (layer_)
        remake_layer();   /* its next write whole */
}

static bool same_cover(const std::vector<crk::QuadRect> &a, const std::vector<crk::QuadRect> &b)
{
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](crk::QuadRect x, crk::QuadRect y) {
        return x.x == y.x && x.y == y.y && x.w == y.w && x.h == y.h;
    });
}

void MapFeed::set_cover(const std::vector<crk::QuadRect> &rects)
{
    if (same_cover(cfg_.cover, rects))
        return;   // dashboard heartbeat, keep the worker's current plan
    cfg_.cover = rects;
    update_cover();
}

/* The cover in the frame's pixels: each rect the panel's readouts hide,
 * moved and scaled as the quad draws the frame, each edge in to a
 * multiple of 4 (the packed blocks, and even for the chroma planes). Only
 * while the map fills the panel. When it changes, the newest frame
 * goes again with what was under the old cover, so what then shows of it
 * is the map, not black. */
void MapFeed::update_cover()
{
    std::shared_ptr<const PanelCover> plan;
    if (layer_ && whole_panel() && !hosted() && (!scaling_ || panel_scale_) && (!part_.set() || gpu_part_) &&
        !cfg_.rect.set() && lo_.x >= 0 && lo_.y >= 0)
        plan = panel_cover({(uint32_t)lo_.x, (uint32_t)lo_.y, lo_.w, lo_.h}, frame_w_, frame_h_, cfg_.cover);
    std::vector<crk::QuadRect> v;
    if (plan)
        v = plan->hidden;
    if (same_cover(v, cover_v_))
        return;
    if (!cover_v_.empty())
        uncover_outgoing();
    // A masked VPP send keeps the original. An unmasked send swapped
    // it into the client. Never replace the former with a black copy.
    if (panel_scale_) {
        if (held_part_.set() && !held_new_ && !shape_.cover && !client_.latest(layer_, &held_))
            held_.clear();
        shape_.cover = plan;
        next_send_ms_ = 0;
        if (!in_worker_ && !elsewhere_ && !held_.empty())
            held_new_ = true;
    } else if (!scaling_ && !elsewhere_ && !in_worker_) {
        if (!held_new_ && layer_ && client_.connected())
            held_new_ = client_.latest(layer_, &held_);
        if (held_new_)
            unmask(&held_);
    }
    if (plan)
        log_info("render: the map under the readouts not sent: %zu rects, %u of the frame's %ux%u pixels",
                 v.size(), plan->pixels, frame_w_, frame_h_);
    else if (!cover_v_.empty())
        log_info("render: the map under the readouts sent again");
    cover_v_.swap(v);
    if (layer_ && cfg_.always_packed && cfg_.video.map_updates) {
        std::string hint;
        for (const auto &r : cover_v_) {
            if (!hint.empty())
                hint += ';';
            hint += std::to_string(r.x) + "," + std::to_string(r.y) + "," +
                    std::to_string(r.w) + "," + std::to_string(r.h);
        }
        client_.map_cover(layer_, hint);
    }
    under_ok_ = false;
    if (!scaling_ && held_new_ && !elsewhere_ && !in_worker_) {
        mask(&held_);
        if (sending() && !unseen())
            send_newest();
    }
}

bool parse_cover(const std::string &text, std::vector<crk::QuadRect> *out)
{
    out->clear();
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find(';', at);
        if (end == std::string::npos)
            end = text.size();
        const std::string one = text.substr(at, end - at);
        unsigned v[4];
        int used = 0;
        if (out->size() >= 16 || sscanf(one.c_str(), "%u,%u,%u,%u%n", &v[0], &v[1], &v[2], &v[3], &used) != 4 ||
            used != (int)one.size() || one[0] < '0' || one[0] > '9' || !v[2] || !v[3] || v[0] >= 1920 ||
            v[1] >= 720 || v[2] > 1920 - v[0] || v[3] > 720 - v[1]) {
            out->clear();
            return false;
        }
        out->push_back(crk::QuadRect{v[0], v[1], v[2], v[3]});
        at = end + 1;
        if (end + 1 == text.size()) {   /* a trailing ";" */
            out->clear();
            return false;
        }
    }
    return true;
}

bool MapFeed::masked(const std::vector<uint8_t> &atlas) const
{
    return !cover_v_.empty() && frame_w_ && atlas.size() == (size_t)frame_w_ * crk::atlas_height(frame_h_);
}

/* The frame black under the cover (full-range BT.601: Y 0, U and V 128),
 * what was there kept in under_: each rect's Y rows, then its U, then V. */
void MapFeed::mask(std::vector<uint8_t> *atlas)
{
    if (!masked(*atlas)) {
        under_ok_ = false;
        return;
    }
    const uint32_t w = frame_w_, h = frame_h_;
    uint8_t *a = atlas->data();
    size_t n = 0;
    for (const crk::QuadRect &r : cover_v_)
        n += (size_t)r.w * r.h * 3 / 2;
    masked_px_ += n * 2 / 3;
    under_.resize(n);
    uint8_t *u = under_.data();
    for (const crk::QuadRect &r : cover_v_) {
        for (uint32_t y = r.y; y < r.y + r.h; y++) {
            memcpy(u, a + (size_t)y * w + r.x, r.w);
            u += r.w;
            memset(a + (size_t)y * w + r.x, 0, r.w);
        }
        for (uint32_t plane = 0; plane < 2; plane++)
            for (uint32_t y = r.y / 2; y < (r.y + r.h) / 2; y++) {
                uint8_t *row = a + (size_t)(h + y) * w + plane * (w / 2) + r.x / 2;
                memcpy(u, row, r.w / 2);
                u += r.w / 2;
                memset(row, 128, r.w / 2);
            }
    }
    under_ok_ = true;
}

/* What mask() kept put back: the newest frame whole. */
void MapFeed::unmask(std::vector<uint8_t> *atlas) const
{
    if (!under_ok_ || !masked(*atlas))
        return;
    const uint32_t w = frame_w_, h = frame_h_;
    uint8_t *a = atlas->data();
    const uint8_t *u = under_.data();
    for (const crk::QuadRect &r : cover_v_) {
        for (uint32_t y = r.y; y < r.y + r.h; y++, u += r.w)
            memcpy(a + (size_t)y * w + r.x, u, r.w);
        for (uint32_t plane = 0; plane < 2; plane++)
            for (uint32_t y = r.y / 2; y < (r.y + r.h) / 2; y++, u += r.w / 2)
                memcpy(a + (size_t)(h + y) * w + plane * (w / 2) + r.x / 2, u, r.w / 2);
    }
}

void MapFeed::set_hud_keep_shown(bool keep)
{
    cfg_.hud_keep_shown = keep;
    const bool yield = hosted() || cfg_.target != "hud" || !keep;
    if (layer_ && lo_.yield != yield) {
        lo_.yield = yield;
        client_.set(layer_, lo_);
        log_info("render: HUD map %s", keep ? "kept shown over BMW's pop-ups" : "gives way to BMW's pop-ups");
    }
}

void MapFeed::set_hud_width(unsigned pct)
{
    if (pct == cfg_.hud_width_pct)
        return;
    cfg_.hud_width_pct = pct;
    uint32_t tw, th;
    /* hosted, the host sizes it: the width waits for the HUD's own */
    if (cfg_.target != "hud" || !layer_ || hosted() || !target_size(client_.targets, "hud", &tw, &th))
        return;
    /* the texture's size changes with it: a new layer at the new size */
    log_info("render: HUD map %u%% wide", pct);
    remake_layer();
}

void MapFeed::set_guide_hold(bool hold)
{
    cfg_.guide_hold = hold;
    if (layer_ && lo_.guide_hold != hold) {
        lo_.guide_hold = hold;
        client_.set(layer_, lo_);
    }
}

void MapFeed::poll(int64_t now_ms, short revents)
{
    if (client_.fd() < 0 || (revents & (POLLIN | POLLOUT | POLLHUP | POLLERR)))
        client_.poll(now_ms);
    if (remake_) {
        remake_ = false;
        log_warn("render: the hosted layer refused: the map on %s instead, until the host changes", cfg_.target.c_str());
        remake_layer();
    }
    adapt(now_ms);
    follow_seen(now_ms);
    follow_await(now_ms);
    keep_layer(now_ms);
    send_pending(now_ms);
    if (connected_ && !client_.connected()) {
        resolution_.restart();
        if (resize_due_)
            remake_layer();
        connected_ = false;
        log_warn("render: the cluster renderer went away; reconnecting");
        /* Its hosts went with it: the layer comes back on the feed's own
         * target, and in the host's scene again once it says so. */
        set_host(cr::Host());
    }
    if (client_.connected()) {
        down_since_ms_ = -1;
    } else if (down_since_ms_ < 0) {
        down_since_ms_ = now_ms;
    } else if (!down_long_ && now_ms - down_since_ms_ >= kUnreachableMs) {
        down_long_ = true;
    }
    if (client_.connected() && down_long_) {
        down_long_ = false;
    }
    show_when_sent();
    sync_card();
    count_second(now_ms);
}

void MapFeed::count_second(int64_t now_ms)
{
    if (now_ms - second_ms_ < 1000)
        return;
    const int rate = second_ms_ ? (int)((int64_t)frames_ * 1000 / (now_ms - second_ms_)) : 0;
    rate_ = rate;
    frames_ = 0;
    second_ms_ = now_ms;
}

bool MapFeed::sending() const
{
    return layer_ && client_.connected() && (lo_.visible || show_due_);
}

/* Counted as the frames the client would send, whether or not they go. */
void MapFeed::offer(std::vector<uint8_t> *atlas, uint64_t id, int64_t now_ms)
{
    if (!panel_scale_)
        mask(atlas);
    if (layer_ && client_.connected()) {
        frames_++;
        offered_++;
    }
    if (scaling_ || !sending() || unseen() || !client_.frame(layer_, atlas, id)) {
        hold(atlas, id);
    } else {
        id_ = id;
        held_new_ = elsewhere_ = in_worker_ = false;
    }
    send_pending(now_ms);
    count_second(now_ms);
}

void MapFeed::offer_part(std::vector<uint8_t> *atlas, uint64_t id, const OutputPart &part, int64_t now_ms)
{
    if (!part_.set() || part != part_)
        return;   /* made for a part the layer no longer shows */
    if (layer_ && client_.connected()) {
        frames_++;
        offered_++;
    }
    hold(atlas, id);
    held_part_ = part;
    send_pending(now_ms);
    count_second(now_ms);
}

void MapFeed::repeat(uint64_t id, int64_t now_ms)
{
    id_ = id;
    if (layer_ && client_.connected()) {
        frames_++;
        offered_++;
    }
    if (sending() && !unseen())
        send_newest();
    count_second(now_ms);
}

void MapFeed::send_newest()
{
    if (!held_new_)
        client_.repeat(layer_, id_);
    else if (!elsewhere_ && (!scaling_ || (held_part_.set() && worker_.idle()))) {
        if (held_part_.set() && panel_scale_ && shape_.cover) {
            if (!masked(held_))
                return;
            scaled_.resize(held_.size());
            shape_.cover->copy(held_.data(), scaled_.data(), frame_w_, frame_h_);
            skipped_px_ += shape_.cover->pixels;
            held_new_ = !client_.frame(layer_, &scaled_, id_);
        } else {
            held_new_ = !client_.frame(layer_, &held_, id_);
        }
    }
}

void MapFeed::send_pending(int64_t now_ms)
{
    uint64_t sid = 0;
    if (worker_.take(&scaled_, &sid, shape_, in_worker_ ? &held_ : nullptr)) {
        const bool returned = in_worker_;
        in_worker_ = false;
        if (returned && !scaling_ && !held_.empty()) {
            held_new_ = true;
            mask(&held_);
            if (sending() && !unseen())
                send_newest();
        } else if (returned && scaled_.empty() && panel_scale_) {
            // A different cover/size invalidates the worker result, not
            // the original. Submit it again even on a motionless map.
            held_new_ = !held_.empty();
            next_send_ms_ = 0;
        } else if (unseen())
            held_new_ = !held_.empty();   /* scaled again when seen */
        else if (!scaled_.empty() && layer_ && scaling_) {
            if (shape_.cover)
                skipped_px_ += shape_.cover->pixels;
            client_.frame(layer_, &scaled_, sid);
        }
    }
    /* A busy worker may have prevented the change in poll(). Take the
     * opportunity before submitting another frame, even on a still map. */
    if (resize_due_)
        adapt(now_ms);
    /* a VPP-made picture goes as it is, after the worker's */
    if (held_part_.set()) {
        if (held_new_ && sending() && worker_.idle() && !unseen() && !awaiting(now_ms)) {
            send_newest();
        }
        return;
    }
    if (!scaling_ || !held_new_ || elsewhere_ || in_worker_ || !sending() || now_ms < next_send_ms_ ||
        !worker_.idle() || unseen() || awaiting(now_ms))
        return;
    if (worker_.submit(&held_, id_, shape_)) {
        held_new_ = false;
        in_worker_ = true;
        unsigned fps = layer_fps_;
        if (fps_cap() && (!fps || fps_cap() < fps))
            fps = fps_cap();
        if (!fps) {
            next_send_ms_ = 0;
        } else {
            const int64_t step = 1000 / (int64_t)fps;
            if (next_send_ms_ <= 0 || now_ms - next_send_ms_ >= step)
                next_send_ms_ = now_ms + step;
            else
                next_send_ms_ += step;
        }
    }
}

void MapFeed::hold(std::vector<uint8_t> *atlas, uint64_t id)
{
    id_ = id;
    held_.swap(*atlas);
    held_new_ = true;
    elsewhere_ = in_worker_ = false;
    held_part_ = OutputPart();
}

void MapFeed::changed(uint64_t id)
{
    id_ = id;
    held_new_ = elsewhere_ = true;
    in_worker_ = false;
}

bool MapFeed::wants_picture(int64_t now_ms) const
{
    return elsewhere_ && held_new_ && sending() && now_ms >= next_send_ms_ && worker_.idle() && !unseen() &&
           !awaiting(now_ms);
}

bool MapFeed::latest(std::vector<uint8_t> *out) const
{
    if (elsewhere_ || in_worker_ || held_part_.set())
        return false;
    if (scaling_ ? held_.empty() : !held_new_) {
        if (!layer_ || scaling_ || !client_.latest(layer_, out))
            return false;
    } else {
        *out = held_;
    }
    unmask(out);   /* the whole picture, for the HUD */
    return true;
}

bool MapFeed::disabled() const
{
    auto d = client_.disabled.find(cfg_.target);
    return client_.connected() && d != client_.disabled.end() && d->second;
}

bool MapFeed::unseen() const
{
    if (hosted() && !host_.shown)
        return true;
    /* The target in a state in which the renderer writes nothing of it; and
     * only for a layer made with fresh_ms, without which the renderer would
     * write a frame from before first when the map is seen again. */
    if (!layer_ || !client_.connected() || !lo_.visible || layer_state_ != "waiting" || !layer_fresh_)
        return false;
    const auto t = target_states_.find(drawn_target());
    return t != target_states_.end() && (t->second == "parked" || t->second == "waiting" || t->second == "unavailable");
}

void MapFeed::follow_seen(int64_t now_ms)
{
    const bool unseen = this->unseen();
    if (unseen == unseen_)
        return;
    unseen_ = unseen;
    log_info("render: the map on %s %s", drawn_target().c_str(),
             unseen ? "is not seen: no frames, the layer kept with repeats" : "is seen: its frames at their rate");
    if (unseen) {
        kept_ms_ = now_ms;
        await_until_ms_ = -1;
        return;
    }
    next_send_ms_ = 0;   /* a layer that scales: the newest picture to the worker now */
    /* The producer's newest picture on its way goes first: the one at hand
     * waits for it, kAwaitMs at most (fresh_ms holds the renderer's older
     * frame meanwhile). */
    if (picture_coming_) {
        await_id_ = id_;
        await_until_ms_ = now_ms + kAwaitMs;
        return;
    }
    send_at_hand();
}

void MapFeed::send_at_hand()
{
    if (!sending())
        return;
    std::vector<uint8_t> copy;
    if (held_new_)
        send_newest();
    else if (client_.latest(layer_, &copy))
        client_.frame(layer_, &copy, id_);
}

bool MapFeed::awaiting(int64_t now_ms) const
{
    return await_until_ms_ >= 0 && id_ == await_id_ && now_ms < await_until_ms_;
}

void MapFeed::follow_await(int64_t now_ms)
{
    if (await_until_ms_ < 0)
        return;
    if (id_ != await_id_) {
        await_until_ms_ = -1;
    } else if (now_ms >= await_until_ms_) {
        await_until_ms_ = -1;
        send_at_hand();
    }
}

int64_t MapFeed::keep_every_ms() const
{
    const int64_t quarter = (int64_t)cfg_.video.stall_ms / 4;
    return quarter > 0 && quarter < kUnseenMs ? quarter : kUnseenMs;
}

void MapFeed::keep_layer(int64_t now_ms)
{
    if (!unseen_ || !layer_ || !client_.connected() || !lo_.visible || now_ms - kept_ms_ < keep_every_ms())
        return;
    client_.repeat(layer_, id_);
    kept_ms_ = now_ms;
}

int64_t MapFeed::wake_in_ms(int64_t now_ms) const
{
    if (outgoing_)
        return std::max<int64_t>(1, std::min<int64_t>(20, retire_ms_ - now_ms));
    if (scaling_ && layer_ && !worker_.idle())
        return worker_.done_fd() >= 0 ? -1 : kScaleWaitMs;
    if (unseen_ && layer_)
        return std::max<int64_t>(1, kept_ms_ + keep_every_ms() - now_ms);
    if (await_until_ms_ >= 0)
        return std::max<int64_t>(1, await_until_ms_ - now_ms);
    if (!scaling_ || !layer_)
        return -1;
    return held_new_ && sending() && !disabled() ? std::max<int64_t>(1, next_send_ms_ - now_ms) : -1;
}

void MapFeed::keep_newest()
{
    if (held_part_.set()) {   /* the layer's last VPP-made picture, for a layer of its part */
        if (!held_new_)
            held_new_ = panel_scale_ && shape_.cover ? !held_.empty() : client_.latest(layer_, &held_);
    } else if (scaling_)
        held_new_ = true;
    else if (!held_new_)
        held_new_ = client_.latest(layer_, &held_);
}

void MapFeed::show_when_sent()
{
    if (!show_due_ || !layer_ || client_.frame_waiting(layer_) || (held_new_ && (scaling_ || elsewhere_)) ||
        in_worker_)
        return;
    show_due_ = false;
    lo_.visible = true;
    client_.set(layer_, lo_);
    sync_card();
}

void MapFeed::set_stream(bool live, bool frozen, Picture picture)
{
    if (live == live_ && frozen == frozen_ && picture == picture_)
        return;
    const char *line = !live                       ? "is not live"
                       : frozen                    ? "froze"
                       : picture == Picture::None  ? "is live, no frame yet"
                       : picture == Picture::Blank ? "is live, its picture blank"
                                                   : "is live, with a picture";
    if (line != stream_line_)   /* frames after the stream ends change only the verdicts */
        log_info("render: CarPlay's cluster stream %s", line);
    stream_line_ = line;
    live_ = live;
    frozen_ = frozen;
    picture_ = picture;
    const bool visible = live && !frozen && picture == Picture::Shown;
    if (!visible) {
        retire_layer();
        resolution_.restart();
        if (resize_due_)
            remake_layer();
    }
    if (!layer_ || (lo_.visible || show_due_) == visible)
        return;
    show_due_ = visible;
    if (visible) {
        if (client_.connected())
            send_newest();
        show_when_sent();
    } else if (lo_.visible) {
        lo_.visible = false;
        client_.set(layer_, lo_);
        sync_card();
    }
}

void MapFeed::request_report()
{
    if (client_.connected() && !status_asked_) {
        client_.request_status();
        status_asked_ = true;
    }
}

bool StatusLog::due(const FeedStatus &s, int64_t now_ms)
{
    const std::string state = s.state + '\n' + s.target;
    if (logged_ && state == state_) {
        if (s.reason == reason_)
            return false;
        if (s.stream_reason || stream_) {
            if (now_ms - stream_ms_ < kStreamMs)
                return false;
            stream_ms_ = now_ms;
        }
    }
    state_ = state;
    reason_ = s.reason;
    stream_ = s.stream_reason;
    logged_ = true;
    return true;
}

FeedStatus MapFeed::status(const std::string &decode, const std::string &stream) const
{
    FeedStatus s;
    s.target = drawn_target();
    s.hosted = hosted();
    s.hud_width_pct = cfg_.hud_width_pct;
    s.hud_offset_x = placed_x_;
    s.hud_room_x = room_x_;
    s.hud_room_y = room_y_;
    s.hud_keep_shown = cfg_.hud_keep_shown;
    s.hud_offset_y = placed_y_;
    s.upload_cap_kb = cap_kb_;
    s.effective_scale = effective_scale_;
    s.upload_reason = budget_reason_;
    s.guide_hold = cfg_.guide_hold;
    auto g = client_.guide_disabled.find(cfg_.target);
    s.guide_disabled = client_.connected() && g != client_.guide_disabled.end() && g->second;
    s.hud_max_pct = client_.connected() ? hud_max_pct(client_.backend) : 0;
    s.hud_standard_pct = client_.connected() && client_.backend == "id8" ? kId8HudStandardPct : 0;
    s.disabled = disabled();
    if (layer_ && cfg_.perf.stats && client_.connected()) {
        s.map_fps = map_fps_;
        s.map_kb = map_kb_;
    }
    char cap[96] = "";
    if (cap_kb_ && cap_kb_ < max_kb_)
        std::snprintf(cap, sizeof cap, ", upload cap %u KB/s", cap_kb_);
    if (!refused_.empty()) {
        s.state = "error";
        s.reason = refused_;
        s.page = decode;
    } else if (!client_.connected()) {
        s.state = down_long_ ? "error" : "starting";
        s.reason = down_long_ ? "cluster renderer not reachable" : "waiting for the cluster renderer";
        s.page = decode;
    } else if (frozen_ && live_) {
        s.state = "frozen";
        s.reason = "the phone's cluster stream froze";
        s.page = decode;
    } else if (!live_) {
        s.state = "idle";
        s.page = decode;
    } else if (picture_ != Picture::Shown) {
        s.state = "idle";   /* the layer hidden: the stock map shows */
        s.page = decode;
        s.reason = stream;
        s.stream_reason = !stream.empty();
        if (stream.empty() && picture_ == Picture::Blank)
            s.reason = kWaiting;
    } else if (hosted() && !host_.shown) {
        s.state = "idle";   /* no layer: nothing sent */
        s.page = decode;
        s.reason = kHostHidden;
    } else if (layer_state_ == "shown" || outgoing_) {
        s.state = "showing";
        char p[400];
        std::snprintf(p, sizeof p, "map — %d frames/s (%s%s)", rate_, decode.c_str(), cap);
        s.page = p;
        s.reason = stream;
        s.stream_reason = !stream.empty();
    } else if (layer_state_ == "waiting" || layer_state_ == "suspended") {
        s.state = "starting";
        s.page = decode;
        if (layer_state_ == "suspended")
            s.reason = "under an alert on the cluster";
        else if (holder_ == "stock")
            s.reason = "the stock map holds the slot";
        else if (holder_ == "foreign")
            s.reason = "another app holds the slot";
        else
            s.reason = layer_reason_;
    } else if (layer_state_ == "error") {
        s.state = "error";
        s.reason = layer_reason_;
        s.page = decode;
    } else {
        s.state = "idle";   /* stalled: no frames yet, or none for idle_ms */
        s.page = decode;
        s.reason = stream;
        s.stream_reason = !stream.empty();
    }
    return s;
}

}  // namespace woc
