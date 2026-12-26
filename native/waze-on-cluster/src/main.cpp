// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* waze-on-cluster: decode the captured CarPlay 2nd-screen H.264 (the Waze/Maps
 * cluster map) and hand it to the shared cluster renderer (cluster-render),
 * which draws it in a cluster slot. The service runs from boot, so it decodes
 * from the stream's first keyframe; the map goes up with the first non-blank
 * picture and comes down when the stream ends, freezes or stays blank
 * (map_feed.h, freeze_watch.h). On the cluster the map goes on its map slot
 * (map_feeds.h). The control socket reports its status and log to the app.
 *
 *   waze-on-cluster [-c FILE] [-s key=value]...     serve the control socket
 *   waze-on-cluster [-c FILE] bench-pack I420_FILE  time the packed-motion packing
 *
 * The settings are the shipped configuration's (-c), any -s, the app's saved
 * ones (state_file, map_state_file) and the opt-in ones (features_file).
 *
 * The H.264 reaches this tool through the sink the carplay patch points at
 * (patch/carplay_patch.js --sink/--capture), after the patch advertises the 2nd
 * display and makes CarPlay self-start the stream (PATCH.md Edits 1 and 3). It
 * receives on the media bus (avb_stream, the AVB capture mode), a local UDP
 * socket (udp_port) and the FIFO. README.md.
 *
 * On iDrive 8 the cluster draws CarPlay's map itself; the service shows the
 * map on the HUD alone, from the same stream (id8_hud.h). */
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sstream>
#include <pthread.h>
#include <pwd.h>
#include <sys/signalfd.h>
#include <sys/syscall.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <vector>

#include <linux/memfd.h>

#include "alt_screen.h"
#include "acc_trace.h"
#include "app_note.h"
#include "card_choice.h"
#include "config.h"
#include "control.h"
#include "dash_stats.h"
#include "glprobe_run.h"
#include "opt_in.h"
#include "picture_share.h"
#include "guide_setting.h"
#include "cluster_nav_view.h"
#include "guidance_link.h"
#include "turn_card_setting.h"
#include "perf_setting.h"
#include "gpu_trial.h"
#include "head_unit.h"
#include "id8_hud.h"
#include "keyframe_ask.h"
#include "keys.h"
#include "layout_state.h"
#include "log.h"
#include "block_pack.h"
#include "map_feed.h"
#include "map_feeds.h"
#include "map_geometry.h"
#include "map_state.h"
#include "refused.h"
#include "video_producer.h"
#include "yuv_atlas.h"

using namespace cld;
using namespace woc;
using crk::atlas_height;
using crk::block_bytes;
using crk::pack_blocks;
using crk::texture_size_error;

/* component.json's version, given by the target build. */
#ifndef WOC_VERSION
#define WOC_VERSION ""
#endif

namespace {

/* The local conf earlier versions read, kept on the unit for a downgrade.
 * This version does not read it. */
const char kUnreadLocalConf[] = "/var/opt/waze-on-cluster/waze-on-cluster.local.conf";

/* Keep three real atlases in an anonymous RAM file for the isolated GPU
 * helper. No picture bytes reach the filesystem or the diagnostic text. */
class GpuAtlasSamples {
public:
    ~GpuAtlasSamples()
    {
        if (fd_ >= 0)
            close(fd_);
    }

    void observe(const std::vector<uint8_t> &atlas, uint64_t id, const OutputPart &part,
                 uint32_t whole_w, uint32_t whole_h, int64_t now)
    {
        const uint32_t w = part.set() ? part.dw : whole_w;
        const uint32_t h = part.set() ? part.dh : whole_h;
        if (!valid(atlas, w, h) || count_ >= 3)
            return;
        if (first_ms_ < 0) {
            first_ms_ = now;
            append(atlas, w, h, id);
            return;
        }
        static const int64_t due[] = {0, 4000, 8000};
        if (count_ && now - first_ms_ >= due[count_] && id != last_id_)
            append(atlas, w, h, id);
    }

    int release()
    {
        if (fd_ >= 0 && lseek(fd_, 0, SEEK_SET) < 0) {
            close(fd_);
            fd_ = -1;
        }
        const int fd = fd_;
        fd_ = -1;
        return fd;
    }

private:
    static bool valid(const std::vector<uint8_t> &atlas, uint32_t w, uint32_t h)
    {
        return w >= 4 && h >= 4 && w <= 1920 && h <= 720 && !(w % 4) && !(h % 4) &&
               atlas.size() == (size_t)w * atlas_height(h);
    }

    static bool write_all(int fd, const void *data, size_t bytes)
    {
        const uint8_t *p = static_cast<const uint8_t *>(data);
        while (bytes) {
            const ssize_t n = write(fd, p, bytes);
            if (n > 0) {
                p += n;
                bytes -= (size_t)n;
            } else if (n < 0 && errno == EINTR) {
                continue;
            } else {
                return false;
            }
        }
        return true;
    }

    void append(const std::vector<uint8_t> &atlas, uint32_t w, uint32_t h, uint64_t id)
    {
        if (fd_ < 0) {
#ifdef SYS_memfd_create
            fd_ = (int)syscall(SYS_memfd_create, "woc-gpu-atlases", MFD_CLOEXEC);
#endif
        }
        const uint32_t header[] = {w, h};
        if (fd_ < 0 || !write_all(fd_, header, sizeof header) ||
            !write_all(fd_, atlas.data(), atlas.size())) {
            if (fd_ >= 0)
                close(fd_);
            fd_ = -1;
            count_ = 3;
            return;
        }
        last_id_ = id;
        ++count_;
    }

    int fd_ = -1;
    int64_t first_ms_ = -1;
    unsigned count_ = 0;
    uint64_t last_id_ = 0;
};

/* turn_card_blocked: why the turn card gets no manoeuvres
 * (cluster_nav_view.h), "" when nothing keeps them away. */
std::string status_line(const FeedStatus &s, const TurnCardSetting &card, const char *turn_card_blocked, bool always_packed,
                        const FeedConfig::Perf &perf = FeedConfig::Perf(), bool gpu_failed = false,
                        const std::string &panel_probe = std::string(),
                        const std::string &panel_layout = std::string(), int route_m = -1)
{
    /* stats: the map's updates a second and KB an update, once cluster-render
     * reported them */
    std::string stats;
    if (s.map_fps >= 0) {
        char b[64];
        std::snprintf(b, sizeof b, ",\"map_fps\":\"%.1f\",\"map_kb\":%u", s.map_fps, (unsigned)(s.map_kb + 0.5));
        stats = b;
    }
    return "{\"ev\":\"status\",\"state\":" + json_escape(s.state) + ",\"target\":" + json_escape(s.target) +
           ",\"page\":" + json_escape(s.page) + ",\"reason\":" + json_escape(s.reason) +
           ",\"upload_cap_kb_per_s\":" + std::to_string(s.upload_cap_kb) +
           ",\"upload_reason\":" + json_escape(s.upload_reason) +
           ",\"hide_bmw_guidance\":" + (s.guide_hold ? "1" : "0") +
           ",\"guide_disabled\":" + (s.guide_disabled ? "1" : "0") +
           ",\"cluster\":" + (s.cluster ? "1" : "0") +
           ",\"hud\":" + (s.hud ? "1" : "0") + ",\"hud_state\":" + json_escape(s.hud_state) +
           ",\"hud_width_pct\":" + std::to_string(s.hud_width_pct) +
           (s.hud_standard_pct ? ",\"hud_standard_pct\":" + std::to_string(s.hud_standard_pct) : std::string()) +
           (s.hud_max_pct ? ",\"hud_max_pct\":" + std::to_string(s.hud_max_pct) : std::string()) +
           ",\"hud_x\":" + std::to_string(s.hud_offset_x) + ",\"hud_y\":" + std::to_string(s.hud_offset_y) +
           (s.hud_room_x >= 0 ? ",\"hud_room_x\":" + std::to_string(s.hud_room_x) + ",\"hud_room_y\":" + std::to_string(s.hud_room_y)
                              : std::string()) +
           ",\"hud_keep_shown\":" + (s.hud_keep_shown ? "1" : "0") +
           (s.state == "native" ? std::string() : ",\"turn_card\":" + json_escape(card.name()) +
            ",\"turn_card_size_pct\":" + std::to_string(card.size_pct())) +
           (card.offers_phone() ? (card.phone() ? ",\"carplay_card\":1" : ",\"carplay_card\":0") : "") +
           /* always_packed as this run read it (features_file): the app's
            * smoother map, which takes effect at the render's next start */
           ",\"always_packed\":" + (always_packed ? "1" : "0") +
           /* the app's map performance techniques (perf_setting.h) */
           ",\"perf_adaptive\":" + (perf.adaptive ? "1" : "0") + ",\"perf_profile\":" + std::to_string(perf.profile) +
           ",\"perf_fixed_fps\":" + std::to_string(perf.fixed_fps) +
           ",\"perf_effective_scale\":" + std::to_string(s.effective_scale) +
           ",\"perf_stats\":" + (perf.stats ? "1" : "0") + ",\"perf_scale\":" + std::to_string(perf.scale) +
           ",\"perf_gpu\":" + (perf.gpu ? "1" : "0") + ",\"perf_gpu_failed\":" + (gpu_failed ? "1" : "0") + stats +
           /* only while a cluster setting keeps the card's manoeuvres away */
           (*turn_card_blocked ? ",\"turn_card_blocked\":" + json_escape(turn_card_blocked) : std::string()) +
           /* only while BMW's own route keeps the map away */
           (s.bmw_route ? ",\"bmw_route\":1" : "") +
           /* only while hosted: otherwise the line is as it always was */
           (s.hosted ? ",\"hosted\":1" : "") +
           (panel_probe.empty() ? std::string()
                                : ",\"panel_probe\":" + json_escape(panel_probe) + ",\"panel_probe_max\":\"P\"") +
           (panel_layout.empty() ? std::string() : ",\"panel_layout\":" + json_escape(panel_layout)) +
           /* the distance left to the destination, only while known: to
            * 100 m, as the route box shows it, for the app's charge on
            * arrival */
           (route_m >= 0 ? ",\"route_m\":" + std::to_string((route_m + 50) / 100 * 100) : std::string()) +
           "}";
}

/* The app sends "dash" live 1 every half second while its readouts are
 * drawn; this long without one, the map goes back to the centre. A busy
 * head unit held the app up for 1.9 s on a drive (iX3, 2026-12-22). */
const int64_t kDashLiveMs = 2500;

class Server : public Control::Handler {
public:
    Server(MapFeeds *feeds, GuideSetting *guide, TurnCardSetting *card, PerfSetting *perf, bool id8)
        : feeds_(feeds), guide_(guide), id8_(id8), card_(card), perf_(perf)
    {
    }
    void set_control(Control *c) { control_ = c; }
    void set_acc_trace_path(const std::string &path) { acc_trace_.set_path(path); }
    /* The layout a test asks for (the layout command; empty: none). */
    const std::string &test_layout() const { return test_layout_; }

