// SPDX-License-Identifier: GPL-3.0-or-later
// Reproduce the pinned fixture with:
//   c++ -O2 -std=c++17 tools/google24_complexity.cpp -o /tmp/google24-complexity
//   /tmp/google24-complexity < build/map-videos/google24.nv12 > tools/google24_complexity.csv
// map_field.py verifies the input video's SHA-256 before consuming the fixture.
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {
constexpr int width = 1920;
constexpr int height = 720;

bool covered(int x, int y)
{
    return (x < 88 && y < 112) || (x >= 104 && x < 216 && y < 52) ||
           (x >= 232 && x < 356 && y < 20) ||
           (x >= 784 && x < 812 && y < 64) ||
           (x >= 828 && x < 1116 && y < 92) ||
           (x >= 1612 && x < 1752 && y < 28) ||
           (x >= 1768 && x < 1844 && y < 72) || (x >= 1860 && y < 124) ||
           (((x >= 208 && x < 516) || (x >= 1404 && x < 1712)) &&
            y >= 140 && y < 504) || y >= 668;
}
} // namespace

int main()
{
    constexpr size_t frame_bytes = width * height * 3 / 2;
    std::vector<unsigned char> current(frame_bytes), previous(frame_bytes);
    std::puts("tick,changed");
    for (int tick = -12;
         std::fread(current.data(), 1, current.size(), stdin) == current.size(); ++tick) {
        if (tick >= 0) {
            int changed = 0;
            for (int y = 0; y < height; y += 4) {
                for (int x = 0; x < width; x += 4) {
                    if (covered(x, y))
                        continue;
                    int difference = 0;
                    for (int row = 0; row < 4; ++row) {
                        for (int column = 0; column < 4; ++column) {
                            const int offset = (y + row) * width + x + column;
                            difference += std::abs(int(current[offset]) - previous[offset]);
                        }
                    }
                    if (difference > 16 * 8)
                        ++changed;
                }
            }
            std::printf("%d,%d\n", tick, changed);
        }
        current.swap(previous);
    }
}
