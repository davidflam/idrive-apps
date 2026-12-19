// SPDX-License-Identifier: GPL-3.0-or-later
#include "guidance_hook.h"

#include <cstring>

#include "route_box.h"

namespace woc {

namespace {

/* At most this many CarPlay manoeuvres kept by index, and in a list. */
const size_t kMaxManeuvers = 256, kMaxList = 64;

struct Reader {
    const uint8_t *p;
    size_t n, at;
    bool bad;

    bool take(size_t k) { if (bad || k > n - at) { bad = true; return false; } return true; }
    uint8_t u8() { if (!take(1)) return 0; return p[at++]; }
    uint16_t u16() { if (!take(2)) return 0; uint16_t v = (uint16_t)(p[at] | p[at + 1] << 8); at += 2; return v; }
    uint32_t u32()
    {
        if (!take(4))
            return 0;
        uint32_t v = (uint32_t)p[at] | (uint32_t)p[at + 1] << 8 | (uint32_t)p[at + 2] << 16 | (uint32_t)p[at + 3] << 24;
        at += 4;
        return v;
    }
    std::string str()
    {
        const uint16_t k = u16();
        if (k > 255 || !take(k))
            return bad = true, std::string();
        std::string s(reinterpret_cast<const char *>(p + at), k);
        at += k;
        return s;
    }
};

uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | (uint32_t)p[3]; }

bool blank(const std::string &s) { return s.find_first_not_of(' ') == std::string::npos; }

/* iAP2 ManeuverType */
enum {
    kNoTurn = 0, kLeft = 1, kRight = 2, kStraight = 3, kUTurn = 4, kFollowRoad = 5, kEnterRoundabout = 6,
    kExitRoundabout = 7, kOffRamp = 8, kOnRamp = 9, kArriveEndOfNavigation = 10, kStartRoute = 11,
    kArrive = 12, kKeepLeft = 13, kKeepRight = 14, kEnterFerry = 15, kExitFerry = 16, kChangeFerry = 17,
    kStartRouteWithUTurn = 18, kUTurnAtRoundabout = 19, kLeftAtEnd = 20, kRightAtEnd = 21, kOffRampLeft = 22,
    kOffRampRight = 23, kArriveLeft = 24, kArriveRight = 25, kUTurnWhenPossible = 26, kArriveEndOfDirections = 27,
    kRoundaboutExit1 = 28, kRoundaboutExit19 = 46, kSharpLeft = 47, kSharpRight = 48, kSlightLeft = 49,
    kSlightRight = 50, kChangeHighway = 51, kChangeHighwayLeft = 52, kChangeHighwayRight = 53,
};

const uint16_t kHasType = 1, kHasRoad = 2, kHasDescription = 4, kHasDistanceText = 16, kHasUnits = 32, kHasSide = 64,
               kHasExitAngle = 256;
const uint16_t kUpdateState = 1, kUpdateDistanceText = 8, kUpdateUnits = 16, kUpdateList = 128;

}  // namespace

bool decode_hook(const uint8_t *p, size_t n, int *kind, CarPlayUpdate *u, CarPlayManeuver *m, SomeipCall *c)
{
    *kind = 0;
    if (!p || n < 8 || std::memcmp(p, "WOCG", 4) != 0 || p[4] != 1 || p[6] || p[7])
        return false;
    Reader r{p, n, 8, false};
    const int k = p[5];
    if (k == kHookCarPlayUpdate) {
        CarPlayUpdate v;
        v.fields = r.u16();
        v.state = r.u8();
        v.maneuver_state = r.u8();
        v.distance = r.u32();
        v.units = r.u8();
        v.count = r.u16();
        v.distance_text = r.str();
        v.road = r.str();
        const uint16_t len = r.u16();
        if (len > kMaxList)
            return false;
        for (uint16_t i = 0; i < len && !r.bad; i++)
            v.list.push_back(r.u16());
        if (r.bad || r.at != n)
            return false;
        *u = v;
    } else if (k == kHookCarPlayManeuver) {
        CarPlayManeuver v;
        v.fields = r.u16();
        v.index = r.u16();
        v.type = r.u8();
        v.side = r.u8();
        v.junction = r.u8();
        v.exit_angle = (int16_t)r.u16();
        v.distance = r.u32();
        v.units = r.u8();
        v.distance_text = r.str();
        v.road = r.str();
        v.description = r.str();
        const uint8_t len = r.u8();
        if (len > 16)
            return false;
        for (uint8_t i = 0; i < len && !r.bad; i++)
            v.angles.push_back((int16_t)r.u16());
        if (r.bad || r.at != n)
            return false;
        *m = v;
    } else if (k == kHookSomeip) {
        SomeipCall v;
        v.method = r.u16();
        v.version = r.u8();
        r.u8();
        const uint32_t len = r.u32();
        if (r.bad || len != n - r.at)
            return false;
        v.payload.assign(p + r.at, p + n);
        *c = v;
    } else {
        return false;
    }
    *kind = k;
    return true;
}

