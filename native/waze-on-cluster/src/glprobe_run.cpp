// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
#include "glprobe_run.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <fstream>
#include <sstream>

namespace woc {

GlProbeRun::~GlProbeRun()
{
    if (pid_ > 0) {
        kill(pid_, SIGKILL);
        waitpid(pid_, nullptr, 0);
    }
}

bool GlProbeRun::start(const std::string &exe, const std::string &out_path, int64_t now_ms, std::string *err,
                       const char *diagnostic, int input_fd)
{
    if (pid_ > 0) {
        *err = "already running";
        return false;
    }
    if (access(exe.c_str(), X_OK) != 0) {
        *err = exe + ": " + strerror(errno);
        return false;
    }
    unlink(out_path.c_str());
    /* posix_spawn, not fork: nothing of this process's memory (its
     * decoder's mappings) is copied; unused streams go to /dev/null.
     * The probe lowers its own priority and raises its OOM score first
     * thing (glprobe.cpp). */
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    for (int fd = 0; fd <= 2; fd++) {
        if (fd == STDIN_FILENO && input_fd >= 0)
            posix_spawn_file_actions_adddup2(&fa, input_fd, fd);
        else if (diagnostic && fd == STDOUT_FILENO)
            posix_spawn_file_actions_addopen(&fa, fd, out_path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
        else
            posix_spawn_file_actions_addopen(&fa, fd, "/dev/null", fd ? O_WRONLY : O_RDONLY, 0);
    }
    posix_spawnattr_t at;
    posix_spawnattr_init(&at);
    sigset_t none;
    sigemptyset(&none);
    posix_spawnattr_setsigmask(&at, &none);
    posix_spawnattr_setflags(&at, POSIX_SPAWN_SETSIGMASK);
    char *const argv[] = {const_cast<char *>(exe.c_str()), const_cast<char *>(diagnostic ? diagnostic : out_path.c_str()), nullptr};
    char *const envp[] = {nullptr};
    pid_t pid = -1;
    const int rc = posix_spawn(&pid, exe.c_str(), &fa, &at, argv, envp);
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&at);
    if (rc != 0) {
        *err = std::string("spawn: ") + strerror(rc);
        return false;
    }
    pid_ = pid;
    started_ms_ = now_ms;
    killed_ = false;
    diagnostic_ = diagnostic != nullptr;
    out_path_ = out_path;
    return true;
}

bool GlProbeRun::poll(int64_t now_ms, End *end)
{
    if (pid_ <= 0)
        return false;
    int status = 0;
    const pid_t r = waitpid(pid_, &status, WNOHANG);
    if (r == 0) {
        if (!killed_ && now_ms - started_ms_ > timeout_ms_) {
            kill(pid_, SIGKILL);
            killed_ = true;
        }
        return false;
    }
    const int wait_error = errno;
    if (r < 0 && wait_error == EINTR)
        return false;
    pid_ = -1;
    *end = End();
    if (diagnostic_) {
        // Keep partial results after a timeout or driver failure.
        std::ifstream in(out_path_);
        char buf[16384];
        in.read(buf, sizeof buf);
        end->report.assign(buf, (size_t)in.gcount());
    }
    if (r < 0) {
        end->error = std::string("waitpid: ") + strerror(wait_error);
        return true;
    }
    if (killed_) {
        end->error = "no answer in " + std::to_string(timeout_ms_ / 1000) + " s, stopped";
        return true;
    }
    if (WIFSIGNALED(status)) {
        end->error = std::string("ended by signal ") + std::to_string(WTERMSIG(status));
        return true;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        end->error = "exit " + std::to_string(WIFEXITED(status) ? WEXITSTATUS(status) : -1);
        return true;
    }
    if (diagnostic_) {
        end->done = !end->report.empty();
        if (!end->done)
            end->error = "empty diagnostic report";
        return true;
    }
    std::ifstream in(out_path_);
    std::stringstream text;
    text << in.rdbuf();
    if (!in || !parse(text.str(), end)) {
        end->error = "its results could not be read";
        return true;
    }
    end->done = true;
    return true;
}

bool GlProbeRun::parse(const std::string &text, End *end)
{
    std::istringstream in(text);
    std::string line;
    bool head = false;
    while (std::getline(in, line)) {
        if (line.empty())
            continue;
        const std::string::size_type t1 = line.find('\t');
        if (t1 == std::string::npos)
            return false;
        if (!head) {
            if (line.compare(0, t1, "ramses") != 0)
                return false;
            end->ramses = line.substr(t1 + 1);
            head = true;
            continue;
        }
        const std::string::size_type t2 = line.find('\t', t1 + 1);
        if (t2 == std::string::npos)
            return false;
        Result r;
        r.id = line.substr(0, t1);
        const std::string ok = line.substr(t1 + 1, t2 - t1 - 1);
        if (r.id.empty() || (ok != "0" && ok != "1"))
            return false;
        r.ok = ok == "1";
        r.why = line.substr(t2 + 1);
        end->results.push_back(r);
    }
    return head && !end->results.empty();
}

}  // namespace woc
