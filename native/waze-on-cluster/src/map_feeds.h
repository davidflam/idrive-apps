// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* MapFeeds: the decoded map on the cluster, on the HUD, on both or on
 * neither, as the two settings say.
 *
 * The cluster's feed (map_feed.h), on `map`, is there while the cluster is
 * on; off, nothing of it exists, so the KOMBI shows its own content and no
 * guide hold is asked for. The HUD's is made while the HUD is on, beside
 * the cluster's. Off, nothing
 * of it exists: no connection, no layer, no thread, no copy. With neither,
 * wants_frames() is false: the capture decodes without pictures. With
 * feeds none of which is seen (MapFeed "Unseen"), unseen() is true: the
 * capture makes kUnseenFps pictures a second (picture_pace.h).
 *
 * Each feed is its own connection to the cluster renderer and its own
 * layer, so each slot is asked for, held and released on its own. A new
 * picture goes to the cluster's feed without a copy; the HUD's feed gets a
 * copy of the newest (MapFeed::latest) when its next frame is due, at most
 * hud_fps a second, and scales it on a worker thread to the size it is
 * shown at. A picture the same as the last goes to each feed as a repeat:
 * the cluster's last frame and the HUD's last scaled one again, with no
 * copy and no scaling, so both layers stay fed. cluster-render writes the
 * HUD's frames from the HUD's share of the upload budget (its README.md
 * "Upload budget"): a frame goes while the share has any allowance left,
 * exact, into debt, or as packed 4x4 blocks while it moves and the
 * cluster's writes wait (pan_blocks, as the cluster's), and waits while the
 * share is in debt.
 *
 * The HUD alone takes each frame itself, without a copy, with the whole
 * upload budget, at most hud_fps a second, and repeats as with the cluster.
 * A feed made while the other is there starts from its newest picture.
 *
 * The app's status is the cluster's (state off while it is off), with the
 * HUD's own state beside it (FeedStatus::hud_state): off, disabled as
 * cluster-render reports it, or its feed's state; and bmw_route while BMW's
 * own route keeps both away (set_bmw_route). */
#ifndef WOC_MAP_FEEDS_H
#define WOC_MAP_FEEDS_H

#include <poll.h>
#include <stdint.h>

#include <memory>
#include <string>
#include <vector>

#include "map_feed.h"
#include "turn_card.h"

namespace woc {

class MapFeeds {
public:
    /* base: the cluster's feed; cluster, hud: each on from the start, the
     * HUD at hud_fps frames a second at most. */
    MapFeeds(const FeedConfig &base, bool cluster, bool hud, unsigned hud_fps);

    /* The cluster and the HUD on or off, each at once. */
    void set_cluster(bool on);
    void set_hud(bool on);
    /* While BMW's own route guides (GuidanceLink::bmw_route) neither feed
     * exists, whatever the settings, so the cluster and the HUD show BMW's
     * map and route; after, each is back as its setting says. */
    void set_bmw_route(bool on);
    /* A feed takes frames: the cluster's, or the HUD's with its layer made
     * and not disabled. */
    bool wants_frames() const;
    /* Of those, none is seen (MapFeed::unseen): the pictures go down to
     * kUnseenFps a second (picture_pace.h) until one is. */
    bool unseen() const;
    void set_picture_coming(bool coming);
    /* The HUD map's size and place as asked, kept for a HUD feed made
     * later; the status has the place as far as the HUD's feed puts it. */
    void set_hud_width(unsigned pct);
    void set_hud_offset(int dx, int dy);
    /* The HUD map kept shown over the stock HMI's pop-ups or not, kept for a
     * HUD feed made later. */
    void set_hud_keep_shown(bool keep);
    /* The cluster's map on the whole panel now or not (FeedConfig::
     * full_live), kept for a cluster feed made later. */
    void set_full_live(bool on);
    /* The normal ID7 dashboard map either fills the panel or stops at the
     * native lower strip. Diagnostics G-P keep their fixed geometry. */
    void set_panel_layout(bool stepped);
    std::string panel_layout() const { return panel_layout_stepped_ ? "stepped" : "full"; }
    /* Experimental ID7 full-panel geometry probe. Empty restores the normal
     * feed. `prepare` and K release the cluster feed; the other G-P modes
     * recreate it with their fixed rect from its first layer. G-P are
     * accepted only after prepare (or as a heartbeat of the accepted mode). */
    bool set_panel_probe(const std::string &mode);
    bool panel_probe_supported() const { return base_.full_panel && base_.target == "panel"; }
    const std::string &panel_probe() const { return panel_probe_; }
    /* What the app's readouts hide whole (FeedConfig::cover), kept for a
     * cluster feed made later. */
    void set_cover(const std::vector<crk::QuadRect> &rects);
    /* The app's map performance techniques (FeedConfig::perf), for the
     * cluster's map, kept for a cluster feed made later. */
    void set_perf(const FeedConfig::Perf &p);
    bool full_live() const { return base_.full_live; }
    bool whole_panel() const { return cluster_ && cluster_->whole_panel(); }
    bool full_panel_configured() const { return cluster_ && cluster_->full_panel_configured(); }
    bool hosted() const { return cluster_ && cluster_->hosted_map(); }
    /* An actual manoeuvre card layer over the cluster map, as opposed to a
     * saved card setting without guidance or a live map. */
    TurnCardSetting::Mode visible_card() const
    {
        return cluster_ && cluster_->card_drawn() ? card_mode_ : TurnCardSetting::Off;
    }
    int hud_offset_x() const { return base_.hud_offset_x; }
    int hud_offset_y() const { return base_.hud_offset_y; }
    /* The cluster map layer's guide_hold. */
    void set_guide_hold(bool hold);
    /* The turn card over the cluster's map (turn_card.h): the manoeuvre it
     * shows and the selected position, kept for a cluster feed made later. A host
     * with a place for it at the top only gets the top one. */
    void set_turn_card(TurnCardSetting::Mode mode);
    void set_turn_card_theme(TurnCardTheme theme);
    /* The card's size, 75-150 (%), around its top or bottom edge. */
    void set_turn_card_size(unsigned pct);
    void set_maneuver(const Maneuver &m);
    /* From how many metres a turn stands out on the card (TurnNear). */
    void set_turn_near(unsigned metres);
    const Maneuver &maneuver() const { return maneuver_; }