    /* cluster and hud turn the map on each off or on ("on"), hud also sizes
     * and places the HUD's; the map itself comes and goes with the stream.
     * guide is the app's switch for BMW's turn box (guide_setting.h). */
    void on_command(const std::map<std::string, std::string> &msg) override
    {
        const std::string &cmd = msg.at("cmd");
        auto hide = msg.find("hide");
        auto pct = msg.find("hud_width_pct");
        auto hx = msg.find("hud_x"), hy = msg.find("hud_y"), on = msg.find("on");
        auto keep = msg.find("hud_keep_shown");
        if (id8_ && cmd != "hud" && cmd != "cluster") return;
        if (cmd == "guide" && hide != msg.end() && guide_->set(hide->second)) {
            log_info("guide: BMW's turn box %s while the map shows", guide_->hide() ? "hidden" : "shown");
            feeds_->set_guide_hold(guide_->hide());
        } else if (cmd == "turn_card" && msg.count("mode") && card_->set(msg.at("mode"))) {
            log_info("turn card: %s", msg.at("mode").c_str());
            feeds_->set_turn_card(card_->mode());
        } else if (cmd == "turn_card_size" && msg.count("pct") && card_->set_size(msg.at("pct"), now_ms())) {
            feeds_->set_turn_card_size(card_->size_pct());
        } else if (cmd == "perf") {
            /* the app's map performance techniques (perf_setting.h) */
            bool bad = false;
            if (perf_->set(msg, &bad))
                feeds_->set_perf(perf_->perf());
            if (bad)
                log_warn("perf: ignored invalid flag, profile, fixed frame rate or map scale");
        } else if (cmd == "maneuver" && msg.count("kind")) {
            /* a manoeuvre for the turn card, the app's example: shown over
             * the navigation's until kind none comes, or for
             * CardChoice::kExampleMs at most (card_choice.h) */
            Maneuver m;
            if (!maneuver_kind(msg.at("kind"), &m.kind)) {
                log_warn("maneuver: unknown kind %s", msg.at("kind").c_str());
            } else {
                if (msg.count("distance"))
                    m.distance = msg.at("distance");
                if (msg.count("road"))
                    m.road = msg.at("road");
                if (msg.count("exit"))
                    m.exit_deg = (int)std::strtol(msg.at("exit").c_str(), nullptr, 10) % 360;
                choice_.set_example(m, now_ms(), msg.count("if_idle") && msg.at("if_idle") == "1");
                show_maneuver();
            }
        } else if (cmd == "dash" && msg.count("live") && (msg.at("live") == "0" || msg.at("live") == "1")) {
            /* The app's readouts drawn over the panel: the map on the whole
             * panel (cluster_target = panel) only while this comes every
             * kDashLiveMs at least; otherwise back in the centre, the
             * gauges shown (tick). */
            const bool live = msg.at("live") == "1";
            bool full_live = live;
            const int64_t now = now_ms();
            const bool prior_fresh = feeds_->full_live() && now - dash_at_ <= kDashLiveMs;
            TurnCardTheme theme = TurnCardTheme::Original;
            auto tv = msg.find("theme");
            if (tv != msg.end() && !turn_card_theme(tv->second, &theme))
                log_warn("dash: unknown theme %s; using original", tv->second.c_str());
            feeds_->set_turn_card_theme(theme);
            auto near = msg.find("turn_near_m");
            const long near_m = near != msg.end() ? std::strtol(near->second.c_str(), nullptr, 10) : 0;
            feeds_->set_turn_near(near_m >= 50 && near_m <= 2000 ? (unsigned)near_m : TurnNear::kDefaultM);
            if (live) {
                dash_stats_.live(now);
                dash_at_ = now;
                auto stats = msg.find("stats");
                int64_t rx_max = 0;
                if (stats != msg.end() && dash_stats_.report(now, &rx_max))
                    log_info("dash stats: rx_max_ms %lld %s", (long long)rx_max,
                             AppNotes::clean(stats->second).c_str());
            } else {
                dash_stats_.reset();
            }
            auto pv = msg.find("panel_probe");
            /* Missing on a normal live heartbeat means the compatible old
             * full-height layout. A live=0 or a diagnostic command keeps
             * the selected normal layout, avoiding a temporary 720 layer. */
            if (live && pv == msg.end()) {
                auto lv = msg.find("panel_layout");
                const bool stepped = lv != msg.end() && lv->second == "stepped";
                if (lv != msg.end() && lv->second != "stepped" && lv->second != "full")
                    log_warn("dash: unknown panel layout %s; using full", lv->second.c_str());
                feeds_->set_panel_layout(stepped);
            }
            if (!live || pv == msg.end()) {
                if (!live)
                    feeds_->set_full_live(false);
                feeds_->set_panel_probe(std::string());
            } else if (!id8_ && feeds_->panel_probe_supported()) {
                const std::string &requested = pv->second;
                const bool starts = requested == "prepare";
                if ((!starts && !prior_fresh) || !feeds_->set_panel_probe(requested)) {
                    log_warn("dash: panel probe %s refused; returning to the normal feed", requested.c_str());
                    full_live = false;
                    feeds_->set_full_live(false);
                    feeds_->set_panel_probe(std::string());
                }
            } else {
                log_warn("dash: panel probe unsupported; returning to the normal feed");
                full_live = false;
                feeds_->set_full_live(false);
                feeds_->set_panel_probe(std::string());
            }
            if (full_live != feeds_->full_live())
                log_info("dash: the app's readouts %s", full_live ? "shown" : "gone");
            /* what they hide whole, while shown: the map not sent there
             * (none from an older app, or with live 0) */
            auto cv = msg.find("cover");
            std::vector<crk::QuadRect> cover;
            if (full_live && feeds_->panel_probe().empty() && cv != msg.end() && !parse_cover(cv->second, &cover)) {
                log_warn("dash: cover \"%s\" not understood; the map sent whole", cv->second.c_str());
                cover.clear();
            }
            feeds_->set_cover(cover);
            if (full_live)
                feeds_->set_full_live(true);
        } else if (cmd == "acc" && msg.count("text")) {
            /* Dedicated bounded raw ACC trace, outside the general app-note
             * quota. Invalid, multiline and oversized records are ignored. */
            acc_trace_.append(msg.at("text"));
        } else if (cmd == "note" && msg.count("text")) {
            /* the app's line for this log (app_note.h) */
            if (notes_.take(now_ms())) {
                const unsigned dropped = notes_.take_dropped();
                if (dropped)
                    log_info("app: (%u notes left out, too many)", dropped);
                log_info("app: %s", AppNotes::clean(msg.at("text")).c_str());
            }
        } else if (cmd == "glprobe") {
            /* the app's Diagnostics, step 1: which shaders the unit's RAMSES
             * accepts (glprobe_run.h); nothing reaches the cluster */
            start_glprobe();
        } else if (cmd == "layout") {
            /* a test's and diagnostics': the map's layout (layout_state.h)
             * over the host's, until the next layout command; an empty id
             * gives it back to the map's host */
            test_layout_ = msg.count("id") ? msg.at("id") : std::string();
            log_info("layouts: a test asks for %s", test_layout_.empty() ? "nothing" : test_layout_.c_str());
        } else if (cmd == "cluster" && on != msg.end() && (on->second == "0" || on->second == "1")) {
            if (!id8_)
                feeds_->set_cluster(on->second == "1");
            else if (on->second == "0")
                log_warn("cluster: iDrive 8's cluster draws the map itself; it stays on");
        } else if (cmd == "hud" && (on != msg.end() || pct != msg.end() || hx != msg.end() || hy != msg.end() ||
                                    keep != msg.end())) {
            if (on != msg.end()) {
                if (on->second == "0" || on->second == "1")
                    feeds_->set_hud(on->second == "1");
                else
                    log_warn("hud: on must be 0 or 1, not %s", on->second.c_str());
            }
            if (pct != msg.end()) {
                const long v = std::strtol(pct->second.c_str(), nullptr, 10);
                if (v == 0 || (v >= 20 && v <= 100)) {
                    log_info("hud: map %ld%% wide", v);
                    feeds_->set_hud_width((unsigned)v);
                } else {
                    log_warn("hud: width %s out of range (0, or 20-100)", pct->second.c_str());
                }
            }
            /* and where it is: moved from the centre, in HUD pixels (-800..800 each; held inside the HUD) */
            if (hx != msg.end() || hy != msg.end()) {
                const long x = hx != msg.end() ? std::strtol(hx->second.c_str(), nullptr, 10) : feeds_->hud_offset_x();
                const long y = hy != msg.end() ? std::strtol(hy->second.c_str(), nullptr, 10) : feeds_->hud_offset_y();
                if (x >= -800 && x <= 800 && y >= -800 && y <= 800) {
                    log_info("hud: map moved %+ld,%+ld from the centre", x, y);
                    feeds_->set_hud_offset((int)x, (int)y);
                } else {
                    log_warn("hud: offset %ld,%ld out of range (-800..800)", x, y);
                }
            }
            /* and whether it stays shown over BMW's pop-ups */
            if (!id8_ && keep != msg.end()) {
                if (keep->second == "0" || keep->second == "1")
                    feeds_->set_hud_keep_shown(keep->second == "1");
                else
                    log_warn("hud: hud_keep_shown must be 0 or 1, not %s", keep->second.c_str());
            }
        } else {
            log_warn("control: unknown or malformed command %s", cmd.c_str());
        }
    }
    void on_owner_connected() override
    {
        log_seq_ = 0;
        last_.clear();
    }
    /* The map does not depend on the app: it stays while CarPlay is on the
     * CID and the app's page is hidden. */
    void on_owner_gone() override
    {
        /* but the whole panel needs the app's readouts over it */
        if (feeds_->full_live())
            log_info("dash: the app is gone; the map back in the centre");
        feeds_->set_full_live(false);
        feeds_->set_panel_probe(std::string());
        dash_stats_.reset();
    }

