#pragma once
#include <span>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
namespace omg::ui {
enum class BundleError {
    InvalidManifest,
    VersionMismatch,
    UnsafePath,
    Io,
    TooLarge,
    InvalidHtml,
    HashMismatch
};
struct UiBundle {
    std::string versionHash;
    // Owned validated bytes. Serve these, never reopen the paths for navigation.
    std::vector<std::string> html;
    // Trusted host-provided page names, in manifest hash order.
    static std::expected<UiBundle, BundleError> load(const std::filesystem::path &directory,
                                                     std::span<const std::string_view> bundleApps);
};
} // namespace omg::ui
