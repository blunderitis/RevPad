#pragma once

#include <array>
#include <charconv>
#include <optional>
#include <string>
#include <string_view>

namespace Updates
{
using Version = std::array<int, 4>;
struct Package
{
    Version version{};
    std::string url;
    std::string filename;
};

inline std::optional<Package> parse(std::string_view input, size_t architecture)
{
    // version.txt contains the version and URL/name pairs for x64, x86 and ARM64.
    if (architecture >= 3 || input.size() > 8192) return {};
    auto line = [&] {
        const auto end = input.find('\n');
        auto value = input.substr(0, end);
        input.remove_prefix(end == input.npos ? input.size() : end + 1);
        if (value.ends_with('\r')) value.remove_suffix(1);
        return value;
    };
    if (input.empty()) return {};
    Package package;
    auto version = line();
    for (size_t i = 0; i < package.version.size(); ++i)
    {
        const auto end = version.find('.');
        if ((end == version.npos) != (i == 3)) return {};
        const auto part = version.substr(0, end);
        auto& number = package.version[i];
        const auto result = std::from_chars(part.data(), part.data() + part.size(), number);
        if (result.ec != std::errc{} || result.ptr != part.data() + part.size() || number < 0) return {};
        if (end != version.npos) version.remove_prefix(end + 1);
    }
    for (size_t i = 0; i < architecture; ++i)
    {
        line();
        line();
    }
    package.url = line();
    package.filename = line();
    constexpr const char* platforms[] = {"x64", "x86", "arm64"};
    const auto release = std::to_string(package.version[0]) + "." + std::to_string(package.version[1]);
    if (package.filename != "RevPad-" + release + "-" + platforms[architecture] + ".msi" ||
        package.url != "https://github.com/blunderitis/RevPad/releases/download/v" + release + "/" + package.filename)
        return {};
    return package;
}
}