    /* The navigation's next manoeuvre (guidance_link.h); none while it
     * does not guide. */
    void set_guided(const Maneuver &m)
    {
        choice_.set_guided(m);
        show_maneuver();
    }

    /* Each pass of the main loop, with whether the navigation guides: saves
     * a size due; the app's example ends once its time is up, whether or not
     * the app's own end came, and a slider's example once the navigation
     * guides. */
    void tick(int64_t now, bool guiding)
    {
        if (feeds_->full_live() && now - dash_at_ > kDashLiveMs) {
            log_warn("dash: no word from the app's readouts for %lld ms; the map back in the centre",
                     (long long)(now - dash_at_));
            feeds_->set_full_live(false);
            feeds_->set_panel_probe(std::string());
        }
        card_->tick(now);
        const bool yielded = choice_.set_guiding(guiding);
        if (choice_.expire(now) || yielded) {
            log_info("turn card: the app's example ends");
            show_maneuver();
        }
        GlProbeRun::End end;
        if (glprobe_.poll(now, &end))
            end_glprobe(end);
    }

    /* Where the probe is (beside this binary) and where it writes (this
     * service's runtime directory, beside the FIFO). */
    void set_glprobe_paths(const std::string &exe, const std::string &out)
    {
        glprobe_exe_ = exe;
        glprobe_out_ = out;
    }

    void report_logs()
    {
        if (control_->owner_fd() < 0)
            return;
        std::vector<std::string> lines;
        log_lines_since(&log_seq_, &lines);
        for (const std::string &l : lines)
            control_->send("{\"ev\":\"log\",\"line\":" + json_escape(l) + "}");
    }

    void report(const std::string &status)
    {
        if (control_->owner_fd() < 0)
            return;
        if (status != last_) {
            last_ = status;
            control_->send(status);
        }
        report_logs();
    }

private:
    /* The card shows the app's example while it lasts, the navigation's
     * manoeuvre otherwise (card_choice.h). */
    void show_maneuver() { feeds_->set_maneuver(choice_.shown()); }

    /* The GL probe: started once at a time; its results logged and sent to
     * the app, {"ev":"glprobe","state":"running"|"done"|"failed",...} and one
     * {"ev":"glprobe","id":...,"ok":0|1,"why":...} per case before "done". */
    void start_glprobe()
    {
        if (glprobe_.running()) {
            log_info("glprobe: already running");
            return;
        }
        std::string err;
        if (glprobe_exe_.empty() || !glprobe_.start(glprobe_exe_, glprobe_out_, now_ms(), &err)) {
            log_warn("glprobe: not started: %s", glprobe_exe_.empty() ? "no runtime directory" : err.c_str());
            send_event("{\"ev\":\"glprobe\",\"state\":\"failed\",\"why\":" + json_escape(err) + "}");
            return;
        }
        log_info("glprobe: started");
        send_event("{\"ev\":\"glprobe\",\"state\":\"running\"}");
    }
    void end_glprobe(const GlProbeRun::End &end)
    {
        if (!end.done) {
            log_warn("glprobe: failed: %s", end.error.c_str());
            send_event("{\"ev\":\"glprobe\",\"state\":\"failed\",\"why\":" + json_escape(end.error) + "}");
            return;
        }
        unsigned ok = 0;
        for (const GlProbeRun::Result &r : end.results) {
            ok += r.ok;
            log_info("glprobe: %s %s%s%s", r.id.c_str(), r.ok ? "accepted" : "refused", r.why.empty() ? "" : ": ",
                     r.why.c_str());
            send_event("{\"ev\":\"glprobe\",\"id\":" + json_escape(r.id) + ",\"ok\":" + (r.ok ? "1" : "0") +
                       ",\"why\":" + json_escape(r.why) + "}");
        }
        log_info("glprobe: RAMSES %s, %u of %zu accepted", end.ramses.c_str(), ok, end.results.size());
        send_event("{\"ev\":\"glprobe\",\"state\":\"done\",\"ramses\":" + json_escape(end.ramses) + "}");
    }
    void send_event(const std::string &line)
    {
        if (control_ && control_->owner_fd() >= 0)
            control_->send(line);
    }

