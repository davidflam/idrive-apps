// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
#pragma once

#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace woc {

/* A bounded trace for the raw ACC candidates. It deliberately bypasses the
 * app-note quota: the app already reduces the values to compact JSON objects,
 * and the two files form a fixed-size ring collected by Save logs. */
class AccTrace {
public:
    static const size_t kMaxRecord = 1800;
    static const size_t kFileBytes = 4U * 1024U * 1024U;

    AccTrace() = default;
    explicit AccTrace(const std::string &path) : path_(path) {}
    ~AccTrace() { close_file(); }

    AccTrace(const AccTrace &) = delete;
    AccTrace &operator=(const AccTrace &) = delete;

    void set_path(const std::string &path)
    {
        close_file();
        path_ = path;
    }

    bool append(const std::string &record)
    {
        if (!valid(record) || path_.empty())
            return false;
        if (!open_file())
            return false;
        if (bytes_ && bytes_ + record.size() + 1 > kFileBytes && !rotate())
            return false;
        return write_all(record + "\n");
    }

private:
    static bool valid(const std::string &s)
    {
        if (s.size() < 2 || s.size() > kMaxRecord || s.front() != '{' || s.back() != '}')
            return false;
        for (unsigned char c : s) {
            if (c < 0x20 || c > 0x7e)
                return false;
        }
        return true;
    }

    bool open_file()
    {
        if (fd_ >= 0)
            return true;
        fd_ = open(path_.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
        if (fd_ < 0)
            return false;
        struct stat st;
        bytes_ = fstat(fd_, &st) == 0 && st.st_size > 0 ? (size_t)st.st_size : 0;
        return true;
    }

    bool rotate()
    {
        close_file();
        const std::string old = path_ + ".1";
        if (rename(path_.c_str(), old.c_str()) < 0 && errno != ENOENT)
            return false;
        return open_file();
    }

    bool write_all(const std::string &line)
    {
        const off_t before = (off_t)bytes_;
        const char *p = line.data();
        size_t bytes = line.size();
        while (bytes) {
            const ssize_t n = write(fd_, p, bytes);
            if (n > 0) {
                p += n;
                bytes -= (size_t)n;
                bytes_ += (size_t)n;
            } else if (n < 0 && errno == EINTR) {
                continue;
            } else {
                /* A failed write must not leave a torn JSONL record for the
                 * offline decoder. This process is the file's only writer. */
                if (fd_ >= 0) {
                    const int truncated = ftruncate(fd_, before);
                    (void)truncated;
                }
                close_file();
                return false;
            }
        }
        return true;
    }

    void close_file()
    {
        if (fd_ >= 0)
            close(fd_);
        fd_ = -1;
        bytes_ = 0;
    }

    std::string path_;
    int fd_ = -1;
    size_t bytes_ = 0;
};

} // namespace woc
