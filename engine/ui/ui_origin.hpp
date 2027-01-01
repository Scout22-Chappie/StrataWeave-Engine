#pragma once
#include <string_view>
namespace omg::ui {
enum class OriginPolicy { GameVirtual, PublicWeb, Denied };
[[nodiscard]] OriginPolicy classifyOrigin(std::string_view url) noexcept;
} // namespace omg::ui