    MapFeeds *feeds_;
    GuideSetting *guide_;
    bool id8_;
    TurnCardSetting *card_;
    PerfSetting *perf_;
    CardChoice choice_;
    Control *control_ = nullptr;
    int64_t dash_at_ = 0;   /* the app's last "dash" live 1 */
    DashStats dash_stats_;  /* receive intervals, diagnostic only */
    AppNotes notes_;        /* the app's notes, at most so many a minute */
    AccTrace acc_trace_;    /* the app's raw ACC candidates, a two-file ring */
    std::string test_layout_;
    uint64_t log_seq_ = 0;
    std::string last_;
    GlProbeRun glprobe_;
    std::string glprobe_exe_, glprobe_out_;
};

/* A file's modification time (CLOCK_REALTIME ns) as monotonic ms. */
int64_t monotonic_ms_of(int64_t mtime_ns)
{
    struct timespec rt;
    clock_gettime(CLOCK_REALTIME, &rt);
    const int64_t real_ms = (int64_t)rt.tv_sec * 1000 + rt.tv_nsec / 1000000;
    return now_ms() - (real_ms - mtime_ns / 1000000);
}

/* The map's layout (layout_state.h), for CarPlay's stream and Android
 * Auto's: carplay's and aapd's session tables and the catalogue read again
 * when they change, their view notices (aapd's by its sender, the user
 * aapd runs as), each one's select request, and what the decoder serves. */
class Layouts {
public:
    Layouts(uint32_t map_w, uint32_t map_h, const std::string &group, const SourceCrop &src_crop, bool id8)
        : p_{Projection("layouts", "carplay", kSessionFile, kLayoutRequest, map_w, map_h),
             Projection("aa layouts", "aapd", kAaSessionFile, kAaRequest, map_w, map_h)},
          src_crop_(src_crop)
    {
        std::string err;
        if (id8) return;
        if (!make_layout_dir(kLayoutDir, group, &err))
            log_warn("layouts: %s", err.c_str());
        fd_ = bind_view_socket(kViewSocket, group, &err);
        if (fd_ < 0)
            log_warn("layouts: the view notices' socket: %s; carplay declares no layouts", err.c_str());
        if (const passwd *pw = getpwnam(kAapdUser))
            aapd_uid_ = pw->pw_uid;
    }
    ~Layouts()
    {
        if (fd_ >= 0) {
            close(fd_);
            unlink(kViewSocket);
        }
    }
    int fd() const { return fd_; }

    /* Each view notice waiting on the socket, to the state of its sender's
     * projection; any other datagram (carplay's gate probe) ignored. */
    void read_notices()
    {
        char buf[128];
        union {
            cmsghdr h;
            char b[CMSG_SPACE(sizeof(ucred))];
        } c;
        for (;;) {
            iovec iov = {buf, sizeof buf};
            msghdr m;
            memset(&m, 0, sizeof m);
            m.msg_iov = &iov;
            m.msg_iovlen = 1;
            m.msg_control = c.b;
            m.msg_controllen = sizeof c.b;
            const ssize_t n = recvmsg(fd_, &m, MSG_DONTWAIT);
            if (n <= 0)
                break;
            const cmsghdr *h = CMSG_FIRSTHDR(&m);
            uid_t uid = (uid_t)-1;
            if (h && h->cmsg_level == SOL_SOCKET && h->cmsg_type == SCM_CREDENTIALS) {
                ucred cr;
                memcpy(&cr, CMSG_DATA(h), sizeof cr);
                uid = cr.uid;
            }
            /* no credentials, or no such user: carplay's */
            Projection &p = p_[aapd_uid_ != (uid_t)-1 && uid == aapd_uid_ ? kAa : kCarPlay];
            ViewNotice v;
            if (n < 5 || memcmp(buf, "view ", 5) != 0)
                continue;
            if (!parse_notice(buf, (size_t)n, &v)) {
                log_warn("%s: a view notice that is not \"view <w> <h> <x> <y> <ms>\": ignored", p.name);
                continue;
            }
            const char *why = p.state.notice(v);
            log_info("%s: view notice %ux%u+%u+%u at %lld ms%s%s", p.name, v.w, v.h, v.x, v.y, (long long)v.ms,
                     why ? ": ignored, " : "", why ? why : "");
        }
    }

    bool has_phone_layout() const { return p_[kCarPlay].state.has_phone_layout(); }

    void tick(int64_t now, const std::string &wanted, bool phone, bool hosted, bool dashboard, TurnCardSetting::Mode dashboard_card,
              VideoProducer *producer)
    {
        if (now - read_ms_ >= kReadMs) {
            read_ms_ = now;
            std::string text;
            for (int k = 0; k < kProjections; k++) {
                Projection &p = p_[k];
                /* read only when its stamp changed; taken only while the
                 * process that wrote it runs (carplay, aapd) */
                FileStamp ss = stamp_file(p.session_file);
                if (ss == p.session) {
                    if (p.writer && !runs_as(p.writer, p.who)) {
                        log_info("%s: %s (process %ld) that wrote %s has ended; no layouts", p.name, p.who, p.writer,
                                 p.session_file);
                        p.writer = 0;
                        p.state.set_session(LayoutSession(), -1);
                        log_info("%s", describe(k).c_str());
                    }
                    continue;
                }
                ss = stamp_file(p.session_file, &text);
                p.session = ss;
                LayoutSession s;
                const char *why = ss.exists ? parse_session(text, &s) : nullptr;
                if (why)
                    log_warn("%s: %s: %s; no layouts", p.name, p.session_file, why);
                const bool alive = !why && ss.exists && runs_as(s.pid, p.who);
                if (!why && ss.exists && !alive) {
                    log_warn("%s: %s: its writer (process %ld) is not a running %s; no layouts", p.name, p.session_file,
                             s.pid, p.who);
                    s = LayoutSession();
                }
                p.writer = alive ? s.pid : 0;
                /* Android Auto's stream of aapd's plan (its file says so)
                 * without areas: the map alone */
                if (k == kAa && !s.declared && alive)
                    s = aa_fallback_session(src_crop_);
                /* never later than now: the wall clock may have gone back
                 * since it was written (the time set after boot) */
                p.state.set_session(s, ss.exists ? std::min(monotonic_ms_of(ss.mtime_ns), now) : -1);
                log_info("%s", describe(k).c_str());
            }
            FileStamp cs = stamp_file(kCatalogueFile);
            if (cs != catalogue_)
                cs = stamp_file(kCatalogueFile, &text);
            if (cs != catalogue_) {
                catalogue_ = cs;
                std::vector<CatalogueLayout> c;
                const char *why = cs.exists ? parse_catalogue(text, &c) : nullptr;
                if (why)
                    log_warn("layouts: %s: %s; the built-in layouts only", kCatalogueFile, why);
                for (Projection &p : p_)
                    p.state.set_catalogue(c);
            }
        }
        for (int k = 0; k < kProjections; k++) {
            Projection &p = p_[k];
            std::string desired = wanted;
            if (k == kCarPlay)
                desired = p.state.carplay_layout(wanted, phone, hosted, dashboard, dashboard_card);
            p.state.set_desired(desired);
            std::string text, err;
            if (p.state.request(now, &text)) {
                if (write_request(p.request_file, text, &err))
                    log_info("%s: asked %s for %s", p.name, p.who, text.substr(0, text.size() - 1).c_str());
                else
                    log_warn("%s: the select request could not be written: %s", p.name, err.c_str());
            }
            const LayoutServe &s = p.state.serve();
            if (s.n != p.served) {
                p.served = s.n;
                producer->set_layout(s, k);
                log_info("%s", describe(k).c_str());
            }
        }
    }

