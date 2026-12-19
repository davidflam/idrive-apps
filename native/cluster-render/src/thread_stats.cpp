/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "thread_stats.h"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <sstream>
#include <unistd.h>

namespace crs {
namespace {

bool number(const char *s, int *value)
{
    if (!s || !*s)
        return false;
    char *end = nullptr;
    const long n = std::strtol(s, &end, 10);
    if (*end || n <= 0 || n > 0x7fffffff)
        return false;
    *value = (int)n;
    return true;
}

bool counter(const std::string &line, const char *key, uint64_t *value)
{
    if (line.compare(0, std::strlen(key), key))
        return false;
    std::istringstream in(line.substr(std::strlen(key)));
    return bool(in >> *value);
}

std::string clean_name(std::string name)
{
    while (!name.empty() && (name.back() == '\n' || name.back() == '\r'))
        name.pop_back();
    for (char &c : name)
        if (c <= ' ' || c == '"' || c == '\\')
            c = '_';
    return name.empty() ? std::string("?") : name;
}

} // namespace

ThreadStats::ThreadStats(std::string task_root, int main_tid)
    : root_(std::move(task_root)), main_tid_(main_tid ? main_tid : getpid()) {}

std::string ThreadStatsResult::compact(int main_tid) const
{
    std::ostringstream out;
    for (const auto &t : threads) {
        if (t.tid != main_tid && (t.name.compare(0, 4, "map-") != 0 ||
            !(t.cpu_us || t.wait_us || t.voluntary || t.involuntary)))
            continue;
        out << ' ' << (t.tid == main_tid ? "main" : t.name) << '[' << t.tid << "]="
            << t.cpu_us << '/' << t.wait_us << '/' << t.voluntary << '/' << t.involuntary;
    }
    return out.str();
}

bool ThreadStats::read(std::map<int, Counters> *out, std::string *error) const
{
    out->clear();
    DIR *dir = opendir(root_.c_str());
    if (!dir) {
        *error = std::string("cannot open ") + root_ + ": " + std::strerror(errno);
        return false;
    }
    for (dirent *entry; (entry = readdir(dir));) {
        int tid = 0;
        if (!number(entry->d_name, &tid))
            continue;
        const std::string base = root_ + "/" + entry->d_name + "/";
        Counters counters;
        {
            std::ifstream comm(base + "comm");
            std::getline(comm, counters.name);
            counters.name = clean_name(counters.name);
            // Skip two file reads per unrelated runtime/driver thread.
            if (tid != main_tid_ && counters.name.compare(0, 4, "map-") != 0)
                continue;
            std::ifstream sched(base + "schedstat");
            if (!comm || !(sched >> counters.cpu_ns >> counters.wait_ns))
                continue; // The thread may have exited between readdir and open.
        }
        std::ifstream status(base + "status");
        std::string line;
        bool voluntary = false, involuntary = false;
        while (std::getline(status, line)) {
            voluntary = counter(line, "voluntary_ctxt_switches:", &counters.voluntary) || voluntary;
            involuntary = counter(line, "nonvoluntary_ctxt_switches:", &counters.involuntary) || involuntary;
        }
        if (!status.is_open() || !voluntary || !involuntary)
            continue;
        (*out)[tid] = counters;
    }
    if (closedir(dir)) {
        *error = std::string("cannot close ") + root_ + ": " + std::strerror(errno);
        return false;
    }
    if (out->empty()) {
        *error = std::string("no readable threads under ") + root_;
        return false;
    }
    return true;
}

ThreadStatsResult ThreadStats::sample(int64_t now_ms, bool enabled)
{
    ThreadStatsResult result;
    if (!enabled) {
        baseline_.clear();
        baseline_ms_ = next_ms_ = -1;
        unavailable_ = false;
        return result;
    }
    if (next_ms_ >= 0 && now_ms < next_ms_)
        return result;
    next_ms_ = now_ms + 5000;

    std::map<int, Counters> current;
    std::string error;
    if (!read(&current, &error)) {
        baseline_.clear();
        baseline_ms_ = -1;
        if (!unavailable_)
            result.warning = error;
        unavailable_ = true;
        return result;
    }
    if (unavailable_)
        result.warning = "sampling recovered";
    unavailable_ = false;
    if (baseline_ms_ >= 0 && now_ms > baseline_ms_) {
        result.interval_ms = now_ms - baseline_ms_;
        for (const auto &item : current) {
            const auto old = baseline_.find(item.first);
            if (old == baseline_.end() || old->second.name != item.second.name)
                continue;
            const Counters &a = item.second, &b = old->second;
            if (a.cpu_ns < b.cpu_ns || a.wait_ns < b.wait_ns ||
                a.voluntary < b.voluntary || a.involuntary < b.involuntary)
                continue;
            result.threads.push_back({item.first, a.name, (a.cpu_ns-b.cpu_ns)/1000,
                                      (a.wait_ns-b.wait_ns)/1000,
                                      a.voluntary-b.voluntary, a.involuntary-b.involuntary});
        }
    }
    baseline_ = std::move(current);
    baseline_ms_ = now_ms;
    return result;
}

} // namespace crs
