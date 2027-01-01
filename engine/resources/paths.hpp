#pragma once

#include <filesystem>
#include <string>

namespace omg {
// Freeze relative inputs before dispatch. Preserve absolute paths verbatim:
// collapsing '..' across a symlink, or in a Windows extended path, changes I/O.
inline std::filesystem::path resourcePath(const std::filesystem::path &path) {
    return path.is_absolute() ? path : std::filesystem::absolute(path);
}

inline std::string resourceName(const std::filesystem::path &path) {
#ifdef _WIN32
    const auto utf8 = path.u8string();
    return {reinterpret_cast<const char *>(utf8.data()), utf8.size()};
#else
    return path.native();
#endif
}
} // namespace omg