    /* The diagnostics' lines. */
    std::string report(const VideoProducer &producer) const
    {
        const std::string sw = producer.layout_switch();
        return describe(kCarPlay) + "\n" + describe(kAa) + (sw.empty() ? std::string() : "; last switch: " + sw) + "\n";
    }

private:
    static const int64_t kReadMs = 250;
    /* the producer's layout streams */
    static const int kCarPlay = 0, kAa = 1, kProjections = 2;
    struct Projection {
        Projection(const char *n, const char *w, const char *sf, const char *rf, uint32_t map_w, uint32_t map_h)
            : name(n), who(w), session_file(sf), request_file(rf), state(map_w, map_h)
        {
        }
        const char *name, *who, *session_file, *request_file;
        LayoutState state;
        FileStamp session;
        long writer = 0;   /* the process of the session taken */
        uint64_t served = 0;
    };
    std::string describe(int k) const
    {
        std::string d = p_[k].state.describe();
        return k == kAa ? "aa " + d : d;
    }
    Projection p_[kProjections];
    SourceCrop src_crop_;
    uid_t aapd_uid_ = (uid_t)-1;
    int fd_ = -1;
    int64_t read_ms_ = -kReadMs;
    FileStamp catalogue_;
};

int serve(Config cfg)
{
    if (cfg.has("log_file"))
        log_to_file(cfg.str("log_file"), log_file_cap(cfg.num("log_file_kb")), "waze-on-cluster", WOC_VERSION);
    if (access(kUnreadLocalConf, F_OK) == 0)
        log_info("%s is not read: the shipped settings, the app's and the opt-in ones apply", kUnreadLocalConf);
    load_map_state(&cfg, cfg.str("map_state_file"));
    load_features(&cfg, cfg.str("features_file"));
    VideoConfig vc;
    vc.fifo_path = cfg.str("fifo_path");
    vc.carplay_group = cfg.str("carplay_group");
    vc.udp_port = (uint16_t)cfg.num("udp_port");
    vc.avb_stream = cfg.str("avb_stream");
    vc.drm_device = cfg.str("drm_device");
    const bool id8 = head_unit_generation() == 8;
    const std::string tex_key = id8 ? "id8_tex_size" : "tex_size";
    if (!cfg.size(tex_key.c_str(), &vc.tex_width, &vc.tex_height)) {
        log_error("%s must be WxH", tex_key.c_str());
        return 1;
    }
    /* The cluster's map in its central map area (map, the default) or on the
     * whole panel (panel, experimental: the phone renders at the panel's
     * size, CarPlay's IC_MID geometry). */
    const std::string cluster_target = id8 ? "map" : cfg.str("cluster_target");
    if (cluster_target != "map" && cluster_target != "panel") {
        log_error("cluster_target must be map or panel");
        return 1;
    }
    const bool full_panel = !id8 && cluster_target == "panel";
    if (const char *e = texture_size_error(vc.tex_width, vc.tex_height, full_panel)) {
        log_error("%s %ux%u: %s", tex_key.c_str(), vc.tex_width, vc.tex_height, e);
        return 1;
    }
    if (id8)
        log_info("iDrive 8: the cluster draws CarPlay's map itself; the HUD map from %s, its pictures scaled to %ux%u",
                 vc.avb_stream.c_str(), vc.tex_width, vc.tex_height);
    else if (const char *why = parse_source_crop(cfg.str("src_crop"), &vc.src_crop))
        log_warn("src_crop = %s is ignored: %s; the whole picture is the map", cfg.str("src_crop").c_str(), why);
    if (full_panel && fit_crop_shape(&vc.src_crop, vc.tex_width, vc.tex_height))
        log_info("cluster_target panel: src_crop cut to %u,%u,%u,%u of %ux%u, the panel's shape", vc.src_crop.x,
                 vc.src_crop.y, vc.src_crop.w, vc.src_crop.h, vc.src_crop.seq_w, vc.src_crop.seq_h);
    if (full_panel)
        log_info("cluster_target panel: the map on the whole cluster, %ux%u (experimental)", vc.tex_width, vc.tex_height);
    struct Range { const char *key; long lo, hi; } ranges[] = {
        {"dirty_threshold", 0, 64}, {"dirty_settle_ms", 0, 3600000}, {"tex_level_bits", 0, 3},
        {"target_fps", 0, 60},      {"picture_fps", 0, 60},          {"pan_blocks", 0, 1},
        {"stall_ms", 1000, 600000},
        {"cluster", 0, 1},          {"hud", 0, 1},                   {"hud_fps", 1, 30},
        {"hud_width_pct", 0, 100},  {"hud_offset_x", -800, 800},     {"hud_offset_y", -800, 800},
        {"hud_scale_down", 0, 1},   {"hud_round_corners", 0, 1},     {"hud_black_background", 0, 1},
        {"hud_keep_shown", 0, 1},
        {"freeze_ms", 0, 600000},   {"freeze_min_fps", 1, 60},       {"alt_screen_port", 0, 65535},
        {"idle_ms", 1000, 600000},  {"blank_ms", 1000, 600000},
        {"alt_screen_uid", 0, 4294967294L}, {"gpu_copy", 0, 1}, {"gpu_probe", 0, 1},   {"hosted_vpp_scale", 0, 1},
        {"always_packed", 0, 1},     {"map_updates", 0, 1}};
    for (const Range &r : ranges)
        if (cfg.num(r.key) < r.lo || cfg.num(r.key) > r.hi) {
            log_error("%s must be from %ld to %ld", r.key, r.lo, r.hi);
            return 1;
        }
    vc.tex_level_bits = (uint32_t)cfg.num("tex_level_bits");
    vc.gpu_copy = cfg.num("gpu_copy") == 1;
    vc.stall_ms = (int)cfg.num("stall_ms");
    vc.picture_fps = (unsigned)cfg.num("picture_fps");
    if (vc.picture_fps) {
        /* At least as many pictures as the cluster, the HUD (the app turns it
         * on at run time) and the freeze watch take. */
        const struct { const char *key; unsigned fps; } floors[] = {
            {"target_fps", (unsigned)cfg.num("target_fps")},
            {"hud_fps", (unsigned)cfg.num("hud_fps")},
            {"freeze_min_fps", cfg.num("freeze_ms") ? (unsigned)cfg.num("freeze_min_fps") : 0u}};
        for (const auto &f : floors)
            if (vc.picture_fps < f.fps) {
                log_warn("picture_fps %u is below %s %u: %u instead", vc.picture_fps, f.key, f.fps, f.fps);
                vc.picture_fps = f.fps;
            }
        log_info("waze: pictures at most %u a second (picture_fps); the frames between are decoded without one", vc.picture_fps);
    }
    /* While another app's layer holds the map's rate (others_fps), the
     * pictures follow it, never below what the HUD and the freeze watch
     * take (picture_rate). */
    const unsigned target_fps = (unsigned)cfg.num("target_fps");
    const unsigned picture_floor = std::max((unsigned)cfg.num("hud_fps"),
                                            cfg.num("freeze_ms") ? (unsigned)cfg.num("freeze_min_fps") : 0u);
    unsigned fps_cap = 0, panel_fps = 0;
    vc.freeze.ms = (unsigned)cfg.num("freeze_ms");
    vc.freeze.min_fps = (unsigned)cfg.num("freeze_min_fps");
    vc.freeze.blank_ms = (unsigned)cfg.num("blank_ms");

    FeedConfig fc;
    fc.socket = cfg.str("render_socket");
    fc.target = cluster_target;
    fc.full_panel = full_panel;
    if (const char *why = parse_map_rect(cfg.str("map_rect"), &fc.rect))
        log_warn("map_rect = %s is ignored: %s; the map area instead", cfg.str("map_rect").c_str(), why);
    fc.hud_width_pct = (unsigned)cfg.num("hud_width_pct");
    if (fc.hud_width_pct && fc.hud_width_pct < 20) {
        log_warn("hud_width_pct %u: 0 or 20-100; the default box instead", fc.hud_width_pct);
        fc.hud_width_pct = 0;
    }
    fc.hud_offset_x = (int)cfg.num("hud_offset_x");
    fc.hud_offset_y = (int)cfg.num("hud_offset_y");
    fc.hud_keep_shown = !id8 && cfg.num("hud_keep_shown") != 0;
    fc.scale_down = cfg.num("hud_scale_down") != 0;
    fc.hud_round_corners = cfg.num("hud_round_corners") != 0;
    fc.hud_black_background = cfg.num("hud_black_background") != 0;
    fc.vpp_scale = cfg.num("hosted_vpp_scale") == 1;
    if (fc.vpp_scale)
        log_info("hosted_vpp_scale: a host's part of the map is cropped and scaled by VPP, on the GPU");
    fc.always_packed = cfg.num("always_packed") == 1;
    if (fc.always_packed)
        log_info("always_packed: every update of the cluster map as packed 4x4 blocks");
    fc.scaled_level_bits = vc.tex_level_bits;
    fc.video.w = vc.tex_width;
    fc.video.h = vc.tex_height;
    fc.video.fps = (unsigned)cfg.num("target_fps");
    fc.video.level_bits = 0;   /* rounded in the decoder's packing (video_producer.h) */
    fc.video.dirty_threshold = (unsigned)cfg.num("dirty_threshold");
    fc.video.settle_ms = (unsigned)cfg.num("dirty_settle_ms");
    fc.video.map_updates = cfg.num("map_updates") == 1;
    fc.video.pan_blocks = cfg.num("pan_blocks") == 1 && vc.tex_height % 4 == 0;
    /* The layer's visibility follows the stream (set_stream); the renderer's
     * stall takes it down if the stream's connection outlives its frames. */
    fc.video.stall_ms = (unsigned)cfg.num("idle_ms");

    sigset_t sigs;
    sigemptyset(&sigs);
    sigaddset(&sigs, SIGINT);
    sigaddset(&sigs, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &sigs, nullptr);
    int sig_fd = signalfd(-1, &sigs, SFD_CLOEXEC);
    if (sig_fd < 0) { log_error("signalfd: %s", strerror(errno)); return 1; }

    GuideSetting guide(cfg.str("hide_bmw_guidance"), cfg.str("state_file"));
    fc.guide_hold = !id8 && guide.hide();
    if (id8) {
        vc.fifo_path.clear();
        vc.udp_port = 0;
    }

    std::string err;
    VideoProducer producer(vc);
    if (id8) {
        LayoutServe mid;
        mid.id = "ic_box_mid";
        mid.crop = mid_hud();
        producer.set_layout(mid);
    }
    MapFeeds feed(fc, !id8 && cfg.num("cluster") == 1, cfg.num("hud") == 1, (unsigned)cfg.num("hud_fps"));
    TurnCardSetting card(cfg.str("turn_card"), cfg.str("turn_card_state_file"));
    if (!id8) {
        feed.set_turn_card_size(card.size_pct());
        feed.set_turn_card(card.mode());
    }
    PerfSetting perf(cfg.str("perf_state_file"));
    const std::string perf_path = cfg.str("perf_state_file");
    GpuTrial gpu_trial(perf_path.empty() ? std::string() : perf_path + ".gpu-trial");
    if (gpu_trial.interrupted() && perf.perf().gpu) {
        log_warn("perf: gpu off: the last run stopped while VPP was first making the map's smaller size");
        perf.gpu_failed();
    }
    feed.set_perf(perf.perf());
    Server server(&feed, &guide, &card, &perf, id8);
    Control control(&server);
    server.set_control(&control);
    GlProbeRun gpu_probe;
    GpuAtlasSamples gpu_samples;
    gpu_probe.set_timeout_ms(8000);
    std::string gpu_exe, gpu_dir;
    int64_t gpu_due = -1;
    unsigned gpu_step = 0;
    {
        /* the GL probe beside this binary, its results beside the FIFO */
        char self[4096];
        const ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
        const std::string exe = n > 0 ? std::string(self, (size_t)n) : std::string();
        const std::string::size_type ex = exe.rfind('/'), fx = vc.fifo_path.rfind('/');
        if (fx != std::string::npos)
            server.set_acc_trace_path(vc.fifo_path.substr(0, fx) + "/acc.jsonl");
        if (ex != std::string::npos && fx != std::string::npos) {
            server.set_glprobe_paths(exe.substr(0, ex) + "/woc-glprobe", vc.fifo_path.substr(0, fx) + "/glprobe.txt");
            if (full_panel && cfg.num("gpu_probe")) {
                gpu_exe = exe.substr(0, ex) + "/woc-gpu-probe";
                gpu_dir = vc.fifo_path.substr(0, fx);
            }
        }
    }
    if (!control.listen(cfg.str("socket_path"), (unsigned)std::strtoul(cfg.str("socket_mode").c_str(), nullptr, 8),
                        cfg.str("socket_group"), &err)) {
        log_error("%s", err.c_str());
        return 1;
    }
    /* The navigation's guidance and manoeuvres (the loop starts it; after
     * the signal mask: vsomeip's threads leave SIGINT and SIGTERM to
     * sig_fd). */
    GuidanceLink guidance;
    guidance.set_hook_socket(cfg.str("guidance_socket"));
    bool guided = false, guidance_tried = cfg.num("guidance") != 1;
    if (guidance_tried)
        log_info("guidance: off; the turn card shows the app's example only, and the map stays over BMW's route");

    PictureShare share("/run/waze-on-cluster/pictures", "tm_oap_app");
    if (!share.listen(&err))
        log_warn("pictures: not shared: %s", err.c_str());

    std::vector<uint8_t> frame;
    StatusLog status_log;
    int64_t last_status_write = -1;
    int64_t last_status_report = -1;
    int64_t last_render_request = -1;
    uint32_t errs_logged = 0;
    int64_t errs_logged_ms = -60000;
    const AltScreen alt((uint16_t)cfg.num("alt_screen_port"), (uint32_t)cfg.num("alt_screen_uid"));
    StreamLiveness liveness(vc.stall_ms);
    NativeSession native;
    HighArea high_area;
    Layouts layouts(vc.tex_width, vc.tex_height, vc.carplay_group, vc.src_crop, id8);
    KeyframeAsk keyframe_ask;
    uint64_t keyframe_seq = 0;
    bool keyframe_said = false;   /* a request that could not be written, said once an episode */
    /* carplay watches the request's folder from its own start (keyframe_ask.h) */
    if (!id8 && !make_request_folder(kKeyframeRequest, &err))
        log_warn("waze: keyframe requests: %s", err.c_str());
    std::string last_detail;
    std::string status;
    std::string last_status_json;
    std::string last_probe_txt;
    std::string last_layouts_line;
    bool active = true;
    bool last_active = true;
    bool last_live = false;
    bool last_frozen = false;
    bool last_stream_lost = false;
    Picture last_picture = Picture::None;
    AltScreen::State alt_state = AltScreen::Unknown;
    int64_t alt_read_ms = 0;
    bool map_aa = false;   /* the map is Android Auto's, as far as can be told */
    std::vector<pollfd> p;
    p.reserve(8);
    for (;;) {
        if (!guidance_tried) {
            guidance_tried = true;
            guided = guidance.start(&err);
            if (!guided)
                log_warn("guidance: %s; the turn card shows the app's example only, and the map stays over BMW's route", err.c_str());
        }
        p.clear();
        p.push_back(pollfd{sig_fd, POLLIN, 0});
        p.push_back(pollfd{control.listen_fd(), POLLIN, 0});
        p.push_back(pollfd{control.owner_fd(), POLLIN, 0});
        p.push_back(pollfd{producer.ready_fd(), POLLIN, 0});
        const size_t feed_fds_from = feed.poll_fds(&p);   /* each target's renderer socket and scale-worker wakeup fd */
        if (guided)
            p.push_back(pollfd{guidance.fd(), POLLIN, 0});   /* a new manoeuvre */
        if (guided && guidance.hook_fd() >= 0)
            p.push_back(pollfd{guidance.hook_fd(), POLLIN, 0});   /* the phone's own guidance */
        const size_t share_at = p.size();
        share.poll_fds(&p);
        const size_t view_at = p.size();
        if (layouts.fd() >= 0)
            p.push_back(pollfd{layouts.fd(), POLLIN, 0});   /* carplay's and aapd's view notices */
        /* A decoded frame wakes it (the producer's ready fd), and so do the
         * renderer's socket and each scale worker's eventfd; otherwise poll
         * every 250 ms while active or disconnected, and every 1000 ms while
         * idle and connected. */
        const int64_t wake = feed.wake_in_ms(now_ms());
        /* and every 250 ms while the map fills the panel, so it goes back
         * to the centre soon after the app's readouts go (Server::tick) */
        const int base_poll = (!active && feed.connected() && !feed.full_live()) ? 1000 : 250;
        int n = poll(p.data(), p.size(), wake >= 0 && wake < base_poll ? (int)wake : base_poll);
        if (n < 0 && errno != EINTR)
            break;
        if (p[0].revents & POLLIN)
            break;
        bool control_ev = false;
        if (control.owner_fd() >= 0 && (p[2].revents & (POLLIN | POLLHUP | POLLERR))) {
            control.on_owner_readable();
            control_ev = true;
        }
        if (p[1].revents & POLLIN) {
            control.on_listen_readable();
            control_ev = true;
        }
        if (view_at < p.size() && (p[view_at].revents & POLLIN))
            layouts.read_notices();
        share.poll(p, share_at);
        Maneuver next;
        if (guided && guidance.take(&next))   /* each pass: it also subscribes once due */
            server.set_guided(next);
        const int64_t now = now_ms();
        server.tick(now, guided && guidance.guiding() == 1);
        feed.set_bmw_route(guided && guidance.bmw_route());
        /* A HUD on its own keeps the map alone. IC_HIGH can use the phone
         * card whenever the cluster is on. On IC_MID the phone card and
         * dashboard layouts both require a live instrument overlay. */
        const bool phone = card.phone() && feed.cluster() &&
                           (!feed.full_panel_configured() || feed.whole_panel());
        const std::string wanted = server.test_layout().empty() ? feed.host_layout() : server.test_layout();
        if (!id8)
            layouts.tick(now, wanted, phone, feed.hosted(), feed.whole_panel(), feed.visible_card(), &producer);
        uint64_t id = 0;
        bool same = false;
        OutputPart part;
        bool gpu_pictured = false;
        uint32_t frame_w = 0, frame_h = 0;
        HudPart hud_part;
        if (producer.take(&frame, &id, &same, &part, &frame_w, &frame_h, &hud_part)) {
            if (gpu_due < 0 && !gpu_exe.empty())
                gpu_due = now + 10000;
            if (!same && share.wanted())
                share.put(frame, frame_w, frame_h, part, id, now);
            if (same) {
                feed.repeat(id, now);
            } else if (part.set()) {
                gpu_pictured = part == feed.part();
                if (gpu_pictured && gpu_due >= 0 && gpu_step == 0)
                    gpu_samples.observe(frame, id, part, vc.tex_width, vc.tex_height, now);
                feed.offer_part(&frame, id, part, now);
            } else {
                if (gpu_due >= 0 && gpu_step == 0)
                    gpu_samples.observe(frame, id, part, vc.tex_width, vc.tex_height, now);
                if (id8 && frame_w == vc.tex_width && frame_h == vc.tex_height)   /* the high display's */
                    hud_part = high_area.part(frame.data(), frame_w, frame_h);
                feed.set_frame_size(frame_w, frame_h, hud_part);   /* a layout's, or the texture's */
                feed.offer(&frame, id, now);
            }
        }
        // Probe once per service run after startup, with each driver in
        // its own child. Never use a result to change the picture.
        if (gpu_probe.running()) {
            GlProbeRun::End end;
            if (gpu_probe.poll(now, &end)) {
                std::istringstream report(end.report);
                std::string line;
                while (std::getline(report, line))
                    log_info("gpu-probe: %.400s", line.c_str());
                if (!end.done)
                    log_warn("gpu-probe: %s", end.error.c_str());
            }
        } else if (gpu_due >= 0 && now >= gpu_due && gpu_step < 2) {
            const bool egl = gpu_step++ == 0;
            const char *arg = egl ? "--egl" : "--cl";
            const auto path = gpu_dir + (egl ? "/gpu-egl.txt" : "/gpu-cl.txt");
            std::string why;
            const int samples = egl ? gpu_samples.release() : -1;
            if (!gpu_probe.start(gpu_exe, path, now, &why, arg, samples))
                log_warn("gpu-probe: %s unavailable: %s", arg, why.c_str());
            if (samples >= 0)
                close(samples);
        }
        if (now - alt_read_ms >= 1000) {
            const AltScreen::State s = cfg.num("alt_screen_port") ? alt.read() : AltScreen::Unknown;
            if (s != alt_state)
                log_info("CarPlay's alternate-screen connection: %s",
                         s == AltScreen::Connected ? "connected" : s == AltScreen::Absent ? "absent" : "not readable");
            alt_state = s;
            alt_read_ms = now;
        }
        if (id8) {
            struct timespec boot;
            if (clock_gettime(CLOCK_BOOTTIME, &boot) == 0 &&
                native.resumed(now, (int64_t)boot.tv_sec * 1000 + boot.tv_nsec / 1000000, now_ms()))
                producer.rejoin_avb();
        }
        /* Whose map it is: the phone whose guidance the navigation shows
         * (guidingProvider: 1 CarPlay, 2 Android Auto); while none or not
         * known, Android Auto's while its stream is the 1280x720 or
         * 1920x1080 that aapd_conf.js plans and CarPlay's alternate screen
         * is not connected, CarPlay's otherwise. Without a saved choice the card
         * follows it (turn_card_setting.h). */
        const int provider = guided ? guidance.provider() : -1;
        uint32_t seq_w = 0, seq_h = 0;
        if (provider > 0)
            map_aa = provider == 2;
        else if (producer.sequence(&seq_w, &seq_h))
            map_aa = alt_state != AltScreen::Connected && ((seq_w == 1280 && seq_h == 720) || (seq_w == 1920 && seq_h == 1080));
        if (!id8 && card.set_projection(map_aa, layouts.has_phone_layout())) {
            log_info("turn card: %s on %s", card.phone() ? "phone" : card.name(), map_aa ? "Android Auto" : "CarPlay");
            feed.set_turn_card(card.mode());
        }
        /* Stream 15 is shared. Only mirror known CarPlay cluster pictures. */
        const bool live = id8 ? native.live(alt_state, producer.last_frame_ms(), now, vc.stall_ms) &&
                                    provider != 2 && producer.sequence(&seq_w, &seq_h) &&
                                    seq_w == 1920 && (seq_h == 900 || seq_h == 720)
                              : liveness.live(alt_state, producer.last_frame_ms(), now);
        const VideoProducer::StreamState st = producer.update_live(live, now);
        producer.set_pictures(feed.wants_frames());
        feed.set_stream(live, st.frozen, st.picture);
        if (share.wanted()) {
            const bool shown = live && !st.frozen && st.picture == Picture::Shown && feed.wants_frames();
            std::vector<uint8_t> newest;
            /* a map standing still has no new picture for the first reader */
            if (shown && share.empty() && feed.latest(&newest, &frame_w, &frame_h, &id))
                share.put(newest, frame_w, frame_h, OutputPart(), id, now);
            share.set_shown(shown);
        }
        feed.set_picture_coming(producer.picture_pending());
        const bool renderer_ev = feed.poll(now, p, feed_fds_from);
        if (feed.fps_cap() != fps_cap) {
            fps_cap = feed.fps_cap();
            const unsigned rate = picture_rate(vc.picture_fps, fps_cap, target_fps, picture_floor);
            char pictures[48] = "a picture for every frame";
            if (rate)
                std::snprintf(pictures, sizeof pictures, "pictures at most %u a second", rate);
            if (fps_cap)
                log_info("render: %s asks for the other videos' upload (others_fps): the map at most %u updates a "
                         "second, %s",
                         feed.fps_cap_app().c_str(), target_fps ? std::min(fps_cap, target_fps) : fps_cap, pictures);
            else
                log_info("render: the map back at %u updates a second, pictures as configured", target_fps);
        }
        /* the full-panel rate holds the pictures as a cap does */
        if (feed.panel_fps() != panel_fps) {
            panel_fps = feed.panel_fps();
            log_info("render: panel rate %s", panel_fps ? ("at " + std::to_string(panel_fps) +
                                                                       " updates a second, pictures at most as many")
                                                                          .c_str()
                                                                    : "off, pictures as configured");
        }
        producer.set_picture_fps(feed.unseen() ? kUnseenFps
                                               : picture_rate(vc.picture_fps, picture_cap(fps_cap, panel_fps),
                                                              target_fps, picture_floor));
        {
            const MapFeed *cf = feed.cluster();
            const OutputPart gpu_asked = cf && cf->gpu_part() ? feed.part() : OutputPart();
            switch (gpu_trial.step(gpu_asked, gpu_pictured, Decoder::parts_refused())) {
            case GpuTrial::Started:
                log_info("perf: gpu: VPP asked for the map at %ux%u", gpu_asked.dw, gpu_asked.dh);
                break;
            case GpuTrial::Confirmed:
                log_info("perf: gpu: VPP made the map at %ux%u", gpu_asked.dw, gpu_asked.dh);
                break;
            case GpuTrial::Refused:
                log_warn("perf: gpu off: VPP refused the map at %ux%u; the CPU scales it", gpu_asked.dw, gpu_asked.dh);
                perf.gpu_failed();
                feed.set_perf(perf.perf());
                break;
            case GpuTrial::None:
                break;
            }
        }
        /* hosted_vpp_scale's part, or perf gpu's (the whole panel's
         * smaller map; its marker written above, before VPP sees it):
         * neither, unset */
        producer.set_part(feed.part());
        producer.retry_sources(now);
        const bool stream_changed = live != last_live || st.frozen != last_frozen || st.picture != last_picture ||
                                    st.stream_lost != last_stream_lost;
        last_live = live;
        last_frozen = st.frozen;
        last_picture = st.picture;
        last_stream_lost = st.stream_lost;
        const bool status_write_due = last_status_write < 0 || now - last_status_write >= 1000;
        const bool status_due = last_status_report < 0 || now - last_status_report >= 500 ||
                                control_ev || renderer_ev || stream_changed || status_write_due;
        if (status_due) {
            FeedStatus fs = feed.status(producer.decode_status(), producer.stream_reason());
            /* iDrive 8's cluster feed is always off: only the HUD's counts there */
            active = live || control.owner_fd() >= 0 || (fs.state != "idle" && !(id8 && fs.state == "off")) ||
                     (fs.hud_state != "off" && fs.hud_state != "idle");
            if (id8) native_cluster(&fs, live);
            status = status_line(fs, card,
                                 turn_card_blocked(guided && !guidance.on_hook() && card.mode() != TurnCardSetting::Off &&
                                                       feed.card_has_map(),
                                                   guidance.guiding(), guidance.nav_view()),
                                 fc.always_packed, perf.perf(), perf.gpu_has_failed(),
                                 !id8 && feed.panel_probe_supported()
                                     ? (feed.panel_probe().empty() ? std::string("off") : feed.panel_probe())
                                     : std::string(),
                                 !id8 && feed.panel_probe_supported() ? feed.panel_layout() : std::string(),
                                 guided ? guidance.route_m() : -1);
            /* The frame rate changes the status every second; the log keeps
             * to its state, reason and target, so the app's last lines are not
             * all status. */
            if (status_log.due(fs, now))
                log_info("status %s", status.c_str());
            server.report(status);
            last_status_report = now;
        } else {
            server.report_logs();
        }
        if (status_write_due) {
            FrameTally::Minute m;
            StreamHealth::Minute sm;
            Backlog::Minute bm;
            FrameTiming::Minute tm;
            uint64_t overflows = 0;
            if (producer.minute(now, &m, &sm, &bm, &tm, &overflows)) {
                const unsigned paced = (unsigned)producer.take_paced();
                char paced_text[48] = "";
                if (vc.picture_fps || paced)
                    std::snprintf(paced_text, sizeof paced_text, ", %u without one for picture_fps", paced);
                log_info("waze: %u frames decoded in the last minute, %u without a picture to catch up%s, %u changed, "
                         "%u corrupted; the last picture is %s; %u losses (%u packets), %llu dropped by the receive "
                         "queue; packets waited %.1f ms on average, %lld ms at most",
                         m.frames + bm.skipped + paced, bm.skipped, paced_text, m.changed, sm.corrupted,
                         m.blank ? "blank" : "not blank",
                         sm.losses, sm.lost, (unsigned long long)overflows, bm.wait_us.mean() / 1000.0,
                         (long long)(bm.wait_us.max / 1000));
                log_info("waze: %s", FrameTiming::describe(tm).c_str());
            }
            producer.track_keyframe_wait(now);
            /* While the picture is lost on CarPlay's cluster stream, ask
             * carplay to request a keyframe from the phone (keyframe_ask.h). */
            std::string ask_line;
            const KeyframeAsk::Ask ask = keyframe_ask.sample(
                now, producer.stream_lost() || producer.keyframe_stall_ms(now) >= StreamHealth::kLostMs,
                !id8 && alt_state == AltScreen::Connected, producer.last_frame_ms(), &ask_line);
            if (!ask_line.empty())
                log_info("%s", ask_line.c_str());
            if (!keyframe_ask.asks())
                keyframe_said = false;
            if (ask != KeyframeAsk::None &&
                !write_request(kKeyframeRequest, KeyframeAsk::request_text(ask, ++keyframe_seq), &err) && !keyframe_said) {
                log_warn("waze: the keyframe request could not be written: %s", err.c_str());
                keyframe_said = true;
            }
            const std::string detail = producer.stream_detail();
            if (producer.stream_lost() && detail != last_detail)
                log_warn("waze: stream lost: %s", detail.c_str());
            const bool detail_changed = detail != last_detail;
            last_detail = detail;
            /* New decode errors, at most once a minute. */
            std::string last_err;
            const uint32_t errs = producer.decode_errors(&last_err);
            if (errs != errs_logged && now - errs_logged_ms >= 60000) {
                log_warn("waze: %u decode errors so far, the last: %s", errs, last_err.c_str());
                errs_logged = errs;
                errs_logged_ms = now;
            }
            const bool status_changed = status != last_status_json;
            if (status_changed) {
                write_sibling_file(cfg.str("fifo_path"), "status.json", status);
                last_status_json = status;
            }
            /* The framing probe and the renderer's own status (targets, the
             * map layer's writes, the upload cap), for the diagnostics. When
             * completely idle, skip the 1 s probe rebuild/rewrite and report
             * request once the idle snapshot is written; a change of the
             * layouts' line (session, notice, request, layout served) is
             * written within the second. */
            const std::string layouts_line = layouts.report(producer);
            const bool layouts_changed = layouts_line != last_layouts_line;
            last_layouts_line = layouts_line;
            if (active || last_active || status_changed || detail_changed || layouts_changed || last_probe_txt.empty()) {
                const std::string probe_txt =
                    producer.probe_report() + "stream: " + (detail.empty() ? "whole" : detail) +
                    (keyframe_ask.asks() ? "; " + std::to_string(keyframe_ask.asks()) + " keyframe requests" : std::string()) +
                    "\n" + layouts_line + feed.report();
                if (probe_txt != last_probe_txt) {
                    write_sibling_file(cfg.str("fifo_path"), "probe.txt", probe_txt);
                    last_probe_txt = probe_txt;
                }
                // Keep live picture/RTP counters at 1 Hz. The detailed
                // renderer dump is only for the saved diagnostics.
                if (active && (log_verbose || !last_active || last_render_request < 0 ||
                               now - last_render_request >= 5000 || detail_changed)) {
                    feed.request_report();
                    last_render_request = now;
                }
            }
            last_active = active;
            last_status_write = now;
        }
    }
    log_info("stopped");
    return 0;
}

void usage()
{
    std::fprintf(stderr,
                 "usage: waze-on-cluster [-c FILE] [-s key=value]... [bench-pack I420_FILE]\n");
}

/* Times pan_blocks' packing (4:2:0 to RGB and the block fit) of each
 * tex_size I420 frame in the file on each supported thread count, ten rounds each. */
int bench_pack(const Config &cfg, const char *path)
{
    uint32_t w = 0, h = 0;
    if (!cfg.size("tex_size", &w, &h) || texture_size_error(w, h) || h % 4) {
        std::fprintf(stderr, "bench-pack: tex_size must be a valid map size with a height that is a multiple of 4\n");
        return 2;
    }
    FILE *f = std::fopen(path, "rb");
    if (!f) { std::fprintf(stderr, "bench-pack: %s: %s\n", path, strerror(errno)); return 2; }
    const size_t frame = (size_t)w * h * 3 / 2;
    std::vector<uint8_t> i420(frame);
    std::vector<std::vector<uint8_t>> atlases;
    while (atlases.size() < 64 && std::fread(i420.data(), 1, frame, f) == frame) {
        std::vector<uint8_t> a((size_t)w * atlas_height(h));
        std::memcpy(a.data(), i420.data(), (size_t)w * h);
        const uint8_t *u = i420.data() + (size_t)w * h, *v = u + (size_t)w / 2 * (h / 2);
        for (uint32_t y = 0; y < h / 2; y++) {
            std::memcpy(&a[(size_t)(h + y) * w], u + (size_t)y * (w / 2), w / 2);
            std::memcpy(&a[(size_t)(h + y) * w + w / 2], v + (size_t)y * (w / 2), w / 2);
        }
        atlases.push_back(std::move(a));
    }
    std::fclose(f);
    if (atlases.empty()) { std::fprintf(stderr, "bench-pack: no whole %ux%u frame in %s\n", w, h, path); return 2; }
    std::vector<uint8_t> out(block_bytes(w, h));
    std::printf("bench-pack: %zu frames of %ux%u, %zu B packed each\n", atlases.size(), w, h, out.size());
    for (unsigned threads = 1; threads <= crk::kMaxPackThreads; threads++) {
        double sum = 0, worst = 0;
        int n = 0;
        for (int round = 0; round < 10; round++)
            for (const std::vector<uint8_t> &a : atlases) {
                const auto t0 = std::chrono::steady_clock::now();
                pack_blocks(a.data(), w, h, out.data(), threads);
                const double ms =
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                sum += ms;
                worst = std::max(worst, ms);
                n++;
            }
        std::printf("bench-pack: %u thread%s: %.2f ms mean, %.2f ms max\n", threads, threads > 1 ? "s" : "",
                    sum / n, worst);
    }
    return 0;
}

}  // namespace

