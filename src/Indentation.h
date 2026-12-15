#pragma once

#include <charconv>
#include <optional>
#include <string_view>

namespace Indentation
{
constexpr int defaultWidth = 4;
constexpr int maxWidth = 32;

inline bool valid(long long width)
{
    return width >= 1 && width <= maxWidth;
}

inline int configuredWidth(long long width)
{
    return valid(width) ? static_cast<int>(width) : defaultWidth;
}

inline std::optional<int> parseWidth(std::string_view text)
{
    if (text.empty())
        return {};
    int width;
    auto end = text.data() + text.size();
    auto result = std::from_chars(text.data(), end, width);
    if (result.ec != std::errc{} || result.ptr != end || !valid(width))
        return {};
    return width;
}
}
