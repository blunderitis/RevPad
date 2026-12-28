#pragma once

#include <charconv>
#include <string>
#include <string_view>

// Expand each escape once. A capture is already literal document text.
template<class Capture>
inline std::string expandReplacementEscapes(std::string_view value, Capture capture)
{
    std::string result;
    for (size_t i = 0; i < value.size(); ++i)
    {
        if (value[i] != '\\' || i + 1 == value.size())
        {
            result += value[i];
            continue;
        }
        char code = value[++i];
        switch (code)
        {
        case 'n': result += '\n'; break;
        case 'r': result += '\r'; break;
        case 't': result += '\t'; break;
        case 'a': result += '\a'; break;
        case 'f': result += '\f'; break;
        case 'v': result += '\v'; break;
        case '0': result += '\0'; break;
        case '\\': result += '\\'; break;
        default:
            if (code >= '1' && code <= '9')
            {
                result += capture(code);
                break;
            }
            int base = code == 'b' ? 2 : code == 'o' ? 8 : code == 'd' ? 10 : 16;
            size_t digits = code == 'b' ? 8 : code == 'o' || code == 'd' ? 3 : code == 'x' ? 2 : code == 'u' ? 4 : 0;
            if (digits && value.size() - i - 1 >= digits)
            {
                auto* first = value.data() + i + 1;
                unsigned byte = 0;
                auto parsed = std::from_chars(first, first + digits, byte, base);
                if (parsed.ec == std::errc{} && parsed.ptr == first + digits)
                {
                    // Numeric escapes denote Unicode scalars, never isolated UTF-8 bytes.
                    if (code == 'u' && byte >= 0xd800 && byte <= 0xdbff &&
                        value.size() - i >= 11 && value.substr(i + 5, 2) == "\\u")
                    {
                        unsigned low = 0;
                        auto second = std::from_chars(first + 6, first + 10, low, 16);
                        if (second.ptr == first + 10 && low >= 0xdc00 && low <= 0xdfff)
                        {
                            byte = 0x10000 + ((byte - 0xd800) << 10) + low - 0xdc00;
                            digits += 6;
                        }
                    }
                    if (byte >= 0xd800 && byte <= 0xdfff)
                        result += value.substr(i - 1, digits + 2);
                    else if (byte < 0x80)
                        result += static_cast<char>(byte);
                    else
                    {
                        if (byte >= 0x10000)
                            result += static_cast<char>(0xf0 | (byte >> 18));
                        if (byte >= 0x800)
                            result += static_cast<char>((byte < 0x10000 ? 0xe0 : 0x80) | ((byte >> 12) & 63));
                        result += static_cast<char>((byte < 0x800 ? 0xc0 : 0x80) | ((byte >> 6) & 63));
                        result += static_cast<char>(0x80 | (byte & 63));
                    }
                    i += digits;
                    break;
                }
            }
            result += '\\';
            result += code;
        }
    }
    return result;
}

inline std::string expandReplacementEscapes(std::string_view value)
{
    return expandReplacementEscapes(value, [](char n) { return std::string("\\") + n; });
}
