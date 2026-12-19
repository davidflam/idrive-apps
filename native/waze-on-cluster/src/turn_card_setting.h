// SPDX-License-Identifier: GPL-3.0-or-later
/* The overlay (turn_card.h) is shared by the two projections. With no
 * choice saved it follows turn_card in the configuration over CarPlay's
 * map, and is off over Android Auto's. The phone's own CarPlay card
 * takes precedence where its layout is available, preserving that
 * overlay choice (or the defaults) for Android Auto and other builds.
 * Another value in either, or a state file that does not read, counts as
 * off, with a warning. The state file is written whole and renamed into
 * place; one that cannot be written leaves the choice in effect until the
 * service stops, with a warning. */
#ifndef WOC_TURN_CARD_SETTING_H
#define WOC_TURN_CARD_SETTING_H

#include <string>

namespace woc {

class TurnCardSetting {
public:
    enum Mode { Off, Bottom, Top };

    /* conf: turn_card's value; state_path: the app's choice. */
    TurnCardSetting(const std::string &conf, const std::string &state_path);
    Mode mode() const { return phone() ? Off : saved_ ? saved_mode_ : android_auto_ ? Off : conf_mode_; }
    const char *name() const;
    bool offers_phone() const { return !android_auto_ && phone_layout_; }
    bool phone() const { return offers_phone() && phone_; }
    /* The app's choice, "off", "bottom", "top" or, on CarPlay, "phone". */
    bool set(const std::string &value);
    /* True when a change of map or available layouts changes the overlay. */
    bool set_projection(bool aa, bool phone_layout);

private:
    std::string path_;
    Mode conf_mode_ = Off, saved_mode_ = Off;
    bool saved_ = false;
    bool android_auto_ = false;
    bool phone_layout_ = false, phone_ = false;
};

}  // namespace woc

#endif
