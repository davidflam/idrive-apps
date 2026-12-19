// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/rgb_process.h"

#include <cassert>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <linux/memfd.h>

using crs::RgbChannel;
using crs::RgbProcess;
using crs::RgbRows;

namespace {

constexpr uint32_t kStride = 2048;
constexpr size_t kBytes = size_t(kStride) * 1080;

bool ready(int fd)
{
    char byte = 'R';
    iovec payload{&byte, 1};
    char control[CMSG_SPACE(sizeof fd)]{};
    msghdr message{};
    message.msg_iov = &payload;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof control;
    cmsghdr *header = CMSG_FIRSTHDR(&message);
    header->cmsg_level = SOL_SOCKET;
    header->cmsg_type = SCM_RIGHTS;
    header->cmsg_len = CMSG_LEN(sizeof fd);
    std::memcpy(CMSG_DATA(header), &fd, sizeof fd);
    return sendmsg(STDOUT_FILENO, &message, MSG_NOSIGNAL) == 1;
}

int worker(bool unmappable)
{
    void *shared = mmap(nullptr, sizeof(RgbChannel), PROT_READ | PROT_WRITE,
                        MAP_SHARED, STDIN_FILENO, 0);
    if (shared == MAP_FAILED)
        return 2;
    auto *channel = static_cast<RgbChannel *>(shared);
#ifdef SYS_memfd_create
    int memory = int(syscall(SYS_memfd_create, "rgb-process-test", MFD_CLOEXEC));
#else
    int memory = -1;
#endif
    if (memory < 0 || ftruncate(memory, kBytes) != 0)
        return 3;
    uint8_t *pixels = nullptr;
    int exported = memory;
    if (unmappable) {
        const std::string path = "/proc/self/fd/" + std::to_string(memory);
        exported = open(path.c_str(), O_PATH | O_CLOEXEC);
        if (exported < 0)
            return 4;
    } else {
        void *mapping = mmap(nullptr, kBytes, PROT_READ, MAP_SHARED, memory, 0);
        if (mapping == MAP_FAILED)
            return 5;
        pixels = static_cast<uint8_t *>(mapping);
    }
    channel->capabilities = RgbChannel::DmaBufInput | RgbChannel::DmaBufWorkerMap;
    channel->dma_stride = kStride;
    channel->dma_size = kBytes;
    if (!ready(exported))
        return 6;
    if (exported != memory)
        close(exported);
    char command = 0;
    if (!unmappable && recv(STDOUT_FILENO, &command, 1, 0) == 1 && command == 'P') {
        bool same = true;
        for (unsigned y = 0; y < 6; ++y)
            same &= !std::memcmp(pixels + size_t(y) * kStride,
                                 channel->atlas + size_t(y) * RgbRows::width,
                                 RgbRows::width);
        const char answer = same ? 'D' : 'E';
        send(STDOUT_FILENO, &answer, 1, MSG_NOSIGNAL);
    }
    return 0;
}

RgbChannel *wait_ready(RgbProcess &process)
{
    for (unsigned i = 0; i < 500; ++i) {
        if (auto *channel = process.ready())
            return channel;
        usleep(10000);
    }
    return nullptr;
}

} // namespace

int main(int argc, char **argv)
{
    if (argc && std::string(argv[0]).find("rgb-process-child-") != std::string::npos)
        return worker(std::string(argv[0]).find("unmappable") != std::string::npos);

    char self[4096];
    const ssize_t length = readlink("/proc/self/exe", self, sizeof self - 1);
    assert(length > 0 && size_t(length) < sizeof self);
    self[length] = 0;
    char folder_template[] = "/tmp/rgb-process-test.XXXXXX";
    const char *folder = mkdtemp(folder_template);
    assert(folder);
    const std::string direct = std::string(folder) + "/rgb-process-child-direct";
    const std::string unmappable = std::string(folder) + "/rgb-process-child-unmappable";
    assert(symlink(self, direct.c_str()) == 0);
    assert(symlink(self, unmappable.c_str()) == 0);

    RgbProcess process;
    assert(process.start(direct));
    RgbChannel *channel = wait_ready(process);
    assert(channel && channel->dma_active == RgbChannel::DmaParentMap);
    // A regular memfd proves the parent mapping decision. It deliberately
    // lacks DMA_BUF_IOCTL_SYNC, so stage switches to the advertised worker
    // map before any write.
    assert(!process.stage(channel->atlas, RgbRows(0, 479)));
    assert(channel->dma_active == RgbChannel::DmaWorkerMap);
    process.stop();

    assert(process.start(unmappable));
    channel = wait_ready(process);
    assert(channel && channel->dma_active == RgbChannel::DmaWorkerMap);
    assert(!process.stage(channel->atlas, RgbRows(0, 479)));
    process.stop();

    unlink(direct.c_str());
    unlink(unmappable.c_str());
    rmdir(folder);
    return 0;
}
