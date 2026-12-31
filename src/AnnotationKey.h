#pragma once

#include <cwchar>
#include <cwctype>
#include <optional>

enum class AnnotationPart
{
    Regex,
    Text
};

struct AnnotationKey
{
    int            number;
    AnnotationPart part;
};

// Parses a key from a style file: "ann", a three-digit number, then "regex" or "text".
inline std::optional<AnnotationKey> parseAnnotationKey(const wchar_t* key)
{
    const auto startsWith = [](const wchar_t* text, const wchar_t* prefix) {
        for (; *prefix; ++text, ++prefix)
        {
            if (std::towlower(*text) != static_cast<std::wint_t>(*prefix))
                return false;
        }
        return true;
    };
    const auto equals = [&](const wchar_t* text, const wchar_t* expected) {
        return startsWith(text, expected) && !text[std::wcslen(expected)];
    };

    // Shorter keys end before the position checked below.
    if (std::wcslen(key) < 6 || !startsWith(key, L"ann"))
        return {};
    const auto number = static_cast<int>(std::wcstol(key + 3, nullptr, 10));
    if (equals(key + 6, L"regex"))
        return AnnotationKey{number, AnnotationPart::Regex};
    if (equals(key + 6, L"text"))
        return AnnotationKey{number, AnnotationPart::Text};
    return {};
}
