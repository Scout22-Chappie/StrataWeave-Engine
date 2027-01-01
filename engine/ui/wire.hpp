#pragma once
#include <algorithm>
#include <map>
#include <optional>
#include <string_view>

namespace omg::ui::wire {
// Incoming v1 records are flat. Keys and string tokens are printable ASCII
// without escapes. Do not coerce strings, accept duplicate keys or recurse.
using Object = std::map<std::string_view, std::string_view>;
inline std::optional<Object> parse(std::string_view s) {
    auto whitespace = [&] { s.remove_prefix(std::min(s.size(), s.find_first_not_of(" \r\n\t"))); };
    auto take = [&](char c) {
        whitespace();
        if (!s.starts_with(c))
            return false;
        s.remove_prefix(1);
        return true;
    };
    auto token = [&]() -> std::optional<std::string_view> {
        if (!take('"'))
            return {};
        const auto end = s.find('"');
        if (end == s.npos)
            return {};
        const auto text = s.substr(0, end);
        for (unsigned char c : text)
            if (c < 32 || c > 126 || c == '\\')
                return {};
        s.remove_prefix(end + 1);
        return text;
    };
    Object result;
    if (!take('{'))
        return {};
    do {
        auto key = token();
        if (!key || !take(':'))
            return {};
        whitespace();
        const auto start = s;
        if (s.starts_with('"')) {
            if (!token())
                return {};
        } else if (s.starts_with("true"))
            s.remove_prefix(4);
        else if (s.starts_with("false"))
            s.remove_prefix(5);
        else {
            const auto count = s.find_first_not_of("0123456789");
            if (count == 0 || count == s.npos || (count > 1 && s.front() == '0'))
                return {};
            s.remove_prefix(count);
        }
        if (!result.emplace(*key, start.substr(0, start.size() - s.size())).second)
            return {};
    } while (take(','));
    if (!take('}'))
        return {};
    whitespace();
    if (!s.empty())
        return {};
    return result;
}
inline std::string_view string(std::string_view token) {
    return token.starts_with('"') ? token.substr(1, token.size() - 2) : std::string_view{};
}
} // namespace omg::ui::wire
