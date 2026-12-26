// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <vector>

namespace {
// The 0.9.3 hash check retains its old opaque cards. Today's translucent
// instrument faces only exclude dashboard.js BEZEL. Apply panel_cover's
// 5-pixel inset and align the resulting coordinates to whole blocks.
std::vector<crk::PixelRect> bezel(unsigned height)
{
    const crk::PixelRect boxes[] = {
        {0,0,96,120}, {96,0,128,60}, {224,0,140,28}, {776,0,44,72},
        {820,0,304,100}, {1604,0,156,36}, {1760,0,92,80}, {1852,0,68,132}
    };
    std::vector<crk::PixelRect> rows;
    for (auto r : boxes) {
        const unsigned left = r.x ? (r.x+8)&~3u : 0;
        const unsigned right = r.x+r.w == 1920 ? 1920 : (r.x+r.w-5)&~3u;
        rows.push_back({left, 0, right-left, (r.h*720/height-5)&~3u});
    }
    return rows;
}

// Save packed pixels after the wire representation was checked byte by
// byte. Only committed frames are recorded. Tick labels retain missed
// deadlines, unlike a consecutive RGB export.
struct PackedTrace {
    std::ofstream file;

    bool open()
    {
        const char *path = std::getenv("MAP_PACKED_TRACE");
        if (!path)
            return true;
        file.open(path, std::ios::binary);
        return bool(file);
    }
    bool write(unsigned tick, const std::vector<uint8_t> &data)
    {
        if (!file.is_open())
            return true;
        for (int i = 0; i < 4; ++i)
            file.put(char(tick >> (i*8)));
        file.write(reinterpret_cast<const char *>(data.data()), data.size());
        return bool(file);
    }
    bool finish()
    {
        if (file.is_open())
            file.close();
        return bool(file);
    }
};
}