std::string carplay_distance(const std::string &text, uint8_t units)
{
    if (blank(text))
        return std::string();
    static const char *const names[] = {"km", "mi", "m", "yd", "ft"};
    return units < 5 ? road_text(text) + " " + names[units] : road_text(text);
}

Maneuver carplay_maneuver(const CarPlayManeuver &c)
{
    Maneuver m;
    const bool left_traffic = (c.fields & kHasSide) && c.side == 1;
    switch (c.type) {
    case kNoTurn:
    case kStraight:
    case kFollowRoad:
    case kEnterRoundabout:
    case kExitRoundabout:
    case kStartRoute: m.kind = Maneuver::Straight; break;
    case kLeft:
    case kLeftAtEnd: m.kind = Maneuver::Left; break;
    case kRight:
    case kRightAtEnd: m.kind = Maneuver::Right; break;
    case kSharpLeft: m.kind = Maneuver::SharpLeft; break;
    case kSharpRight: m.kind = Maneuver::SharpRight; break;
    case kSlightLeft: m.kind = Maneuver::SlightLeft; break;
    case kSlightRight: m.kind = Maneuver::SlightRight; break;
    case kUTurn:
    case kStartRouteWithUTurn:
    case kUTurnWhenPossible: m.kind = left_traffic ? Maneuver::UTurnRight : Maneuver::UTurn; break;
    case kKeepLeft:
    case kChangeHighwayLeft: m.kind = Maneuver::KeepLeft; break;
    case kKeepRight:
    case kChangeHighwayRight: m.kind = Maneuver::KeepRight; break;
    case kOffRampLeft: m.kind = Maneuver::ExitLeft; break;
    case kOffRampRight: m.kind = Maneuver::ExitRight; break;
    case kOffRamp: m.kind = left_traffic ? Maneuver::ExitLeft : Maneuver::ExitRight; break;
    case kArriveEndOfNavigation:
    case kArrive:
    case kArriveEndOfDirections: m.kind = Maneuver::Arrive; break;
    case kArriveLeft: m.kind = Maneuver::ArriveLeft; break;
    case kArriveRight: m.kind = Maneuver::ArriveRight; break;
    default:
        if (c.type == kUTurnAtRoundabout || (c.type >= kRoundaboutExit1 && c.type <= kRoundaboutExit19)) {
            /* drawn anticlockwise: where traffic keeps right only */
            if (left_traffic) {
                m.kind = Maneuver::Other;
            } else if (c.fields & kHasExitAngle) {
                int a = c.exit_angle % 360;
                a = a > 180 ? a - 360 : a <= -180 ? a + 360 : a;
                m.kind = Maneuver::Roundabout;
                m.exit_deg = a;
            } else if (c.type == kUTurnAtRoundabout) {
                m.kind = Maneuver::Roundabout;
                m.exit_deg = 180;
            } else {
                m.kind = Maneuver::Other;
            }
        } else {
            m.kind = Maneuver::Other;   /* on and off ferries, motorway entries, a change of motorway */
        }
    }
    if (!(c.fields & kHasType))
        m.kind = Maneuver::Other;
    const std::string road = (c.fields & kHasRoad) && !blank(c.road) ? c.road : (c.fields & kHasDescription) ? c.description : "";
    m.road = road_text(road);
    if (c.fields & kHasDistanceText)
        m.distance = carplay_distance(c.distance_text, (c.fields & kHasUnits) ? c.units : 0xFF);
    return m;
}

