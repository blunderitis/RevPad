#pragma once

#include <charconv>
#include <chrono>
#include <cctype>
#include <climits>
#include <optional>
#include <string>
#include <string_view>

namespace ClangProtocol
{
constexpr auto requestTimeout = std::chrono::seconds(30);
constexpr size_t maxMessageBytes = 64 * 1024 * 1024;

inline std::optional<int> integer(double value)
{
    if (value >= 0 && value <= INT_MAX && value == static_cast<int>(value))
        return static_cast<int>(value);
    return {};
}

// The caller reads complete CRLF-delimited lines. A blank line ends the
// header. EOF, duplicate lengths and partially parsed numbers fail closed.
template<class ReadLine>
std::optional<size_t> contentLength(ReadLine readLine)
{
    std::optional<size_t> length;
    std::string line;
    while (readLine(line))
    {
        if (line.empty())
            return length;
        auto colon = line.find(':');
        if (colon == line.npos || !colon)
            return {};
        for (size_t i = 0; i < colon; ++i)
            line[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(line[i])));
        if (line.compare(0, colon, "content-length") != 0)
            continue;
        const auto first = line.find_first_not_of(" \t", colon + 1);
        if (length || first == line.npos)
            return {};
        size_t bytes;
        const char* end = line.data() + line.find_last_not_of(" \t") + 1;
        const auto parsed = std::from_chars(line.data() + first, end, bytes);
        if (parsed.ec != std::errc{} || parsed.ptr != end || !bytes || bytes > maxMessageBytes)
            return {};
        length = bytes;
    }
    return {};
}
}