    /* For poll(): each feed's renderer socket and scale-worker wakeup fd, appended. */
    size_t poll_fds(std::vector<pollfd> *fds) const;
    void poll(int64_t now_ms);
    /* Polls each feed using revents from fds[first..]; returns true when any
     * renderer socket reported input/hangup/error or its connection changed. */
    bool poll(int64_t now_ms, const std::vector<pollfd> &fds, size_t first);
    bool connected() const;
    bool scaling_busy() const;
    /* Until poll() has work for a feed that scales (the HUD's, or the
     * cluster's while hosted): a scaled frame to take, or the next one due
     * (-1: none). */
    int64_t wake_in_ms(int64_t now_ms) const;

    /* The size of the frames from now on, and the part of them the HUD
     * shows, to each feed (MapFeed::set_frame_size: a layout's, or the
     * texture's), and to a feed made later. */
    void set_frame_size(uint32_t w, uint32_t h, const HudPart &hud = HudPart());
    void offer(std::vector<uint8_t> *atlas, uint64_t id, int64_t now_ms);
    void repeat(uint64_t id, int64_t now_ms);
    /* A copy of the newest whole picture, its size and id; false while no
     * feed has one. */
    bool latest(std::vector<uint8_t> *out, uint32_t *w, uint32_t *h, uint64_t *id) const;
    /* hosted_vpp_scale: the part the cluster's feed asks the decoder for
     * (MapFeed::part), while the HUD is off (its feed scales the whole
     * frame); and a frame that is a part, to the cluster's feed only. */
    OutputPart part() const { return cluster_ && !hud_ ? cluster_->part() : OutputPart(); }
    void offer_part(std::vector<uint8_t> *atlas, uint64_t id, const OutputPart &part, int64_t now_ms);
    void set_stream(bool live, bool frozen, Picture picture);

    FeedStatus status(const std::string &decode, const std::string &stream = std::string()) const;
    void request_report();
    std::string report() const;

    /* The cluster's renderer holds its map layer to this many updates a
     * second for another app (MapFeed::fps_cap); 0: not held, or no
     * cluster feed. The HUD's pictures come from the same decode at
     * hud_fps, which picture_rate keeps as a floor. */
    unsigned fps_cap() const { return cluster_ ? cluster_->fps_cap() : 0; }
    unsigned panel_fps() const { return cluster_ ? cluster_->panel_fps() : 0; }
    std::string fps_cap_app() const { return cluster_ ? cluster_->fps_cap_app() : std::string(); }

    /* The layout the cluster map's host wants (MapFeed::host_layout); empty
     * with none, the map not hosted or hidden there, or no cluster feed (the
     * HUD alone). */
    std::string host_layout() const { return cluster_ ? cluster_->host_layout() : std::string(); }
    /* The cluster's feed while there is one, else null. */
    MapFeed *cluster() { return cluster_.get(); }
    /* A map on the cluster for the turn card to go over: the cluster's feed,
     * the phone's stream live and its picture shown. */
    bool card_has_map() const { return cluster_ && live_ && !frozen_ && picture_ == Picture::Shown; }
    /* The HUD's feed while there is one, else null. */
    MapFeed *hud_feed() { return hud_.get(); }

private:
    /* Each feed made or dropped to match its setting. */
    void follow();
    /* The HUD's copy of the newest picture, when it is due. */
    void feed_hud(int64_t now_ms);
    /* The card the settings and the manoeuvre make, to the cluster's feed. */
    void send_card();
    /* Where the card goes: the driver's choice, or the top while the host
     * has a place there alone; made again as a host coming or going changes
     * that. */
    TurnCardSetting::Mode card_place() const;
    void follow_card();

    FeedConfig base_;
    unsigned hud_fps_;
    bool cluster_on_, hud_on_;
    bool bmw_route_ = false;
    std::string panel_probe_;
    bool panel_probe_seen_ = false;
    bool panel_layout_stepped_ = false;
    std::unique_ptr<MapFeed> cluster_, hud_;
    std::vector<uint8_t> copy_;   /* a picture on its way from one feed to the other */
    uint64_t id_ = 0;   /* the newest frame's */
    uint32_t frame_w_, frame_h_;   /* the frames' size (set_frame_size) */
    HudPart hud_part_;             /* and the HUD's part of them */
    bool live_ = false, frozen_ = false;
    Picture picture_ = Picture::None;
    TurnCardSetting::Mode card_mode_ = TurnCardSetting::Off;
    TurnCardTheme card_theme_ = TurnCardTheme::Original;
    /* the place and the size at the last send_card() */
    TurnCardSetting::Mode card_sent_mode_ = TurnCardSetting::Off;
    bool card_sent_large_ = false;
    unsigned card_size_pct_ = 100;
    unsigned turn_near_m_ = TurnNear::kDefaultM;
    TurnNear turn_near_;
    bool card_near_ = false;
    Maneuver maneuver_;
    std::vector<uint8_t> card_;
};

}  // namespace woc

#endif
