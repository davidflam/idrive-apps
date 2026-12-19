/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef CRS_TEST_MAP_REPLAY_H
#define CRS_TEST_MAP_REPLAY_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

// Virtual renderer and one in-flight transfer. Unlike the post-processing
// estimator, a superseded picture never enters the real planner. The next
// delta therefore references the last picture actually committed.
class ReplayClock {
public:
    bool load(const char *file, int ticks)
    {
        std::ifstream in(file);
        // A trace has one affine cost model per source tick. Index by
        // source time even when previous frames have been superseded.
        in >> std::ws;
        if (in.peek() == 'Q') {
            std::string tag;
            if (!(in >> tag) || (tag != "QUEUE1" && tag != "QUEUE2") || ticks <= 0)
                return false;
            timeline_.resize(ticks);
            for (auto &v : timeline_) {
                if (!(in >> v.plan >> v.plan_slope >> v.render >> v.render_slope >> v.dispatch) ||
                    (tag == "QUEUE2" && !(in >> v.per_byte)) || v.per_byte < 0 ||
                    v.plan < 0 || v.render < 0 || v.plan_slope < 0 || v.render_slope < 0 ||
                    v.dispatch < 0 || !(v.plan + v.render + v.dispatch +
                            86400 * (v.plan_slope + v.render_slope) + 691200 * v.per_byte <= 1000000))
                    return false;
            }
            in >> std::ws;
            return in.eof();
        }
        Point p;
        while (in >> p.blocks) {
            if (!(in >> p.plan >> p.render) || p.blocks < 0 || p.blocks > 86400 ||
                p.plan < 0 || p.render < 0 || !(p.plan + p.render <= 1000000) ||
                (!curve_.empty() && p.blocks <= curve_.back().blocks))
                return false;
            curve_.push_back(p);
        }
        return in.eof() && !curve_.empty();
    }

    bool enabled() const { return !curve_.empty() || !timeline_.empty(); }
    int64_t start(int64_t arrival) const { return std::max(arrival, (available_ + 999) / 1000); }
    struct Point { double blocks, plan, render; };
    Point finish(unsigned tick, int64_t arrival, int64_t start_ms, uint64_t blocks, uint64_t bytes, int rate, bool fresh)
    {
        const Slice *s = timeline_.empty() ? nullptr : &timeline_.at(tick);
        const Point p = s ? Point{double(blocks), s->plan + blocks * s->plan_slope,
                                   s->render + blocks * s->render_slope + bytes * s->per_byte} : cost(blocks);
        const auto done = start_ms*1000 + int64_t(std::lround(p.plan + p.render));
        // The non-render portion of service can overlap transmission.
        // It gates the next offer only and never inflates encoder feedback.
        const auto submit = std::max(done, wire_);
        available_ = std::max(submit, done + (s ? int64_t(std::lround(s->dispatch)) : 0));
        wire_ = submit + int64_t((bytes * 1000000 + rate - 1) / rate);
        if (fresh) {
            latency_.push_back((wire_ - arrival*1000)/1000.);
            cpu_path_.push_back((done - start_ms*1000)/1000.);
            last_ = wire_;
        }
        return p;
    }

    double seconds(int64_t first_ms, double duration) const
    {
        return std::max(duration, (last_-first_ms*1000)/1e6);
    }
    double latency(unsigned q) { return percentile(latency_, q); }
    double stage(unsigned q) { return percentile(cpu_path_, q); }
    unsigned replaced = 0;

private:
    struct Slice { double plan, plan_slope, render, render_slope, dispatch, per_byte = 0; };
    std::vector<Slice> timeline_;
    std::vector<Point> curve_;
    std::vector<double> latency_, cpu_path_;
    int64_t available_ = 0, wire_ = 0, last_ = 0;

    static double percentile(std::vector<double> &v, unsigned q)
    {
        if (v.empty())
            return 0;
        std::sort(v.begin(), v.end());
        return v[(q*v.size()+99)/100-1];
    }

    Point cost(double n) const
    {
        if (n <= curve_.front().blocks)
            return curve_.front();
        for (size_t i = 1; i < curve_.size(); ++i) {
            const auto &a = curve_[i-1], &b = curve_[i];
            if (n <= b.blocks) {
                const double f = (n-a.blocks)/(b.blocks-a.blocks);
                return {n, a.plan + f*(b.plan-a.plan), a.render + f*(b.render-a.render)};
            }
        }
        return curve_.back();
    }
};
#endif
