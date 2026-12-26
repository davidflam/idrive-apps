// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
#include "map_feeds.h"

#include <algorithm>
#include <cstdio>

#include "log.h"

namespace woc {

namespace {

/* One source of truth for every probe mode which creates cluster video.
 * prepare and K deliberately have no geometry and therefore no feed. */
bool panel_probe_rect(const std::string &mode, MapRect *rect)
{
    if (mode == "G" || mode == "H" || mode == "L" || mode == "M" || mode == "N" || mode == "O")
        *rect = MapRect{0, 0, 1920, 646};
    else if (mode == "I")
        *rect = MapRect{0, 0, 1920, 624};
    else if (mode == "J")
        *rect = MapRect{416, 120, 1088, 480};
    else if (mode == "P")
        *rect = MapRect{0, 0, 1920, 720};
    else
        return false;
    return true;
}

bool panel_probe_test(const std::string &mode)
{
    MapRect unused;
    return mode == "K" || panel_probe_rect(mode, &unused);
}

bool panel_probe_video(const std::string &mode)
{
    MapRect unused;
    return panel_probe_rect(mode, &unused);
}

}   // namespace

MapFeeds::MapFeeds(const FeedConfig &base, bool cluster, bool hud, unsigned hud_fps)
    : base_(base), hud_fps_(hud_fps), cluster_on_(cluster), hud_on_(hud), frame_w_(base.video.w),
      frame_h_(base.video.h)
{
    if (base_.target.empty())
        base_.target = "map";   /* the cluster's: map, or panel (cluster_target) */
    follow();
}

void MapFeeds::follow()
{
    /* A feed made while the other is there starts from its newest picture:
     * the HUD's is made first, so it can still take the cluster's. */
    MapRect probe_rect;
    const bool probe_video = panel_probe_rect(panel_probe_, &probe_rect);
    const bool cluster_on = cluster_on_ && !bmw_route_ && (panel_probe_.empty() || probe_video);
    const bool hud_on = hud_on_ && !bmw_route_;
    if (hud_on && !hud_) {
        FeedConfig fc = base_;
        fc.target = "hud";
        fc.full_panel = false;
        fc.full_live = false;
        fc.rect = MapRect();   /* map_rect is the cluster's */
        fc.video.fps = hud_fps_;
        /* pan_blocks as the cluster's: while the cluster's writes wait for
         * the budget, a moving HUD frame goes as packed blocks, a third of
         * the bytes, so with both shown neither starves the other; alone,
         * the HUD goes exact */
        fc.vpp_scale = false;   /* the HUD scales whole frames */
        fc.always_packed = false;   /* cluster map only */
        fc.perf = FeedConfig::Perf();   /* likewise */
        hud_.reset(new MapFeed(fc));
        hud_->set_frame_size(frame_w_, frame_h_, hud_part_);
        hud_->set_stream(live_, frozen_, picture_);
        hud_->changed(id_);
        log_info("hud: on, at most %u frames a second", hud_fps_);
    }
    if (cluster_on != !!cluster_) {
        /* off, its connection closes: the renderer drops its layer and the
         * KOMBI shows its own content again */
        if (cluster_on) {
            FeedConfig fc = base_;
            if (probe_video) {
                fc.cover.clear();
                fc.full_live = true;
                fc.accept_host = false;
                fc.rect = probe_rect;
            }
            cluster_.reset(new MapFeed(fc));
            cluster_->set_frame_size(frame_w_, frame_h_);
            cluster_->set_stream(live_, frozen_, picture_);
            send_card();
            if (hud_ && hud_->latest(&copy_))
                cluster_->hold(&copy_, id_);
        } else {
            if (hud_ && hud_->picture_elsewhere() && cluster_->latest(&copy_))
                hud_->hold(&copy_, id_);
            cluster_.reset();
        }
        log_info("cluster: %s", cluster_on ? "on" : "off");
    }
    if (!hud_on && hud_) {
        /* its connection closes: the renderer drops its layer and lets the
         * HUD's slot go */
        hud_.reset();
        copy_ = std::vector<uint8_t>();
        log_info("hud: off");
    }
}

void MapFeeds::set_cluster(bool on)
{
    cluster_on_ = on;
    if (!on && !panel_probe_.empty()) {
        set_full_live(false);
        set_panel_probe(std::string());
    }
    follow();
}

void MapFeeds::set_hud(bool on)
{
    hud_on_ = on;
    follow();
}

void MapFeeds::set_bmw_route(bool on)
{
    if (on == bmw_route_)
        return;
    if (on && !panel_probe_.empty()) {
        set_full_live(false);
        panel_probe_.clear();
        panel_probe_seen_ = false;
        cluster_.reset();
        log_info("panel probe: BMW's route ends the probe");
    }
    bmw_route_ = on;
    log_info(on ? "BMW's route guides: the map steps aside on the cluster and the HUD"
                : "BMW's route ends: the map back where Show on puts it");
    follow();
}

bool MapFeeds::set_panel_probe(const std::string &mode)
{
    if (!mode.empty() && (!panel_probe_supported() || !cluster_on_ || bmw_route_))
        return false;
    const bool prepare = mode == "prepare";
    const bool test = panel_probe_test(mode);
    if (!mode.empty() && !prepare && !test)
        return false;
    if (test && panel_probe_ != "prepare" && panel_probe_ != mode)
        return false;
    if (mode == panel_probe_)
        return true;

    /* Force a new connection and layer so the probe rect is the layer's
     * geometry from creation, with no normal/hosted layer left to take it
     * over between tests. The HUD connection is deliberately untouched. */
    cluster_.reset();
    panel_probe_ = mode;
    panel_probe_seen_ = false;
    log_info("panel probe: %s", panel_probe_.empty() ? "off" : panel_probe_.c_str());
    follow();
    send_card();
    return true;
}

bool MapFeeds::wants_frames() const
{
    return cluster_ || (hud_ && hud_->takes_frames());
}

bool MapFeeds::unseen() const
{
    const bool hud = hud_ && hud_->takes_frames();
    return (cluster_ || hud) && (!cluster_ || cluster_->unseen()) && (!hud || hud_->unseen());
}

void MapFeeds::set_picture_coming(bool coming)
{
    for (MapFeed *f : {cluster_.get(), hud_.get()})
        if (f)
            f->set_picture_coming(coming);
}

void MapFeeds::set_hud_width(unsigned pct)
{
    base_.hud_width_pct = pct;
    if (hud_)
        hud_->set_hud_width(pct);
}

void MapFeeds::set_hud_offset(int dx, int dy)
{
    base_.hud_offset_x = dx;
    base_.hud_offset_y = dy;
    if (!hud_)
        return;
    hud_->set_hud_offset(dx, dy);
}

void MapFeeds::set_full_live(bool on)
{
    const bool changed = on != base_.full_live;
    base_.full_live = on;
    if (cluster_)
        cluster_->set_full_live(on);
    if (changed)
        send_card();   /* large on the whole panel, else at its size */
}

void MapFeeds::set_panel_layout(bool stepped)
{
    if (!panel_probe_supported() || stepped == panel_layout_stepped_)
        return;
    panel_layout_stepped_ = stepped;
    base_.full_live_rect = stepped ? MapRect{0, 0, 1920, 646} : MapRect();
    log_info("panel layout: %s (%s)", stepped ? "stepped" : "full",
             stepped ? "1920x646, native lower strip preserved" : "1920x720");
    if (cluster_ && panel_probe_.empty())
        cluster_->set_full_live_rect(base_.full_live_rect);
}

void MapFeeds::set_cover(const std::vector<crk::QuadRect> &rects)
{
    base_.cover = rects;
    if (cluster_)
        cluster_->set_cover(rects);
}

void MapFeeds::set_perf(const FeedConfig::Perf &p)
{
    base_.perf = p;
    if (cluster_)
        cluster_->set_perf(p);
}

void MapFeeds::set_hud_keep_shown(bool keep)
{
    base_.hud_keep_shown = keep;
    if (hud_)
        hud_->set_hud_keep_shown(keep);
}

void MapFeeds::set_turn_card(TurnCardSetting::Mode mode)
{
    card_mode_ = mode;
    send_card();
}

void MapFeeds::set_turn_card_theme(TurnCardTheme theme)
{
    if (theme == card_theme_)
        return;
    card_theme_ = theme;
    send_card();
}

void MapFeeds::set_turn_card_size(unsigned pct)
{
    card_size_pct_ = pct;
    send_card();
}

void MapFeeds::set_maneuver(const Maneuver &m)
{
    if (m == maneuver_)
        return;
    maneuver_ = m;
    card_near_ = turn_near_.update(m, turn_near_m_);
    send_card();
}

void MapFeeds::set_turn_near(unsigned metres)
{
    turn_near_m_ = metres;
    const bool near = turn_near_.update(maneuver_, metres);
    if (near == card_near_)
        return;
    card_near_ = near;
    send_card();
}

TurnCardSetting::Mode MapFeeds::card_place() const
{
    const bool top = card_mode_ != TurnCardSetting::Off && cluster_ && cluster_->card_top_only();
    return top ? TurnCardSetting::Top : card_mode_;
}

void MapFeeds::send_card()
{
    if (!cluster_)
        return;
    if (!panel_probe_.empty()) {
        cluster_->set_card(nullptr, 0, 0, TurnCardSetting::Off);
        return;
    }
    const TurnCardSetting::Mode mode = card_place();
    /* drawn large over the map on the whole panel (it is centred there,
     * MapFeed::sync_card), never at a host's place */
    const bool large = cluster_->whole_panel() && !cluster_->hosted_map();
    card_sent_mode_ = mode;
    card_sent_large_ = large;
    /* none to draw, or no map to draw it over: nothing rendered */
    if (card_mode_ == TurnCardSetting::Off || maneuver_.kind == Maneuver::None || !card_has_map()) {
        cluster_->set_card(nullptr, 0, 0, TurnCardSetting::Off);
        return;
    }
    /* below the arrow the compact card, clear of the phone's street name
     * (turn_card.h) */
    const bool compact = mode == TurnCardSetting::Bottom || mode == TurnCardSetting::Band;
    /* the band has room for the card at its own size only */
    const unsigned pct = mode == TurnCardSetting::Band && large ? 100 : card_size_pct_;
    unsigned w, h;
    turn_card_size(compact, large, pct, &w, &h);
    render_turn_card(maneuver_, &card_, compact, large, pct, card_theme_, card_near_);
    cluster_->set_card(&card_, w, h, mode, pct);
}

void MapFeeds::set_guide_hold(bool hold)
{
    base_.guide_hold = hold;
    if (cluster_)
        cluster_->set_guide_hold(hold);
}

size_t MapFeeds::poll_fds(std::vector<pollfd> *fds) const
{
    const size_t first = fds->size();
    for (const MapFeed *f : {cluster_.get(), hud_.get()})
        if (f) {
            fds->push_back(pollfd{f->fd(), (short)(f->fd() >= 0 ? (POLLIN | (f->wants_write() ? POLLOUT : 0)) : 0), 0});
            if (f->scale_fd() >= 0)
                fds->push_back(pollfd{f->scale_fd(), POLLIN, 0});
        }
    return first;
}

bool MapFeeds::connected() const
{
    return (!cluster_ || cluster_->connected()) && (!hud_ || hud_->connected());
}

bool MapFeeds::scaling_busy() const
{
    return (cluster_ && cluster_->scaling_busy()) || (hud_ && hud_->scaling_busy());
}

void MapFeeds::poll(int64_t now_ms)
{
    if (cluster_)
        cluster_->poll(now_ms);
    if (hud_)
        hud_->poll(now_ms);
    follow_card();
    feed_hud(now_ms);
}

bool MapFeeds::poll(int64_t now_ms, const std::vector<pollfd> &fds, size_t first)
{
    bool renderer_ev = false;
    auto revents_for = [&](const MapFeed *f) -> short {
        const int fd = f->fd();
        if (fd < 0)
            return 0;
        for (size_t i = first; i < fds.size(); i++)
            if (fds[i].fd == fd)
                return fds[i].revents;
        return POLLIN | POLLOUT;   /* newly created since poll_fds() */
    };
    for (MapFeed *f : {cluster_.get(), hud_.get()}) {
        if (!f)
            continue;
        const bool was_conn = f->connected();
        const short rev = revents_for(f);
        f->poll(now_ms, rev);
        if ((rev & (POLLIN | POLLHUP | POLLERR)) || f->connected() != was_conn)
            renderer_ev = true;
    }
    follow_card();
    feed_hud(now_ms);
    return renderer_ev;
}

void MapFeeds::follow_card()
{
    if (cluster_ && panel_probe_.empty() &&
        (card_sent_mode_ != card_place() || card_sent_large_ != (cluster_->whole_panel() && !cluster_->hosted_map())))
        send_card();
}

void MapFeeds::feed_hud(int64_t now_ms)
{
    if (cluster_ && hud_ && hud_->takes_frames() && hud_->wants_picture(now_ms) && cluster_->latest(&copy_))
        hud_->offer(&copy_, id_, now_ms);
}

int64_t MapFeeds::wake_in_ms(int64_t now_ms) const
{
    const int64_t c = cluster_ ? cluster_->wake_in_ms(now_ms) : -1, h = hud_ ? hud_->wake_in_ms(now_ms) : -1;
    return c < 0 ? h : h < 0 ? c : std::min(c, h);
}

void MapFeeds::set_frame_size(uint32_t w, uint32_t h, const HudPart &hud)
{
    frame_w_ = w;
    frame_h_ = h;
    hud_part_ = hud;
    for (MapFeed *f : {cluster_.get(), hud_.get()})
        if (f)
            f->set_frame_size(w, h, hud);
}

/* The cluster's without a copy. The HUD's copy of a new picture is made
 * only when its scale is due (feed_hud), so a still map, and pictures
 * between two of its frames, cost the HUD nothing. The HUD alone takes the
 * frame itself. */
void MapFeeds::offer(std::vector<uint8_t> *atlas, uint64_t id, int64_t now_ms)
{
    id_ = id;
    if (!cluster_) {
        if (hud_ && hud_->takes_frames())
            hud_->offer(atlas, id, now_ms);
        return;
    }
    cluster_->offer(atlas, id, now_ms);
    if (hud_)
        hud_->changed(id);
    feed_hud(now_ms);
}

void MapFeeds::offer_part(std::vector<uint8_t> *atlas, uint64_t id, const OutputPart &part, int64_t now_ms)
{
    id_ = id;
    if (cluster_)
        cluster_->offer_part(atlas, id, part, now_ms);
}

void MapFeeds::repeat(uint64_t id, int64_t now_ms)
{
    id_ = id;
    if (cluster_)
        cluster_->repeat(id, now_ms);
    if (hud_)
        hud_->repeat(id, now_ms);
    feed_hud(now_ms);
}

bool MapFeeds::latest(std::vector<uint8_t> *out, uint32_t *w, uint32_t *h, uint64_t *id) const
{
    if (!(cluster_ && cluster_->latest(out)) && !(hud_ && hud_->latest(out)))
        return false;
    *w = frame_w_;
    *h = frame_h_;
    *id = id_;
    /* a layer still at the size before has that size's picture */
    return out->size() == (size_t)frame_w_ * frame_h_ * 3 / 2;
}

void MapFeeds::set_stream(bool live, bool frozen, Picture picture)
{
    const bool was = live_ && !frozen_ && picture_ == Picture::Shown;
    const bool probe_video = panel_probe_video(panel_probe_);
    /* Starting after prepare may briefly have no decoded picture: pictures
     * were deliberately stopped while neither cluster nor HUD wanted them.
     * Accept that creation interval. Once the probe has seen a usable
     * picture, any loss fails closed; loss of the stream itself always does. */
    if (probe_video && (!live || (panel_probe_seen_ && (frozen || picture != Picture::Shown)))) {
        log_warn("panel probe: stream or picture lost; returning to the normal feed");
        set_full_live(false);
        set_panel_probe(std::string());
    } else if (probe_video && live && !frozen && picture == Picture::Shown) {
        panel_probe_seen_ = true;
    }
    live_ = live;
    frozen_ = frozen;
    picture_ = picture;
    if (cluster_)
        cluster_->set_stream(live, frozen, picture);
    if (hud_)
        hud_->set_stream(live, frozen, picture);
    if (was != (live && !frozen && picture == Picture::Shown))
        send_card();   /* the card with the map */
}

FeedStatus MapFeeds::status(const std::string &decode, const std::string &stream) const
{
    FeedStatus s;
    if (cluster_) {
        s = cluster_->status(decode, stream);
    } else {
        s.state = "off";
        s.target = base_.target;
        s.page = decode;
        s.guide_hold = base_.guide_hold;
    }
    s.cluster = cluster_on_;
    s.hud = hud_on_;
    s.bmw_route = bmw_route_;
    if (!hud_) {
        s.hud_state = "off";
    } else {
        const FeedStatus h = hud_->status(decode, stream);
        s.hud_state = h.disabled ? "disabled" : h.state;
        s.hud_standard_pct = h.hud_standard_pct;
        s.hud_max_pct = h.hud_max_pct;
        s.hud_room_x = h.hud_room_x;
        s.hud_room_y = h.hud_room_y;
        if (!cluster_) {
            s.upload_cap_kb = h.upload_cap_kb;
            s.upload_reason = h.upload_reason;
        }
    }
    /* as shown: held to the widest once the renderer says it */
    s.hud_width_pct = s.hud_max_pct && base_.hud_width_pct > s.hud_max_pct ? s.hud_max_pct : base_.hud_width_pct;
    s.hud_keep_shown = base_.hud_keep_shown;
    s.hud_offset_x = hud_ ? hud_->hud_offset_x() : base_.hud_offset_x;
    s.hud_offset_y = hud_ ? hud_->hud_offset_y() : base_.hud_offset_y;
    return s;
}

void MapFeeds::request_report()
{
    if (cluster_)
        cluster_->request_report();
    if (hud_)
        hud_->request_report();
}

std::string MapFeeds::report() const
{
    char line[96];
    std::snprintf(line, sizeof line, "pictures: cluster=%llu hud=%llu\n",
                  (unsigned long long)(cluster_ ? cluster_->offered() : 0), (unsigned long long)(hud_ ? hud_->offered() : 0));
    return line + (cluster_ ? cluster_->report() : std::string()) + (hud_ ? "--- hud\n" + hud_->report() : std::string());
}

}  // namespace woc
