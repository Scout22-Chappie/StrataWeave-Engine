#pragma once
#include <cerrno>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#ifdef _WIN32
#include "engine/persistence/windows_files.hpp"
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace omg::slot_io {
using Path = std::filesystem::path;

inline void require(bool ok, const char *message) {
    if (!ok) throw std::runtime_error(message);
}

#ifdef _WIN32
using File = winfile::DirectoryLock;
inline std::optional<std::string> readFile(const Path &path, std::size_t byteLimit) {
    return winfile::read(path, byteLimit);
}
inline void publish(const Path &path, const File &, std::string_view bytes) {
    winfile::publish(path, bytes);
}
#else
struct File {
    int fd;
    explicit File(int descriptor) : fd(descriptor) {}
    File(const File &) = delete;
    File &operator=(const File &) = delete;
    ~File() {
        if (fd >= 0)
            close(fd);
    }
};

inline std::optional<std::string> readFile(const Path &path, std::size_t byteLimit) {
    File file(open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW));
    if (file.fd < 0 && errno == ENOENT)
        return {};
    struct stat info{};
    require(file.fd >= 0 && !fstat(file.fd, &info) && S_ISREG(info.st_mode) &&
            info.st_size >= 0 && info.st_size <= off_t(byteLimit), "invalid world save file");
    std::string bytes(std::size_t(info.st_size), '\0');
    for (std::size_t pos = 0; pos < bytes.size();) {
        auto n = read(file.fd, bytes.data() + pos, bytes.size() - pos);
        if (n < 0 && errno == EINTR)
            continue;
        require(n > 0, "world save read failed");
        pos += std::size_t(n);
    }
    return bytes;
}

inline void publish(const Path &path, const File &parent, std::string_view bytes) {
    auto temporary = (path.parent_path() / ".omg-world-XXXXXX").string();
    File file(mkostemp(temporary.data(), O_CLOEXEC));
    require(file.fd >= 0, "cannot stage world save");
    try {
        while (!bytes.empty()) {
            auto n = write(file.fd, bytes.data(), bytes.size());
            if (n < 0 && errno == EINTR)
                continue;
            require(n > 0, "world save write failed");
            bytes.remove_prefix(std::size_t(n));
        }
        require(!fsync(file.fd), "world save sync failed");
        require(!close(std::exchange(file.fd, -1)), "world save close failed");
        require(!rename(temporary.c_str(), path.c_str()), "world save publication failed");
    } catch (...) {
        unlink(temporary.c_str());
        throw;
    }
    require(!fsync(parent.fd), "world save durability uncertain, reload before saving");
}
#endif

inline File lock(const Path &path, [[maybe_unused]] bool writing) {
    require(path.has_filename() && path.native().find('\0') == std::string::npos, "invalid world path");
#ifdef _WIN32
    return File(path);
#else
    // Keep the directory locked across both renames and the generation check.
    int fd = open(path.has_parent_path() ? path.parent_path().c_str() : ".",
                  O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) throw std::runtime_error("world save directory unavailable");
    if (flock(fd, writing ? LOCK_EX : LOCK_SH)) {
        close(fd);
        throw std::runtime_error("world save directory lock failed");
    }
    return File(fd);
#endif
}
} // namespace omg::slot_io
