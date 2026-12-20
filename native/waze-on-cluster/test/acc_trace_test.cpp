// SPDX-License-Identifier: GPL-3.0-or-later
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#include "acc_trace.h"

using woc::AccTrace;

static void ok(bool yes, const char *name)
{
    if (!yes) {
        std::cerr << "FAIL " << name << "\n";
        std::exit(1);
    }
    std::cout << "ok   " << name << "\n";
}

static std::string read(const std::string &path)
{
    std::ifstream f(path);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

int main()
{
    char dir[] = "/tmp/woc-acc-trace.XXXXXX";
    ok(mkdtemp(dir) != nullptr, "temporary directory");
    const std::string path = std::string(dir) + "/acc.jsonl";
    {
        AccTrace trace(path);
        ok(trace.append("{\"signal\":\"xcc\",\"raw\":44}"), "a compact JSON object is written");
        ok(!trace.append("not json"), "non-object text is rejected");
        ok(!trace.append("{\"line\":\"one\n two\"}"), "a multiline record is rejected");
        ok(!trace.append("{" + std::string(AccTrace::kMaxRecord, 'x') + "}"), "an oversized record is rejected");
    }
    ok(read(path) == "{\"signal\":\"xcc\",\"raw\":44}\n", "only the valid record remains intact");
    {
        AccTrace trace(path);
        ok(trace.append("{\"signal\":\"desired\",\"raw\":60}"), "an existing trace resumes after a service restart");
    }
    ok(read(path) == "{\"signal\":\"xcc\",\"raw\":44}\n{\"signal\":\"desired\",\"raw\":60}\n",
       "restart appends instead of replacing the trace");

    {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        f << std::string(AccTrace::kFileBytes - 8, 'a');
    }
    {
        AccTrace trace(path);
        ok(trace.append("{\"v\":123}"), "a full trace rotates before appending");
    }
    struct stat st;
    ok(stat((path + ".1").c_str(), &st) == 0 && (size_t)st.st_size == AccTrace::kFileBytes - 8,
       "the previous trace is retained at its bounded size");
    ok(read(path) == "{\"v\":123}\n", "the new trace starts with a whole record");

    unlink(path.c_str());
    unlink((path + ".1").c_str());
    rmdir(dir);
    return 0;
}
