// SPDX-License-Identifier: GPL-3.0-or-later
/* The distance left to the destination, for the app's charge on arrival:
 * from the cluster's route box (route_box.h, route_left_of), kept between
 * its events. It is said in the status ("route_m"), never drawn here. */
#ifndef WOC_ROUTE_LEFT_H
#define WOC_ROUTE_LEFT_H

#include <stdint.h>

namespace woc {

class RouteLeft {
public:
    /* How long the last distance stands once the box says none: it empties
     * for up to 47 s as a route starts (guided_card.h). A box that says one
     * and then nothing, the car standing still, keeps it. */
    static const int64_t kHoldMs = 60000;
    /* A distance too short for its time is no whole route, as from a phone
     * that lists only the next manoeuvres: under kMinKmh over a time left of
     * more than kSlowS. The charge on arrival would read too high. */
    static const int kMinKmh = 10, kSlowS = 1800;

    /* The distance a box says, metres; -1 it says none. */
    void set(int metres, int64_t now)
    {
        if (metres >= 0) {
            metres_ = metres;
            none_since_ = -1;
        } else if (none_since_ < 0) {
            none_since_ = now;
        }
    }
    void clear()
    {
        metres_ = -1;
        none_since_ = -1;
    }
    /* Metres, or -1; travel_s: the time left, seconds, 0 not known. */
    int metres(int64_t now, uint32_t travel_s) const
    {
        if (metres_ < 0 || (none_since_ >= 0 && now - none_since_ >= kHoldMs))
            return -1;
        if (travel_s > (uint32_t)kSlowS && metres_ * 3.6 < (double)travel_s * kMinKmh)
            return -1;
        return metres_;
    }

private:
    int metres_ = -1;
    int64_t none_since_ = -1;
};

}  // namespace woc

#endif
