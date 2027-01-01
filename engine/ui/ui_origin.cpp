#include "ui_origin.hpp"
#include <charconv>
namespace omg::ui {
namespace {
bool asciiEqual(std::string_view a, std::string_view b) {
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i) {
        const char c = a[i];
        if ((c >= 'A' && c <= 'Z' ? c + 32 : c) != b[i])
            return false;
    }
    return true;
}
} // namespace
OriginPolicy classifyOrigin(std::string_view url) noexcept {
    using enum OriginPolicy;
    if (url.size() > 2048 || url.find("..") != url.npos ||
        url.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_~:/?&=#") !=
            url.npos)
        return Denied;
    const auto sep = url.find("://");
    const bool alias = sep == url.npos;
    const auto scheme = url.substr(0, sep);
    const bool web = asciiEqual(scheme, "https") || asciiEqual(scheme, "http");
    if (!alias && !web && !asciiEqual(scheme, "omg"))
        return Denied;
    if (!alias)
        url.remove_prefix(sep + 3);
    const auto end = url.find_first_of("/?#");
    auto host = url.substr(0, end);
    if (end != url.npos && url.substr(end).find(':') != url.npos)
        return Denied;
    if (const auto colon = host.find(':'); colon != host.npos) {
        if (!web)
            return Denied;
        const auto port = host.substr(colon + 1);
        unsigned n;
        const auto [ptr, ec] = std::from_chars(port.data(), port.data() + port.size(), n);
        if (ec != std::errc{} || ptr != port.data() + port.size() || !n || n > 65535)
            return Denied;
        host = host.substr(0, colon);
    }
    if (host.empty() || host.size() > 253 || host.back() == '.' || host.find_first_of("_~&=") != host.npos)
        return Denied;
    if (alias && (host.size() < 5 || !asciiEqual(host.substr(host.size() - 4), ".omg")))
        return Denied;
    for (;;) {
        const auto dot = host.find('.');
        const auto label = host.substr(0, dot);
        if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-')
            return Denied;
        if (dot == host.npos)
            break;
        host.remove_prefix(dot + 1);
    }
    return web ? PublicWeb : GameVirtual;
}
} // namespace omg::ui