int main(int argc, char **argv)
{
    cld::log_name = "waze-on-cluster";
    Config cfg;
    define_keys(&cfg);
    std::string err;
    int i = 1;
    for (; i < argc && argv[i][0] == '-'; i++) {
        bool has_arg = i + 1 < argc;
        if (!std::strcmp(argv[i], "-c") && has_arg) {
            if (!cfg.load(argv[++i], &err)) { std::fprintf(stderr, "waze-on-cluster: %s\n", err.c_str()); return 2; }
        } else if (!std::strcmp(argv[i], "-s") && has_arg) {
            if (!cfg.set_pair(argv[++i], &err)) { std::fprintf(stderr, "waze-on-cluster: %s\n", err.c_str()); return 2; }
        } else {
            usage();
            return 2;
        }
    }
    log_verbose = (int)cfg.num("verbose");
    signal(SIGPIPE, SIG_IGN);

    if (i == argc) {
        /* Before any source, decoder or renderer connection. The map needs
         * cluster-render's renderers, which link libvsomeip3. */
        std::string why = head_unit_refused();
        if (why.empty())
            why = head_unit_vsomeip3_refused();
        if (!why.empty())
            return serve_refused(cfg, why);
        return serve(cfg);
    }
    if (i + 2 == argc && !std::strcmp(argv[i], "bench-pack"))
        return bench_pack(cfg, argv[i + 1]);
    usage();
    return 2;
}
