// SPDX-License-Identifier: GPL-3.0-or-later
#include "rgb_process.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <thread>
#include <cstring>

#include <linux/memfd.h>

#include <algorithm>
#include "log.h"

namespace crs {
namespace {

constexpr int64_t kStartupTimeoutMs = 50000;
constexpr char kCacheDirectory[] = "/run/cluster-render/gpu-cache";

struct DmaBufSync { uint64_t flags; };
constexpr uint64_t kDmaBufSyncWrite = 2;
constexpr uint64_t kDmaBufSyncEnd = 4;
#define CRS_DMA_BUF_IOCTL_SYNC _IOW('b', 0, DmaBufSync)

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
    failure_.clear();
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
    // RuntimeDirectory=cluster-render makes this a service-private, bounded
    // cache that is removed with /run. If the runtime directory is absent
    // (host tests or an older unit), retain the previous empty environment
    // and let the driver run without a cache.
    const bool made_cache = mkdir(kCacheDirectory, 0700) == 0 || errno == EEXIST;
    struct stat cache_status{};
    const bool private_cache = made_cache && stat(kCacheDirectory, &cache_status) == 0 &&
                               S_ISDIR(cache_status.st_mode) && cache_status.st_uid == geteuid() &&
                               !(cache_status.st_mode & 0077) && access(kCacheDirectory, W_OK | X_OK) == 0;
    char home[] = "HOME=/run/cluster-render/gpu-cache";
    char cache[] = "XDG_CACHE_HOME=/run/cluster-render/gpu-cache";
    char *cache_environment[] = {home, cache, nullptr};
    char *empty_environment[] = {nullptr};
    char **environment = private_cache ? cache_environment : empty_environment;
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
    log_info("rgb GPU worker %d starting: cache %s, deadline %lld ms", (int)pid_,
             private_cache ? kCacheDirectory : "disabled", (long long)kStartupTimeoutMs);
    return true;
}

RgbChannel *RgbProcess::ready()
{
    if (state_ == Ready)
        return channel_;
    if (state_ != Starting)
        return nullptr;
    if (receive_ready()) {
        state_ = Ready;
        return channel_;
    }
    if (state_ == Starting && cld::now_ms() - started_ms_ > kStartupTimeoutMs)
        fail("startup timed out");
    return nullptr;
}

bool RgbProcess::receive_ready()
{
    pollfd descriptor{socket_, POLLIN | POLLHUP | POLLERR, 0};
    int result;
    do {
        result = poll(&descriptor, 1, 0);
    } while (result < 0 && errno == EINTR);
    if (result == 0)
        return false;
    if (result < 0) {
        fail("control poll failed");
        return false;
    }
    char answer = 0;
    iovec payload{&answer, 1};
    char control[CMSG_SPACE(sizeof(int))]{};
    msghdr message{};
    message.msg_iov = &payload;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof control;
    const ssize_t bytes = recvmsg(socket_, &message, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
    if (bytes == 1 && answer == 'R') {
        cmsghdr *header = CMSG_FIRSTHDR(&message);
        if (header && header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_RIGHTS &&
            header->cmsg_len >= CMSG_LEN(sizeof(int))) {
            std::memcpy(&dma_fd_, CMSG_DATA(header), sizeof dma_fd_);
            dma_size_ = channel_->dma_size;
            const bool metadata = (channel_->capabilities & RgbChannel::DmaBufInput) &&
                                  channel_->dma_stride >= RgbRows::width && channel_->dma_stride <= 16384 &&
                                  dma_size_ == size_t(channel_->dma_stride) * RgbRows::height * 3 / 2;
            const off_t fd_size = dma_fd_ >= 0 ? lseek(dma_fd_, 0, SEEK_END) : -1;
            const bool bounds = fd_size < 0 || uint64_t(fd_size) >= dma_size_;
            if (dma_fd_ >= 0 && metadata && bounds) {
                // The renderer only writes this allocation. Some DRM
                // exporters reject a read/write mapping while permitting a
                // write-only one, so request exactly the access we need.
                void *mapping = mmap(nullptr, dma_size_, PROT_WRITE, MAP_SHARED, dma_fd_, 0);
                if (mapping != MAP_FAILED) {
                    dma_ = static_cast<uint8_t *>(mapping);
                    channel_->dma_active = RgbChannel::DmaParentMap;
                } else if (channel_->capabilities & RgbChannel::DmaBufWorkerMap) {
                    const int error = errno;
                    const int flags = fcntl(dma_fd_, F_GETFL);
                    log_info("rgb GPU DMA-BUF parent mapping unavailable: %s (fd flags 0x%x), using worker mapping",
                             strerror(error), flags);
                    channel_->dma_active = RgbChannel::DmaWorkerMap;
                    close(dma_fd_);
                    dma_fd_ = -1;
                } else {
                    log_warn("rgb GPU DMA-BUF input unavailable: parent mapping failed: %s", strerror(errno));
                    close(dma_fd_);
                    dma_fd_ = -1;
                }
            } else if (dma_fd_ >= 0) {
                log_warn("rgb GPU DMA-BUF input unavailable: invalid worker metadata or size");
                close(dma_fd_);
                dma_fd_ = -1;
            }
        }
        return true;
    }
    if (bytes == 1 && answer == 'E')
        fail("worker reported an error");
    else if (bytes == 0) {
        const auto why = child_failure("worker closed its control socket before ready");
        fail(why.c_str());
    }
    else if (bytes < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        if (child_exited())
            fail("worker exited");
    } else
        fail(bytes == 1 ? "unexpected worker response" : "control receive failed");
    return false;
}

bool RgbProcess::stage(const uint8_t *atlas, const RgbRows &rows)
{
    if (!channel_ || channel_->dma_active != RgbChannel::DmaParentMap || !dma_ ||
        channel_->dma_stride < RgbRows::width)
        return false;
    DmaBufSync sync{kDmaBufSyncWrite};
    if (ioctl(dma_fd_, CRS_DMA_BUF_IOCTL_SYNC, &sync) != 0) {
        disable_parent_dma("start sync", errno);
        return false;
    }
    const auto copy = [&](size_t offset, size_t bytes) {
        const size_t first = offset / RgbRows::width;
        const size_t rows_count = bytes / RgbRows::width;
        for (size_t row = 0; row < rows_count; ++row)
            std::memcpy(dma_ + (first + row) * channel_->dma_stride,
                        atlas + offset + row * RgbRows::width, RgbRows::width);
    };
    copy(rows.y_offset, rows.y_bytes);
    copy(rows.uv_offset, rows.uv_bytes);
    sync.flags = kDmaBufSyncWrite | kDmaBufSyncEnd;
    if (ioctl(dma_fd_, CRS_DMA_BUF_IOCTL_SYNC, &sync) != 0) {
        disable_parent_dma("end sync", errno);
        return false;
    }
    return true;
}

void RgbProcess::disable_parent_dma(const char *stage, int error)
{
    if (dma_) {
        munmap(dma_, dma_size_);
        dma_ = nullptr;
        dma_size_ = 0;
    }
    if (dma_fd_ >= 0) {
        close(dma_fd_);
        dma_fd_ = -1;
    }
    const bool worker = channel_ && (channel_->capabilities & RgbChannel::DmaBufWorkerMap);
    if (channel_)
        channel_->dma_active = worker ? RgbChannel::DmaWorkerMap : RgbChannel::DmaDisabled;
    if (worker)
        log_info("rgb GPU DMA-BUF parent %s unavailable: %s, using worker mapping", stage, strerror(error));
    else
        log_warn("rgb GPU DMA-BUF input disabled: %s failed: %s", stage, strerror(error));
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
    else if (bytes == 0) {
        const auto why = child_failure("worker closed its control socket during work");
        fail(why.c_str());
    }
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

std::string RgbProcess::child_failure(const char *fallback)
{
    if (pid_ <= 0)
        return fallback;
    int status = 0;
    pid_t result = 0;
    for (unsigned attempt = 0; attempt < 3 && result == 0; ++attempt) {
        do {
            result = waitpid(pid_, &status, WNOHANG);
        } while (result < 0 && errno == EINTR);
        // EOF normally precedes the child becoming waitable by only a
        // scheduler turn. Spend at most 2 ms here to preserve its exit cause
        // in the diagnostic instead of killing it from release().
        if (result == 0 && attempt < 2)
            poll(nullptr, 0, 1);
    }
    if (result != pid_)
        return fallback;
    pid_ = -1;
    if (WIFSIGNALED(status))
        return "worker exited on signal " + std::to_string(WTERMSIG(status));
    if (WIFEXITED(status))
        return "worker exited with status " + std::to_string(WEXITSTATUS(status));
    return fallback;
}

void RgbProcess::fail(const char *why)
{
    if (!failed_) {
        failure_ = why;
        log_warn("rgb GPU worker disabled: %s", why);
    }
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
    if (dma_) {
        munmap(dma_, dma_size_);
        dma_ = nullptr;
        dma_size_ = 0;
    }
    if (dma_fd_ >= 0) {
        close(dma_fd_);
        dma_fd_ = -1;
    }
}

}  // namespace crs