bool PhoneGuidance::on_datagram(const uint8_t *p, size_t n, int pid, int64_t now)
{
    int kind = 0;
    CarPlayUpdate u;
    CarPlayManeuver m;
    SomeipCall c;
    if (!decode_hook(p, n, &kind, &u, &m, &c))
        return false;
    if (kind == kHookCarPlayUpdate || kind == kHookCarPlayManeuver) {
        State &s = src_[CarPlay];
        if (s.pid != pid) {   /* another carplay: nothing of the last one's */
            if (s.pid > 0)
                carplay_epoch_++;
            maneuvers_.clear();
            described_since_update_.clear();
            update_ = CarPlayUpdate();
            carplay_ended_ = false;
        }
        s.pid = pid;
        s.at = now;
        if (kind == kHookCarPlayUpdate) {
            const bool has_state = u.fields & kUpdateState;
            const bool ended = has_state && (u.state == 0 || u.state == 2);
            /* Loading a route (3) can be an app switch on the same
             * connection. Rerouting (5) can also reuse old indices. */
            const bool new_route = has_state && (u.state == 3 || u.state == 5) && u.state != update_.state;
            if ((ended && !carplay_ended_) || new_route) {
                const std::set<uint16_t> preceding(update_.list.begin(), update_.list.end());
                /* Route indexes are reusable. Nothing decoded for the old
                 * route may describe this route, even if the new list has
                 * not arrived yet or reuses the same numeric indexes. */
                std::map<uint16_t, CarPlayManeuver> next;
                /* iAP2 commonly describes a new route just before its
                 * rerouting update. Retain only descriptions received
                 * since the preceding update; they cannot have been part
                 * of the preceding current list. An end retains none. */
                if (new_route)
                    for (uint16_t index : described_since_update_) {
                        const auto it = maneuvers_.find(index);
                        if (!preceding.count(index) && it != maneuvers_.end())
                            next.insert(*it);
                    }
                maneuvers_.swap(next);
                update_ = CarPlayUpdate();
                carplay_epoch_++;
            }
            if (has_state)
                carplay_ended_ = ended;
            /* A new first index denotes a new next manoeuvre. Its distance
             * must arrive again; otherwise the previous turn's display
             * string and units would be attached to it. */
            const bool has_list = u.fields & kUpdateList;
            const bool another_first = has_list && !u.list.empty() && !update_.list.empty() &&
                                       u.list.front() != update_.list.front();
            const bool empty_list = has_list && u.list.empty();
            if (another_first || empty_list) {
                update_.fields &= ~(kUpdateDistanceText | kUpdateUnits);
                update_.distance_text.clear();
                update_.units = 0;
            }
            /* An explicit empty current list invalidates the old distance
             * and all decoded indexes. Reusing one requires a fresh
             * ManeuverInformation packet. */
            if (empty_list) {
                maneuvers_.clear();
            } else if (has_list) {
                /* CurrentList is the complete live/future list. Discard an
                 * old index unless it was freshly described immediately
                 * before this update. */
                const std::set<uint16_t> listed(u.list.begin(), u.list.end());
                for (auto it = maneuvers_.begin(); it != maneuvers_.end();) {
                    if (!listed.count(it->first) && !described_since_update_.count(it->first))
                        it = maneuvers_.erase(it);
                    else
                        ++it;
                }
            }
            /* Fields an update leaves out keep their last value. A route
             * end carries no reusable content, even if the packet has
             * distance or list bits set. */
            if (u.fields & kUpdateState)
                update_.state = u.state;
            if (!ended && !empty_list && (u.fields & kUpdateDistanceText))
                update_.distance_text = u.distance_text;
            if (!ended && !empty_list && (u.fields & kUpdateUnits))
                update_.units = u.units;
            if (!ended && has_list)
                update_.list = u.list;
            if (ended)
                update_.fields = kUpdateState;
            else
                update_.fields |= empty_list ? u.fields & ~(kUpdateDistanceText | kUpdateUnits) : u.fields;
            described_since_update_.clear();
        } else if (maneuvers_.size() < kMaxManeuvers || maneuvers_.count(m.index)) {
            /* ManeuverInformation is partial too. Merge fields for the
             * same item, while a lifecycle epoch prevents an old route's
             * values from participating in the merge. */
            CarPlayManeuver &to = maneuvers_[m.index];
            if (m.fields & kHasType) to.type = m.type;
            if (m.fields & kHasRoad) to.road = m.road;
            if (m.fields & kHasDescription) to.description = m.description;
            if (m.fields & kHasDistanceText) to.distance_text = m.distance_text;
            if (m.fields & kHasUnits) to.units = m.units;
            if (m.fields & kHasSide) to.side = m.side;
            if (m.fields & kHasExitAngle) to.exit_angle = m.exit_angle;
            to.fields |= m.fields;
            to.index = m.index;
            to.distance = m.distance;
            to.junction = m.junction;
            to.angles = m.angles;
            described_since_update_.insert(m.index);
        }
        s.guiding = (update_.fields & kUpdateState) && update_.state != 0 && update_.state != 2;
        rebuild_carplay();
        return true;
    }
    State &s = src_[AndroidAuto];
    s.pid = pid;
    s.at = now;
    if (c.method == 9) {   /* setGuidanceState: u32 the state (0 inactive), u32 the provider */
        if (c.payload.size() >= 4 && be32(c.payload.data()) == 0) {
            s.guiding = false;
            s.list.clear();
        }
    } else if (c.method == 11 || c.method == 13) {
        std::vector<RouteBoxEvent> events;
        if (parse_event_list(c.payload.data(), c.payload.size(), &events)) {
            s.list.clear();
            for (const RouteBoxEvent &e : events) {
                const Maneuver x = event_maneuver(e);
                if (x.kind != Maneuver::None)
                    s.list.push_back(x);
            }
            s.guiding = true;
        }
    }
    return true;
}

void PhoneGuidance::rebuild_carplay()
{
    State &s = src_[CarPlay];
    s.list.clear();
    if (!s.guiding)
        return;
    for (size_t i = 0; i < update_.list.size(); i++) {
        const auto it = maneuvers_.find(update_.list[i]);
        if (it == maneuvers_.end())
            break;   /* not described yet: the list ends before it */
        Maneuver m = carplay_maneuver(it->second);
        if (i == 0)
            m.distance = (update_.fields & kUpdateDistanceText)
                             ? carplay_distance(update_.distance_text, (update_.fields & kUpdateUnits) ? update_.units : 0xFF)
                             : std::string();
        s.list.push_back(m);
    }
}

int PhoneGuidance::pick(int provider) const
{
    if (provider == 1)
        return active(CarPlay) ? CarPlay : -1;
    if (provider == 2)
        return active(AndroidAuto) ? AndroidAuto : -1;
    return -1;
}

}  // namespace woc
