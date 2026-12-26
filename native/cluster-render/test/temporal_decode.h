// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

// Decode from the uploaded texture alone, independent of the encoder tables.
inline bool decode_temporal(const std::vector<uint8_t> &buf, size_t i, uint8_t *decoded)
{
    if (buf.size() != 180*3840 || i >= 86400)
        return false;
    auto u16 = [&](size_t p) { return buf[p] + 256u*buf[p+1]; };
    const unsigned code = buf[11520+i];
    unsigned id;
    if (code < 192)
        id = u16(10800 + 2*code);
    else if (code < 224)
        id = u16(4*(i/32)) + code-192;
    else {
        const unsigned spill = u16(4*(i/32)+2) + code-224;
        if (spill >= 62400)
            return false;
        id = u16(97920 + 2*spill);
    }
    if (id >= 52*960)
        return false;
    const unsigned c = u16(58*3840 + id*4), s = u16(58*3840 + id*4+2);
    if (c >= 18*960 || s >= 52*960)
        return false;
    std::memcpy(decoded, &buf[110*3840+4*c], 4);
    std::memcpy(decoded+4, &buf[128*3840+4*s], 4);
    return true;
}
