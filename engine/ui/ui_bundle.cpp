#include "ui_bundle.hpp"

#include "wire.hpp"
#include <format>
#include <fstream>
#ifdef _WIN32
#include <windows.h>
#endif
namespace omg::ui {
namespace fs = std::filesystem;
namespace {
using enum BundleError;
std::expected<std::string, BundleError> read(const fs::path &path, size_t limit) {
    fs::path current = path.root_path();
    std::error_code ec;
    for (const auto &part : path.relative_path()) {
        current /= part;
#ifdef _WIN32
        auto attr = GetFileAttributesW(current.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES)
            return std::unexpected(Io);
        if (attr & FILE_ATTRIBUTE_REPARSE_POINT)
            return std::unexpected(UnsafePath);
#else
        const auto status = fs::symlink_status(current, ec);
        if (ec)
            return std::unexpected(Io);
        if (fs::is_symlink(status))
            return std::unexpected(UnsafePath);
#endif
    }
    if (!fs::is_regular_file(path, ec))
        return std::unexpected(Io);
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto length = file.tellg();
    if (length < 0)
        return std::unexpected(Io);
    if (static_cast<size_t>(length) > limit)
        return std::unexpected(TooLarge);
    std::string bytes(static_cast<size_t>(length), '\0');
    if (!file.seekg(0).read(bytes.data(), static_cast<std::streamsize>(bytes.size())))
        return std::unexpected(Io);
    return bytes;
}
void hashBytes(uint64_t &hash, std::string_view bytes) {
    for (unsigned char c : bytes)
        hash = (hash ^ c) * 1099511628211ULL;
}
} // namespace
std::expected<UiBundle, BundleError> UiBundle::load(const fs::path &directory,
                                                     std::span<const std::string_view> bundleApps) {
    std::error_code ec;
    for (const auto &part : directory)
        if (part == "..")
            return std::unexpected(UnsafePath);
    const auto root = fs::absolute(directory, ec);
    if (ec)
        return std::unexpected(Io);
    const auto manifest = read(root / "manifest.json", 4096);
    if (!manifest)
        return std::unexpected(manifest.error());
    const auto obj = wire::parse(*manifest);
    if (!obj || obj->size() != bundleApps.size() + 2 || !obj->contains("protocolVersion") ||
        !obj->contains("versionHash"))
        return std::unexpected(InvalidManifest);
    if (obj->at("protocolVersion") != "1")
        return std::unexpected(VersionMismatch);
    UiBundle result;
    result.html.reserve(bundleApps.size());
    uint64_t hash = 14695981039346656037ULL;
    for (size_t i = 0; i < bundleApps.size(); ++i) {
        const auto name = bundleApps[i];
        if (!obj->contains(name))
            return std::unexpected(InvalidManifest);
        const auto entry = wire::string(obj->at(name));
        if (entry != std::string(name) + "/index.html")
            return std::unexpected(UnsafePath);
        auto data = read(root / entry, 4 * 1024 * 1024);
        if (!data)
            return std::unexpected(data.error());
        if (!data->starts_with("<!doctype html>") || !data->contains("<script>") ||
            !data->ends_with("</html>"))
            return std::unexpected(InvalidHtml);
        hashBytes(hash, entry);
        hashBytes(hash, *data);
        result.html.push_back(std::move(*data));
    }
    result.versionHash = std::format("{:016x}", hash);
    if (result.versionHash != wire::string(obj->at("versionHash")))
        return std::unexpected(HashMismatch);
    return result;
}
} // namespace omg::ui
