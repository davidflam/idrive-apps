/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "thread_stats.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

using namespace crs;

static int failures;

static void ok(const char *name, bool condition)
{
    std::printf("%-4s %s\n", condition ? "ok" : "FAIL", name);
    failures += !condition;
}

static void write_thread(const std::string &root, int tid, const std::string &name,
                         uint64_t cpu, uint64_t wait, uint64_t voluntary, uint64_t involuntary)
{
    const std::string dir = root + "/" + std::to_string(tid);
    mkdir(dir.c_str(), 0700);
    std::ofstream(dir + "/comm") << name << "\n";
    std::ofstream(dir + "/schedstat") << cpu << ' ' << wait << " 9\n";
    std::ofstream(dir + "/status") << "Name:\t" << name << "\n"
                                      << "voluntary_ctxt_switches:\t" << voluntary << "\n"
                                      << "nonvoluntary_ctxt_switches:\t" << involuntary << "\n";
}

int main()
{
    char name[] = "/tmp/thread-stats-XXXXXX";
    const char *made = mkdtemp(name);
    if (!made)
        return 2;
    const std::string root = made;
    write_thread(root, 321, "cluster render", 1000000, 2000000, 3, 4);
    write_thread(root, 654, "map-pack", 4000000, 5000000, 6, 7);

    ThreadStats stats(root, 321);
    ok("disabled sampling is silent", stats.sample(0, false).threads.empty());
    ok("first enabled sample establishes a baseline", stats.sample(100, true).threads.empty());
    write_thread(root, 321, "cluster render", 4500000, 7000000, 8, 10);
    write_thread(root, 654, "map-pack", 9000000, 11000000, 9, 12);
    ok("less than five seconds does not read a new window", stats.sample(5099, true).threads.empty());

    const ThreadStatsResult result = stats.sample(5100, true);
    ok("five-second sample reports each surviving thread", result.interval_ms == 5000 && result.threads.size() == 2);
    if (result.threads.size() != 2)
        return 1;
    auto mixed = result;
    mixed.threads.push_back({700, "map-scan", 0, 0, 0, 0});
    mixed.threads.push_back({800, "driver", 500, 800, 1, 2});
    ok("compact telemetry keeps only main and active map helpers",
       mixed.compact(321) == " main[321]=3500/5000/5/6 map-pack[654]=5000/6000/3/5");
    ok("thread name is made safe for a one-line log",
       result.threads[0].tid == 321 && result.threads[0].name == "cluster_render");
    ok("schedstat nanoseconds become microsecond deltas",
       result.threads[0].cpu_us == 3500 && result.threads[0].wait_us == 5000);
    ok("both context-switch deltas are reported",
       result.threads[1].voluntary == 3 && result.threads[1].involuntary == 5);
    write_thread(root, 321, "new-owner", 1000, 2000, 0, 0);
    write_thread(root, 654, "map-pack", 1000, 2000, 0, 0);
    ok("counter reset and reused TID do not underflow",
       stats.sample(10100, true).threads.empty());

    ThreadStats missing(root + "/gone");
    ok("missing procfs reports one warning", !missing.sample(0, true).warning.empty());
    ok("missing procfs warning is rate limited", missing.sample(5000, true).warning.empty());
    mkdir((root + "/gone").c_str(), 0700);
    write_thread(root + "/gone", 777, "map-index", 1000, 2000, 1, 1);
    const ThreadStatsResult recovered = missing.sample(10000, true);
    ok("procfs recovery is reported and establishes a new baseline",
       recovered.warning == "sampling recovered" && recovered.threads.empty());
    write_thread(root + "/gone", 777, "map-index", 3000, 5000, 2, 3);
    ok("sampling resumes after procfs recovery", missing.sample(15000, true).threads.size() == 1);
    ok("disabling resets without warning", missing.sample(16000, false).warning.empty());

    // The fixture is private and contains no user data.
    for (int tid : {321, 654}) {
        const std::string dir = root + "/" + std::to_string(tid);
        unlink((dir + "/comm").c_str());
        unlink((dir + "/schedstat").c_str());
        unlink((dir + "/status").c_str());
        rmdir(dir.c_str());
    }
    const std::string gone = root + "/gone/777";
    unlink((gone + "/comm").c_str());
    unlink((gone + "/schedstat").c_str());
    unlink((gone + "/status").c_str());
    rmdir(gone.c_str());
    rmdir((root + "/gone").c_str());
    rmdir(root.c_str());
    std::printf(failures ? "%d FAILED\n" : "all ok\n", failures);
    return failures ? 1 : 0;
}
