// SPDX-License-Identifier: GPL-3.0-or-later
#include "rgb_process.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <thread>

#include <linux/memfd.h>

#include <algorithm>
#include "log.h"

namespace crs {
namespace {

void reap_child(pid_t pid)
{
    int status;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
}

int above_stdio(int fd)
{
    if (fd < 0 || fd > STDERR_FILENO)
        return fd;
    const int copy = fcntl(fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
    const int error = errno;
    close(fd);
    errno = error;
    return copy;
}

void reap_without_blocking(pid_t pid)
{
    int status;
    pid_t result;
    do {
        result = waitpid(pid, &status, WNOHANG);
    } while (result < 0 && errno == EINTR);
    if (result == 0) {
        try {
            std::thread(reap_child, pid).detach();
        } catch (...) {
            log_warn("rgb GPU worker %d could not start its reaper", (int)pid);
        }
    }
}

}  // namespace

RgbProcess::~RgbProcess()
{
    release(true);
}

bool RgbProcess::start(const std::string &path)
{
    release(true);
    failed_ = timed_out_ = false;
    state_ = Stopped;
    if (path.empty() || path[0] != '/') {
        fail("path is not absolute");
        return false;
    }
    if (access(path.c_str(), X_OK) != 0) {
        const std::string why = "executable unavailable: " + std::string(strerror(errno));
        fail(why.c_str());
        return false;
    }

#ifdef SYS_memfd_create
    int memory = (int)syscall(SYS_memfd_create, "cluster-render-rgb", MFD_CLOEXEC);
#else
    int memory = -1;
    errno = ENOSYS;
#endif
    memory = above_stdio(memory);
    if (memory < 0 || ftruncate(memory, sizeof(RgbChannel)) != 0) {
        const int error = errno;
        if (memory >= 0)
            close(memory);
        const std::string why = "shared memory unavailable: " + std::string(strerror(error));
        fail(why.c_str());
        return false;
    }
    void *mapping = mmap(nullptr, sizeof(RgbChannel), PROT_READ | PROT_WRITE, MAP_SHARED, memory, 0);
    if (mapping == MAP_FAILED) {
        const int error = errno;
        close(memory);
        const std::string why = "shared memory mapping failed: " + std::string(strerror(error));
        fail(why.c_str());
        return false;
    }
    int sockets[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets) != 0) {
        const int error = errno;
        munmap(mapping, sizeof(RgbChannel));
        close(memory);
        const std::string why = "control socket failed: " + std::string(strerror(error));
        fail(why.c_str());
        return false;
    }
    sockets[0] = above_stdio(sockets[0]);
    sockets[1] = above_stdio(sockets[1]);
    if (sockets[0] < 0 || sockets[1] < 0) {
        const int error = errno;
        if (sockets[0] >= 0)
            close(sockets[0]);
        if (sockets[1] >= 0)
            close(sockets[1]);
        munmap(mapping, sizeof(RgbChannel));
        close(memory);
        const std::string why = "control socket descriptor failed: " + std::string(strerror(error));
        fail(why.c_str());
        return false;
    }

    posix_spawn_file_actions_t actions;
    int setup = posix_spawn_file_actions_init(&actions);
    const bool actions_ready = setup == 0;
    if (!setup)
        setup = posix_spawn_file_actions_adddup2(&actions, memory, STDIN_FILENO);
    if (!setup)
        setup = posix_spawn_file_actions_adddup2(&actions, sockets[1], STDOUT_FILENO);
    if (!setup)
        setup = posix_spawn_file_actions_addclose(&actions, sockets[0]);
    if (!setup)
        setup = posix_spawn_file_actions_addclose(&actions, memory);
    if (!setup)
        setup = posix_spawn_file_actions_addclose(&actions, sockets[1]);

