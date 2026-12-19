// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* The GL probe's runner (src/glprobe_run.h) with stand-in probes: shell
 * scripts that write a result file, fail, or never end. */
#include "glprobe_run.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>

#include <string>

using woc::GlProbeRun;

static int failures = 0;
#define CHECK(c)                                                       \
    do {                                                               \
        if (!(c)) {                                                    \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            failures++;                                                \
        }                                                              \
    } while (0)

static int64_t now_ms()
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static std::string dir;

static std::string script(const char *name, const std::string &body)
{
    const std::string path = dir + "/" + name;
    FILE *f = fopen(path.c_str(), "w");
    fprintf(f, "#!/bin/sh\n%s\n", body.c_str());
    fclose(f);
    chmod(path.c_str(), 0755);
    return path;
}

static GlProbeRun::End run(GlProbeRun &r, const std::string &exe)
{
    std::string err;
    GlProbeRun::End end;
    if (!r.start(exe, dir + "/out.txt", now_ms(), &err)) {
        end.error = "start: " + err;
        return end;
    }
    for (int i = 0; i < 1000 && !r.poll(now_ms(), &end); i++)
        usleep(10000);
    return end;
}

int main()
{
    char tmpl[] = "/tmp/glprobe_run_test.XXXXXX";
    dir = mkdtemp(tmpl);

    /* a run that writes its results */
    {
        GlProbeRun r;
        GlProbeRun::End e = run(r, script("good.sh", "printf 'ramses\\t19.0.14\\nes100\\t1\\t\\nes310\\t0\\tERROR: version 310 not supported\\n' > \"$1.tmp\" && mv \"$1.tmp\" \"$1\""));
        CHECK(e.done);
        CHECK(e.error.empty());
        CHECK(e.ramses == "19.0.14");
        CHECK(e.results.size() == 2);
        CHECK(e.results.size() == 2 && e.results[0].id == "es100" && e.results[0].ok && e.results[0].why.empty());
        CHECK(e.results.size() == 2 && e.results[1].id == "es310" && !e.results[1].ok &&
              e.results[1].why == "ERROR: version 310 not supported");
        CHECK(!r.running());
    }
    /* one at a time */
    {
        GlProbeRun r;
        std::string err;
        CHECK(r.start(script("slow.sh", "sleep 1"), dir + "/out.txt", now_ms(), &err));
        CHECK(!r.start(script("slow2.sh", "sleep 1"), dir + "/out.txt", now_ms(), &err) && err == "already running");
        GlProbeRun::End e;
        while (!r.poll(now_ms(), &e))
            usleep(10000);
    }
    /* a failure, a crash, a missing probe, a run past its time, unreadable results */
    {
        GlProbeRun r;
        GlProbeRun::End e = run(r, script("fail.sh", "exit 3"));
        CHECK(!e.done && e.error == "exit 3");
        e = run(r, script("crash.sh", "kill -SEGV $$"));
        CHECK(!e.done && e.error == "ended by signal 11");
        e = run(r, dir + "/none.sh");
        CHECK(!e.done && e.error.find("start:") == 0);
        r.set_timeout_ms(200);
        e = run(r, script("hang.sh", "exec sleep 30"));
        CHECK(!e.done && e.error == "no answer in 0 s, stopped");
        r.set_timeout_ms(GlProbeRun::kTimeoutMs);
        e = run(r, script("junk.sh", "echo junk > \"$1\""));
        CHECK(!e.done && e.error == "its results could not be read");
    }
    // Optional GPU helpers write plain lines to stdout. Keep the previous
    // report out of the next run, even if a driver hangs or exits early.
    {
        GlProbeRun r;
        auto probe = [&](const char *body, const char *arg) {
            GlProbeRun::End e;
            std::string err;
            CHECK(r.start(script("gpu.sh", body), dir + "/gpu.txt", now_ms(), &err, arg));
            for (int i = 0; i < 300 && !r.poll(now_ms(), &e); ++i)
                usleep(10000);
            CHECK(!r.running());
            return e;
        };
        auto e = probe("echo GPU \"$1\"; echo ignored >&2", "--egl");
        CHECK(e.done && e.report == "GPU --egl\n");
        e = probe("echo \"$1\"; exit 3", "--cl");
        CHECK(!e.done && e.report == "--cl\n" && e.error == "exit 3");
        e = probe("exit 0", "--cl");
        CHECK(!e.done && e.report.empty());
        r.set_timeout_ms(250);
        e = probe("echo started; exec sleep 30", "--egl");
        CHECK(!e.done && e.report == "started\n" && !e.error.empty());
        CHECK(run(r, script("again.sh", "printf 'ramses\\t19\\nes100\\t1\\t\\n' > \"$1\"")).done);
    }
    /* A diagnostic can read anonymous sample records from stdin. The
     * caller keeps no descriptor after spawn. */
    {
        const std::string input = dir + "/samples.bin";
        const int fd = open(input.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0600);
        const uint32_t record[] = {1920, 720, 0x04030201};
        CHECK(fd >= 0);
        CHECK(write(fd, record, sizeof record) == (ssize_t)sizeof record);
        CHECK(lseek(fd, 0, SEEK_SET) == 0);
        GlProbeRun r;
        std::string err;
        CHECK(r.start(script("stdin.sh", "od -An -tu4 <&0"), dir + "/stdin.txt", now_ms(), &err, "--egl", fd));
        close(fd);
        GlProbeRun::End e;
        for (int i = 0; i < 300 && !r.poll(now_ms(), &e); ++i)
            usleep(10000);
        CHECK(e.done);
        CHECK(e.report.find("1920") != std::string::npos);
        CHECK(e.report.find("720") != std::string::npos);
        CHECK(e.report.find("67305985") != std::string::npos);
    }
    /* the parser */
    {
        GlProbeRun::End e;
        CHECK(!GlProbeRun::parse("", &e));
        e = GlProbeRun::End();
        CHECK(!GlProbeRun::parse("ramses\t19\n", &e));
        e = GlProbeRun::End();
        CHECK(!GlProbeRun::parse("ramses\t19\nx\t2\t\n", &e));
        e = GlProbeRun::End();
        CHECK(GlProbeRun::parse("ramses\t19\nx\t0\ta\tb\n", &e) && e.results[0].why == "a\tb");
    }
    if (system(("rm -rf " + dir).c_str()) != 0)
        failures++;
    if (failures) {
        fprintf(stderr, "glprobe_run_test: %d failed\n", failures);
        return 1;
    }
    printf("glprobe_run_test: ok\n");
    return 0;
}
