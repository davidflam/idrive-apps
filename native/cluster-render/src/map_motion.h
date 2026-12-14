/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 David Flam */
/* A bounded, read-only estimate of the global motion between two luma
 * pictures. It is diagnostic: callers still decide what, if anything, can
 * be reused after checking the real pixels. */
#ifndef CRS_MAP_MOTION_H
#define CRS_MAP_MOTION_H

#include <stdint.h>

namespace crs {

struct MapMotion {
    bool valid = false;
    double dx = 0, dy = 0, radians = 0, scale = 1;
    unsigned inliers = 0, points = 0;
};

/* Maps a current pixel to its source in previous, about the picture centre:
 * source = centre + (dx, dy) + scale * R(radians) * (current - centre).
 * Positive radians turn clockwise in the picture's y-down coordinates. */
MapMotion estimate_map_motion(const uint8_t *previous, const uint8_t *current, int w, int h);

}  // namespace crs

#endif
