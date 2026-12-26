// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* The control socket: newline-delimited JSON between its owner (the app)
 * and the tool (README.md "Using it").
 *
 *   owner -> tool  {"cmd":"cluster","on":"0"|"1"}  the map on the cluster off or on
 *                  {"cmd":"dash","live":"0"|"1"}  the app's readouts drawn over the panel: with
 *                  cluster_target = panel the map fills the panel only while live 1 comes
 *                  every 2.5 s at least (main.cpp kDashLiveMs); otherwise it is in the centre.
 *                  With live 1, "cover":"x,y,w,h;..." (at most 16, in the panel's pixels): what
 *                  the readouts hide whole; the map's frames go black there while it fills
 *                  the panel (map_feed.h parse_cover, FeedConfig::cover)
 *                  The app sends "theme":"minimal" for both full-panel turn cards.
 *                  Legacy classic and premium requests use the same appearance.
 *                  Missing or unknown values keep the stock card for older apps.
 *                  "turn_near_m":50-2000: from how many metres a turn stands out on the
 *                  card (turn_card.h TurnNear); 325 without it.
 *                  Optional "stats":"..." carries an app timing summary. At most once per 10 s,
 *                  the tool logs it safely with the largest receive interval since the previous
 *                  report. It is diagnostic and never changes the 2.5 s fail-safe.
 *                  {"cmd":"hud","on":"0"|"1"}  the map on the HUD off or on
 *                  {"cmd":"hud","hud_width_pct":"0"|"20".."100"}  the HUD map's size
 *                  {"cmd":"hud","hud_x":"-800".."800","hud_y":...}  where it is, from the centre
 *                  {"cmd":"hud","hud_keep_shown":"0"|"1"}  kept shown over BMW's pop-ups, or not
 *                  {"cmd":"guide","hide":0|1}  BMW's turn box hidden or not (guide_setting.h)
 *                  {"cmd":"turn_card_size","pct":75..150}  steps of 5; status turn_card_size_pct
 *                  {"cmd":"turn_card","mode":"off"|"bottom"|"top"|"band"|"phone"}  the turn card (turn_card_setting.h)
 *                  {"cmd":"maneuver","kind":...,"distance":...,"road":...,"exit":...,"if_idle":1}  what the card shows
 *                  (turn_card.h's kinds; "exit": a roundabout's, in degrees; "if_idle": only while
 *                  the navigation does not guide, card_choice.h); kind "none": nothing
 *                  {"cmd":"perf","stats":"0"|"1",
 *                  "adaptive":"0"|"1","profile":"0"|"1"|"2","gpu":"0"|"1",
 *                  "fixed_fps":"20"|"24"|"25"|"30","scale":"100"|"110"|"125"|"150"|"175"|"200"}  the map's performance techniques, any of
 *                  them (perf_setting.h)
 *                  {"cmd":"note","text":...}  a line for this tool's log, "app: <text>", which
 *                  Save logs collects (app_note.h: made safe, at most 30 a minute)
 *                  {"cmd":"acc","text":"{...}"}  one compact raw ACC JSON object for the
 *                  bounded acc.jsonl trace that Save logs collects
 *                  {"cmd":"glprobe"}  which shaders the unit's RAMSES accepts (glprobe_run.h): nothing
 *                  reaches the cluster; the answers come as glprobe events
 *   tool -> owner  {"ev":"status",...,"hide_bmw_guidance":0|1,"guide_disabled":0|1,
 *                   "cluster":0|1,"hud":0|1,"hud_state":"off"|"disabled"|"idle"|"starting"|"showing"|...,
 *                   "hud_width_pct":...,"hud_max_pct":...,"hud_x":...,"hud_y":...,"hud_room_x":...,"hud_room_y":...,"hud_keep_shown":0|1,
 *                   "turn_card":"off"|"bottom"|"top"|"band"|"phone","always_packed":0|1,
 *                   "perf_stats":0|1,
 *                   "perf_adaptive":0|1,"perf_profile":0|1|2,"perf_effective_scale":...,
 *                   "perf_fixed_fps":20|24|25|30,"perf_scale":100|110|125|150|175|200,"perf_gpu":0|1,"perf_gpu_failed":0|1 (gpu turned off by
 *                   the service, gpu_trial.h, until asked for again)
 *                   [,"map_fps":"9.8","map_kb":214][,"carplay_card":0|1]}
 *                  map_fps and map_kb appear with stats; carplay_card appears when the phone's full layout is available
 *                  hud_max_pct, the widest HUD map size, once the cluster renderer has said which HUD it is;
 *                  hud_room_x/y, how far the HUD map can move from its centre each way, once it is placed
 *                  {"ev":"log","line":...}
 *                  {"ev":"glprobe","state":"running"|"done"|"failed"[,"ramses":...][,"why":...]} and,
 *                  before "done", {"ev":"glprobe","id":...,"ok":0|1,"why":...} per case
 *
 * One connection is the owner; a second one is told "busy" and closed. */
#ifndef WOC_CONTROL_H
#define WOC_CONTROL_H

#include <map>
#include <string>

namespace woc {

/* A flat JSON object of string and number values, as the protocol uses. */
bool parse_flat_json(const std::string &line, std::map<std::string, std::string> *out);
std::string json_escape(const std::string &s);

/* content and a newline in the file name beside fifo_path, in the render's
 * own RuntimeDirectory, by rename, mode 0644: status.json and probe.txt,
 * which the remote diagnostics read without taking the owner slot. */
void write_sibling_file(const std::string &fifo_path, const char *name, const std::string &content);

class Control {
public:
    struct Handler {
        virtual ~Handler() {}
        virtual void on_command(const std::map<std::string, std::string> &msg) = 0;
        virtual void on_owner_connected() = 0;
        virtual void on_owner_gone() = 0;
    };

    explicit Control(Handler *h) : handler_(h) {}
    ~Control();

    /* Listen: the systemd-passed socket if there is one, else create path. */
    bool listen(const std::string &path, unsigned mode, const std::string &group, std::string *err);

    /* For poll(): the listening socket and the owner connection (-1 if none). */
    int listen_fd() const { return listen_fd_; }
    int owner_fd() const { return owner_fd_; }

    void on_listen_readable();
    void on_owner_readable();
    void send(const std::string &json_line);

private:
    void drop_owner();

    Handler *handler_;
    int listen_fd_ = -1;
    int owner_fd_ = -1;
    bool own_path_ = false;
    std::string path_;
    std::string inbuf_;
};

}  // namespace woc

#endif
