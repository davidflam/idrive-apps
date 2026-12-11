// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* The app's notes ({"cmd":"note","text":...}, control.h): lines the app
 * wants in this tool's log, which the Logs page's Save logs collects (the
 * app's own log is not in it), such as what the car sent for a readout.
 *
 * Each goes to the log as "app: <text>", made safe for one log line: bytes
 * outside printable ASCII become '?', and the text is cut to kMaxChars.
 * At most kBurst at once and kPerMinute a minute after that (a token bucket),
 * so an app that sends too many cannot fill the log; the ones left out are
 * counted and said with the next one taken. Not thread-safe. */
#ifndef WOC_APP_NOTE_H
#define WOC_APP_NOTE_H

#include <stdint.h>

#include <string>

namespace woc {

class AppNotes {
public:
    static const size_t kMaxChars = 300;
    static const unsigned kBurst = 20;
    static const unsigned kPerMinute = 30;

    /* text as it goes to the log */
    static std::string clean(const std::string &text)
    {
        std::string out;
        for (size_t i = 0; i < text.size() && out.size() < kMaxChars; i++) {
            const unsigned char c = (unsigned char)text[i];
            out += c >= 0x20 && c < 0x7F ? (char)c : '?';
        }
        return out;
    }

    /* Whether a note at now_ms may go; a note left out is counted. */
    bool take(int64_t now_ms)
    {
        if (!started_) {
            started_ = true;
            at_ = now_ms;
        }
        if (now_ms > at_) {
            tokens_ += (double)(now_ms - at_) * kPerMinute / 60000.0;
            if (tokens_ > kBurst)
                tokens_ = kBurst;
            at_ = now_ms;
        }
        if (tokens_ < 1.0) {
            dropped_++;
            return false;
        }
        tokens_ -= 1.0;
        return true;
    }

    /* The notes left out since the last call; counts again from 0. */
    unsigned take_dropped()
    {
        const unsigned d = dropped_;
        dropped_ = 0;
        return d;
    }

private:
    bool started_ = false;
    int64_t at_ = 0;
    double tokens_ = kBurst;
    unsigned dropped_ = 0;
};

}  // namespace woc

#endif