    posix_spawnattr_t attributes;
    if (!setup)
        setup = posix_spawnattr_init(&attributes);
    const bool attributes_ready = setup == 0;
    sigset_t none;
    sigemptyset(&none);
    if (!setup)
        setup = posix_spawnattr_setsigmask(&attributes, &none);
    if (!setup)
        setup = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGMASK);
    char *const argv[] = {const_cast<char *>(path.c_str()), nullptr};
    char *const environment[] = {nullptr};
    pid_t pid = -1;
    const int result = setup ? setup : posix_spawn(&pid, path.c_str(), &actions, &attributes, argv, environment);
    if (actions_ready)
        posix_spawn_file_actions_destroy(&actions);
    if (attributes_ready)
        posix_spawnattr_destroy(&attributes);
    close(memory);
    close(sockets[1]);
    if (result != 0) {
        close(sockets[0]);
        munmap(mapping, sizeof(RgbChannel));
        const std::string why = "start failed: " + std::string(strerror(result));
        fail(why.c_str());
        return false;
    }

    pid_ = pid;
    socket_ = sockets[0];
    channel_ = static_cast<RgbChannel *>(mapping);
    started_ms_ = cld::now_ms();
    state_ = Starting;
    return true;
}

RgbChannel *RgbProcess::ready()
{
    if (state_ == Ready)
        return channel_;
    if (state_ != Starting)
        return nullptr;
    if (receive('R', 0)) {
        state_ = Ready;
        return channel_;
    }
    if (state_ == Starting && cld::now_ms() - started_ms_ > 20000)
        fail("startup timed out");
    return nullptr;
}

bool RgbProcess::submit()
{
    if (state_ != Ready)
        return false;
    const char command = 'P';
    if (send(socket_, &command, 1, MSG_NOSIGNAL) != 1) {
        fail("could not submit work");
        return false;
    }
    state_ = InFlight;
    return true;
}

bool RgbProcess::finish(int timeout_ms)
{
    if (state_ != InFlight)
        return false;
    if (!receive('D', timeout_ms)) {
        if (state_ == InFlight) {
            timed_out_ = true;
            fail("work timed out");
        }
        return false;
    }
    state_ = Ready;
    return true;
}

void RgbProcess::stop()
{
    release(true);
    state_ = Stopped;
    failed_ = timed_out_ = false;
}

bool RgbProcess::receive(char expected, int timeout_ms)
{
    pollfd descriptor{socket_, POLLIN | POLLHUP | POLLERR, 0};
    const int64_t deadline = cld::now_ms() + timeout_ms;
    int result;
    do {
        const int remaining = timeout_ms ? (int)std::max<int64_t>(0, deadline - cld::now_ms()) : 0;
        result = poll(&descriptor, 1, remaining);
    } while (result < 0 && errno == EINTR && cld::now_ms() < deadline);
    if (result == 0)
        return false;
    if (result < 0) {
        fail("control poll failed");
        return false;
    }
    char answer = 0;
    const ssize_t bytes = recv(socket_, &answer, 1, MSG_DONTWAIT);
    if (bytes == 1 && answer == expected)
        return true;
    if (bytes == 1 && answer == 'E')
        fail("worker reported an error");
    else if (bytes == 0)
        fail("worker closed its control socket");
    else if (bytes < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        if (child_exited())
            fail("worker exited");
    } else
        fail(bytes == 1 ? "unexpected worker response" : "control receive failed");
    return false;
}

bool RgbProcess::child_exited()
{
    if (pid_ <= 0)
        return true;
    int status;
    const pid_t result = waitpid(pid_, &status, WNOHANG);
    if (result == pid_) {
        pid_ = -1;
        return true;
    }
    return result < 0 && errno == ECHILD;
}

void RgbProcess::fail(const char *why)
{
    if (!failed_)
        log_warn("rgb GPU worker disabled: %s", why);
    failed_ = true;
    state_ = Failed;
    release(true);
}

void RgbProcess::release(bool terminate)
{
    if (pid_ > 0) {
        if (terminate)
            kill(pid_, SIGKILL);
        reap_without_blocking(pid_);
        pid_ = -1;
    }
    if (socket_ >= 0) {
        close(socket_);
        socket_ = -1;
    }
    if (channel_) {
        munmap(channel_, sizeof(RgbChannel));
        channel_ = nullptr;
    }
}

}  // namespace crs
