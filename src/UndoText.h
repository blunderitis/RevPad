#pragma once

#include <string>
#include <string_view>
#include <utility>

// Undo text in saved sessions and tab transfers: UTF-8 bytes as hexadecimal digits.
namespace UndoText
{
// RevPad 2.4 and earlier stored base64 that garbled non-ASCII text. The prefix, which
// base64 never contains, keeps those records from being restored as wrong characters.
constexpr std::wstring_view prefix = L"x:";
constexpr std::wstring_view digits = L"0123456789abcdef";

inline std::wstring encode(std::string_view text)
{
    std::wstring encoded(prefix);
    encoded.reserve(prefix.size() + text.size() * 2);
    for (const char ch : text)
    {
        const auto byte = static_cast<unsigned char>(ch);
        encoded += digits[byte >> 4];
        encoded += digits[byte & 15];
    }
    return encoded;
}

inline bool decode(std::wstring_view encoded, std::string& text)
{
    if (!encoded.starts_with(prefix))
        return false;
    encoded.remove_prefix(prefix.size());
    if (encoded.empty() || encoded.size() % 2)
        return false;
    std::string bytes;
    bytes.reserve(encoded.size() / 2);
    for (size_t i = 0; i < encoded.size(); i += 2)
    {
        const auto high = digits.find(encoded[i]);
        const auto low  = digits.find(encoded[i + 1]);
        if (high == digits.npos || low == digits.npos)
            return false;
        bytes += static_cast<char>(high << 4 | low);
    }
    text = std::move(bytes);
    return true;
}
} // namespace UndoText
