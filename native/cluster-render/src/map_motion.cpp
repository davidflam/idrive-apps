/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 David Flam */
#include "map_motion.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace crs {
namespace {

constexpr int kRange = 24;
constexpr int kCoarse = 4;
constexpr int kPatch = 4;
constexpr double kResidual2 = 9.0;

struct Point {
    double x, y, u, v;
};

struct Model {
    double dx = 0, dy = 0, a = 0, b = 0;
    unsigned inliers = 0;
    double error = std::numeric_limits<double>::max();
};

int sad(const uint8_t *a, const uint8_t *b, int w, int x, int y, int u, int v)
{
    int sum = 0;
    for (int py = -kPatch; py <= kPatch; py += 2)
        for (int px = -kPatch; px <= kPatch; px += 2)
            sum += std::abs((int)a[(y + py) * w + x + px] -
                            (int)b[(y + v + py) * w + x + u + px]);
    return sum;
}

int texture(const uint8_t *p, int w, int x, int y)
{
    int score = 0;
    for (int py = -4; py <= 4; py += 4)
        for (int px = -4; px <= 4; px += 4) {
            const int at = (y + py) * w + x + px;
            score += std::abs((int)p[at - 2] - p[at + 2]);
            score += std::abs((int)p[at - 2 * w] - p[at + 2 * w]);
        }
    return score;
}

double residual2(const Point &p, const Model &m)
{
    const double ex = m.dx + m.a * p.x - m.b * p.y - p.u;
    const double ey = m.dy + m.b * p.x + m.a * p.y - p.v;
    return ex * ex + ey * ey;
}

Model score(const std::vector<Point> &points, Model m)
{
    m.inliers = 0;
    m.error = 0;
    for (const Point &p : points) {
        const double e2 = residual2(p, m);
        if (e2 <= kResidual2) {
            ++m.inliers;
            m.error += e2;
        }
    }
    return m;
}

bool plausible(const Model &m)
{
    const double scale = std::hypot(1 + m.a, m.b);
    const double angle = std::atan2(m.b, 1 + m.a);
    return std::abs(m.dx) <= kRange + 6 && std::abs(m.dy) <= kRange + 6 &&
           scale >= .965 && scale <= 1.035 && std::abs(angle) <= .06;
}

void keep(Model candidate, const std::vector<Point> &points, Model *best)
{
    if (!plausible(candidate))
        return;
    candidate = score(points, candidate);
    if (candidate.inliers > best->inliers ||
        (candidate.inliers == best->inliers && candidate.error < best->error))
        *best = candidate;
}

Model refit(const std::vector<Point> &points, const Model &seed)
{
    double mx = 0, my = 0, mu = 0, mv = 0;
    unsigned n = 0;
    for (const Point &p : points) {
        if (residual2(p, seed) > kResidual2)
            continue;
        mx += p.x; my += p.y; mu += p.u; mv += p.v; ++n;
    }
    if (!n)
        return seed;
    mx /= n; my /= n; mu /= n; mv /= n;
    double aa = 0, bb = 0, denom = 0;
    for (const Point &p : points) {
        if (residual2(p, seed) > kResidual2)
            continue;
        const double x = p.x - mx, y = p.y - my, u = p.u - mu, v = p.v - mv;
        aa += x * u + y * v;
        bb += x * v - y * u;
        denom += x * x + y * y;
    }
    if (denom < 1)
        return seed;
    Model out;
    out.a = aa / denom;
    out.b = bb / denom;
    out.dx = mu - out.a * mx + out.b * my;
    out.dy = mv - out.b * mx - out.a * my;
    return plausible(out) ? score(points, out) : seed;
}

}  // namespace

MapMotion estimate_map_motion(const uint8_t *previous, const uint8_t *current, int w, int h)
{
    MapMotion result;
    if (!previous || !current || w < 160 || h < 96)
        return result;

    std::vector<Point> points;
    points.reserve(72);
    const int border = kRange + kPatch + 2;
    const int step_x = std::max(64, (w - 2 * border) / 12);
    const int step_y = std::max(48, (h - 2 * border) / 6);
    const double cx = (w - 1) * .5, cy = (h - 1) * .5;
    for (int y = border + step_y / 2; y < h - border; y += step_y)
        for (int x = border + step_x / 2; x < w - border; x += step_x) {
            if (texture(current, w, x, y) < 180)
                continue;
            // Start at zero so an exact tie on a repeated pattern keeps the
            // static interpretation instead of an arbitrary negative edge.
            int bu = 0, bv = 0, best = sad(current, previous, w, x, y, 0, 0);
            for (int v = -kRange; best && v <= kRange; v += kCoarse)
                for (int u = -kRange; u <= kRange; u += kCoarse) {
                    const int d = sad(current, previous, w, x, y, u, v);
                    if (d < best) { best = d; bu = u; bv = v; }
                }
            const int cu = bu, cv = bv;
            for (int v = std::max(-kRange, cv - 3); best && v <= std::min(kRange, cv + 3); ++v)
                for (int u = std::max(-kRange, cu - 3); u <= std::min(kRange, cu + 3); ++u) {
                    const int d = sad(current, previous, w, x, y, u, v);
                    if (d < best) { best = d; bu = u; bv = v; }
                }
            // Twenty-five samples: tolerate codec noise, reject a weak match.
            if (best <= 600)
                points.push_back({x - cx, y - cy, (double)bu, (double)bv});
        }
    result.points = (unsigned)points.size();
    if (points.size() < 8)
        return result;

    Model best;
    // Translation is common enough to deserve a direct hypothesis.
    for (const Point &p : points)
        keep({p.u, p.v, 0, 0}, points, &best);
    // A pair determines a similarity transform. Widely separated pairs are
    // better conditioned. Fit pairs from up to 16 anchors, but score
    // and refine against every point. Avoid a cubic search on the Atom.
    const size_t stride = (points.size() + 15) / 16;
    for (size_t i = 0; i < points.size(); i += stride)
        for (size_t j = i + stride; j < points.size(); j += stride) {
            const double x = points[j].x - points[i].x, y = points[j].y - points[i].y;
            const double u = points[j].u - points[i].u, v = points[j].v - points[i].v;
            const double den = x * x + y * y;
            if (den < 10000)
                continue;
            Model m;
            m.a = (u * x + v * y) / den;
            m.b = (v * x - u * y) / den;
            m.dx = points[i].u - m.a * points[i].x + m.b * points[i].y;
            m.dy = points[i].v - m.b * points[i].x - m.a * points[i].y;
            keep(m, points, &best);
        }
    best = refit(points, best);
    result.inliers = best.inliers;
    if (best.inliers < 8 || best.inliers * 5 < points.size() * 2)
        return result;

    result.dx = best.dx;
    result.dy = best.dy;
    result.scale = std::hypot(1 + best.a, best.b);
    result.radians = std::atan2(best.b, 1 + best.a);
    if (std::hypot(result.dx, result.dy) < .75 && std::abs(result.radians) < .0015 &&
        std::abs(result.scale - 1) < .0015)
        return result;
    result.valid = true;
    return result;
}

}  // namespace crs
