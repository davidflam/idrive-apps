// SPDX-License-Identifier: GPL-3.0-or-later
/* Select the next instruction independently of the map layout. The phone
 * and the cluster's route box can update in either order. All changes,
 * including provider callbacks, are serialized by GuidanceLink's mutex. */
#ifndef WOC_CARD_GUIDANCE_H
#define WOC_CARD_GUIDANCE_H

#include "cluster_nav_view.h"
#include "guidance_hook.h"
#include "guided_card.h"

namespace woc {

struct CardSelection {
    enum Source { None, CarPlay, AndroidAuto, BMW };
    Source source = None;
    const char *reason = "";
    Maneuver turn;

    bool from_phone() const { return source == CarPlay || source == AndroidAuto; }
    const char *name() const
    {
        return source == CarPlay ? "carplay" : source == AndroidAuto ? "android_auto" : source == BMW ? "bmw" : "none";
    }
};

class CardGuidance {
public:
    GuidedCard box;

    void set_provider(int provider)
    {
        const int old = box.provider();
        if (old == provider)
            return;
        /* A first report may follow the first route box. Once the provider
         * is known, a change must not carry an instruction into another app. */
        if (old == 1 || (provider == 1 && old >= 0))
            box.clear_box();
        if (old == 1)
            phone_.gone(PhoneGuidance::CarPlay);
        box.set_provider(provider);
    }

    int pid(PhoneGuidance::Source s) const { return phone_.pid(s); }
    void gone(PhoneGuidance::Source s)
    {
        phone_.gone(s);
        if (s == PhoneGuidance::CarPlay && box.provider() == 1)
            box.clear_box();
    }

    /* Invalidate cached BMW guidance at a route boundary, even when a
     * reroute and the first new turn arrive in a single main-loop pass.
     * A new BMW notification can supply the turn while CarPlay is empty. */
    bool receive(const uint8_t *p, size_t n, int pid, int64_t now)
    {
        const auto epoch = phone_.carplay_epoch();
        const bool had_turn = carplay_turn() != nullptr;
        const bool ended = phone_.carplay_ended();
        if (!phone_.on_datagram(p, n, pid, now) || box.provider() != 1)
            return false;
        const bool boundary = epoch != phone_.carplay_epoch() || (ended && !phone_.carplay_ended());
        if (boundary || (had_turn && !carplay_turn()))
            box.clear_box();
        return boundary;
    }

    CardSelection select(int64_t now, int view) const
    {
        if (box.provider() == 1) {
            if (phone_.carplay_ended())
                return {CardSelection::None, "carplay_ended", {}};
            if (const Maneuver *m = carplay_turn())
                return {CardSelection::CarPlay, "next_turn", *m};
            /* Only the current box is evidence of a turn. A held turn
             * could refer to the route the phone has just discarded. */
            const char *why = "carplay_incomplete";
            if (!phone_.active(PhoneGuidance::CarPlay))
                why = "carplay_unavailable";
            else if (phone_.list(PhoneGuidance::CarPlay).empty())
                why = "carplay_empty";
            if (view == kNavViewOff || view == kNavViewAssisted)
                return {CardSelection::None, view == kNavViewOff ? "bmw_view_off" : "bmw_assisted_view", {}};
            const Maneuver &m = box.current();
            if (usable(m))
                return {CardSelection::BMW, why, m};
            return {CardSelection::None, m.kind == Maneuver::None ? why : "bmw_incomplete", {}};
        }
        if (phone_.pick(box.provider()) == PhoneGuidance::AndroidAuto) {
            const auto &list = phone_.list(PhoneGuidance::AndroidAuto);
            if (!list.empty())
                return {CardSelection::AndroidAuto, "next_turn", list.front()};
            return {CardSelection::None, "android_auto_empty", {}};
        }
        const Maneuver m = box.shown(now);
        if (m.kind != Maneuver::None)
            return {CardSelection::BMW, "route_box", m};
        return {CardSelection::None, box.guiding() == 0 ? "idle" : "bmw_empty", {}};
    }

private:
    static bool usable(const Maneuver &m)
    {
        return m.kind != Maneuver::None && (m.kind != Maneuver::Other || !m.road.empty() || !m.distance.empty());
    }

    const Maneuver *carplay_turn() const
    {
        const auto &list = phone_.list(PhoneGuidance::CarPlay);
        return phone_.active(PhoneGuidance::CarPlay) && !list.empty() && usable(list.front()) ? &list.front() : nullptr;
    }

    PhoneGuidance phone_;
};

}  // namespace woc

#endif
