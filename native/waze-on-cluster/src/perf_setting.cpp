// SPDX-License-Identifier: GPL-3.0-or-later
#include "perf_setting.h"

#include <fcntl.h>
#include <unistd.h>

#include <cstdio>
#include <fstream>

#include "log.h"

namespace woc {

namespace {

struct Key {
    const char *name;
    bool FeedConfig::Perf::*field;
};
const Key kKeys[] = {{"scroll", &FeedConfig::Perf::scroll},
                     {"smooth", &FeedConfig::Perf::smooth},
                     {"fovea", &FeedConfig::Perf::fovea},
                     {"stats", &FeedConfig::Perf::stats},
                     {"adaptive", &FeedConfig::Perf::adaptive},
                     {"blocks", &FeedConfig::Perf::blocks},
                     {"gpu", &FeedConfig::Perf::gpu}};

bool valid_profile(const std::string &v, unsigned *out)
{
    if (v.size() != 1 || v[0] < '0' || v[0] > '2')
        return false;
    *out = unsigned(v[0] - '0');
    return true;
}

/* the map's sizes, in hundredths smaller */
bool valid_scale(const std::string &v, unsigned *out)
{
    for (unsigned s : {100u, 125u, 150u, 200u})
        if (v == std::to_string(s)) {
            *out = s;
            return true;
        }
    return false;
}

}  // namespace

PerfSetting::PerfSetting(const std::string &state_path) : path_(state_path)
{
    /* the whole panel's map as packed blocks unless the state file says
     * blocks = 0: the palette costs more CPU on the car (2026-12-13) */
    perf_.blocks = true;
    if (access(path_.c_str(), F_OK) != 0)
        return;
    std::ifstream f(path_);
    if (!f) {
        log_warn("%s: cannot read it: the map's performance techniques off", path_.c_str());
        return;
    }
    std::string line;
    while (std::getline(f, line)) {
        if (line == "gpu_failed = 1")
            gpu_failed_ = true;
        if (line.compare(0, 10, "profile = ") == 0 && !valid_profile(line.substr(10), &perf_.profile))
            log_warn("%s: ignoring invalid map profile", path_.c_str());
        if (line.compare(0, 8, "scale = ") == 0 && !valid_scale(line.substr(8), &perf_.scale))
            log_warn("%s: scale must be 100, 125, 150 or 200, not \"%s\": 100", path_.c_str(),
                     line.substr(8).c_str());
        for (const Key &k : kKeys) {
            const std::string prefix = std::string(k.name) + " = ";
            if (line.compare(0, prefix.size(), prefix) != 0)
                continue;
            const std::string v = line.substr(prefix.size());
            if (v != "0" && v != "1")
                log_warn("%s: %s must be 0 or 1, not \"%s\": off", path_.c_str(), k.name, v.c_str());
            perf_.*k.field = v == "1";
        }
    }
}

bool PerfSetting::set(const std::map<std::string, std::string> &msg, bool *bad)
{
    *bad = false;
    FeedConfig::Perf p = perf_;
    for (const Key &k : kKeys) {
        auto it = msg.find(k.name);
        if (it == msg.end())
            continue;
        if (it->second != "0" && it->second != "1") {
            *bad = true;
            continue;
        }
        p.*k.field = it->second == "1";
    }
    const auto profile = msg.find("profile");
    if (profile != msg.end() && !valid_profile(profile->second, &p.profile))
        *bad = true;
    auto sc = msg.find("scale");
    if (sc != msg.end() && !valid_scale(sc->second, &p.scale))
        *bad = true;
    if (p == perf_)
        return false;
    if (p.gpu && !perf_.gpu)
        gpu_failed_ = false;   /* asked for again */
    perf_ = p;
    save();
    return true;
}

void PerfSetting::gpu_failed()
{
    perf_.gpu = false;
    gpu_failed_ = true;
    save();
}

void PerfSetting::save()
{
    std::string text;
    for (const Key &k : kKeys)
        text += std::string(k.name) + " = " + (perf_.*k.field ? "1" : "0") + "\n";
    text += "profile = " + std::to_string(perf_.profile) + "\n";
    text += "scale = " + std::to_string(perf_.scale) + "\n";
    if (gpu_failed_)
        text += "gpu_failed = 1\n";
    const std::string tmp = path_ + ".tmp";
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    const bool whole = fd >= 0 && write(fd, text.data(), text.size()) == (ssize_t)text.size() && fsync(fd) == 0;
    if (fd >= 0)
        close(fd);
    if (!whole || rename(tmp.c_str(), path_.c_str()) != 0) {
        unlink(tmp.c_str());
        log_warn("perf: cannot write %s; the choice lasts until the service stops", path_.c_str());
    }
}

}  // namespace woc
