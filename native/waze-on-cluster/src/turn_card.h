// SPDX-License-Identifier: GPL-3.0-or-later
/* The turn card: the next manoeuvre (an arrow, the distance to it and the
 * road it leads to) as a small RGBA picture drawn over the cluster map
 * (MapFeed::set_card), below the phone's own UI or over the top of it, as
 * turn_card_setting.h says.
 *
 * The card is kTurnCardW x kTurnCardH, straight alpha: a dark rounded plate,
 * the arrow in its left square, the distance on the first line and the road
 * on the second. With the time left to the destination, a segment of its own
 * at the right, after a thin grey divider, in the distance's bold; the text
 * left of it ends before the divider. Never the time of arrival: next to
 * the cluster's clock it reads as the time now. Below the
 * arrow it is compact, kTurnCardCompactH high: the arrow smaller and the
 * distance and road side by side on one line, the segment at its end. The arrows are drawn as BMW's own are: a heavy white way to go, the roads not
 * taken grey, a right-hand kind the mirror of its left-hand one. The text
 * is antialiased Roboto (card_font.h), accents and all; a line that does
 * not fit ends in an ellipsis. On the full panel's card a near turn
 * (TurnNear) stands out: its arrow dark on a bright tile, the distance in the
 * tile's colour and the plate outlined in it. */
#ifndef WOC_TURN_CARD_H
#define WOC_TURN_CARD_H

#include <stdint.h>
#include <string>
#include <vector>

namespace woc {

const unsigned kTurnCardW = 360, kTurnCardH = 56, kTurnCardCompactH = 34;
/* The large card: the same 1.4 times as large, drawn at that size (its
 * arrow, plate and text in the large fonts, card_font.h), for the map on
 * the whole cluster panel, where the card at its own size read small (on a
 * photo of an iX3's cluster, 2026-12-11). */
const unsigned kTurnCardLargeW = 504, kTurnCardLargeH = 78, kTurnCardLargeCompactH = 48;
/* Where the card goes in the 1088x480 map, by its top-left corner: centred
 * on the part the cluster shows in full (x 306-782). On photos of a car's
 * cluster (iDrive 7, Google Maps over CarPlay, 2026-11-21) the map shows
 * from its top row down to about y 453 in the middle, the phone's position
 * arrow's circle spans about y 336-386 and the street name the phone writes
 * under it about y 389-415. Bottom is the compact card, between that name
 * and where the cluster's frame ends the map: a two-line card there (at
 * 392) covered the name, and at 344 the arrow. Top is near the map's top
 * edge: at the top of the phone's safe area (y 72) some 70 rows of map
 * showed above the card. */
const int kTurnCardX = 364, kTurnCardBottomY = 418, kTurnCardTopY = 16;

struct Maneuver {
    enum Kind {
        None,   /* no manoeuvre: no card */
        Straight,
        SlightLeft,
        Left,
        SharpLeft,
        SlightRight,
        Right,
        SharpRight,
        UTurn,        /* back over the left, as where traffic keeps right */
        UTurnRight,   /* back over the right, as where traffic keeps left */
        KeepLeft,     /* a fork's left branch, the right one grey */
        KeepRight,
        ExitLeft,     /* off a motorway to the left, the motorway grey */
        ExitRight,
        Roundabout,   /* the ring, and its exit at exit_deg */
        Arrive,       /* the destination: a flag */
        ArriveLeft,   /* the destination on the left of the road */
        ArriveRight,
        Other,  /* a manoeuvre whose arrow is not known (route_box.h): a plain mark */
    };
    Kind kind = None;
    /* Roundabout: where its exit leads, in degrees clockwise from straight
     * ahead (-90 left, 0 straight on, 90 right, 180 back), driven round
     * anticlockwise as where traffic keeps right */
    int exit_deg = 0;
    std::string distance;   /* as shown: "200 m" */
    std::string road;       /* the road after the manoeuvre, or its description */
    std::string remaining;  /* the time left to the destination, "12 min", "1 h 05"; "" none */

    bool operator==(const Maneuver &o) const
    {
        return kind == o.kind && exit_deg == o.exit_deg && distance == o.distance && road == o.road && remaining == o.remaining;
    }
    bool operator!=(const Maneuver &o) const { return !(*this == o); }
};

/* Classic and Premium remain accepted wire names for upgrades from older
 * app profiles. They now select the sole full-panel treatment. */
enum class TurnCardTheme { Original, Minimal, Classic = Minimal, Premium = Minimal };

/* A dashboard theme by the name sent with the dash command. The former
 * classic and premium names are compatibility aliases for Minimal. Unknown
 * names are refused, so callers can fall back to Original. */
bool turn_card_theme(const std::string &name, TurnCardTheme *out);

/* The kind by its name on the control socket ("straight", "slight_left",
 * "left", "sharp_left", "slight_right", "right", "sharp_right", "uturn",
 * "uturn_right", "keep_left", "keep_right", "exit_left", "exit_right",
 * "roundabout", "arrive", "arrive_left", "arrive_right", "other", "none");
 * false for another name. */
bool maneuver_kind(const std::string &name, Maneuver::Kind *out);

/* A distance as shown ("250 m", "0,3 km", "900 ft") in metres; -1 for one
 * that names no unit it knows. */
double turn_card_metres(const std::string &distance);

/* Whether the turn shown is near enough to stand out: within near_m, which
 * the app sets by the car's speed (the dash command's turn_near_m). Once near
 * it stays so, though the car brakes for it and near_m shrinks, until
 * another manoeuvre comes or the distance grows by more than 100 m. */
class TurnNear {
public:
    static const unsigned kDefaultM = 325;   /* an app that says none: 0.2 mi and 1000 ft too */
    bool update(const Maneuver &m, unsigned near_m);

private:
    Maneuver::Kind kind_ = Maneuver::None;
    std::string road_;
    bool near_ = false;
    double least_ = 0;
};

/* The card's size: kTurnCardW x kTurnCardH, compact kTurnCardCompactH
 * high; large, the kTurnCardLarge ones. Above 125%, the centre-map card's
 * texture narrows so its scaled width stays within kTurnCardMaxW. */
const unsigned kTurnCardMaxW = 450;
void turn_card_size(bool compact, bool large, unsigned size_pct, unsigned *w, unsigned *h);

/* The card for m as w * h * 4 bytes of RGBA (turn_card_size); compact, all
 * on one line; large, drawn with the 1.4-times fonts and geometry. Returns
 * its actual texture width. near: the turn stands out, on the themed large
 * card only. */
unsigned render_turn_card(const Maneuver &m, std::vector<uint8_t> *rgba, bool compact = false, bool large = false,
                          unsigned size_pct = 100, TurnCardTheme theme = TurnCardTheme::Original, bool near = false);

}  // namespace woc

#endif
