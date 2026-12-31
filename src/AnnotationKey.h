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

// Parses a key from a style file: "ann", three ASCII digits, then "regex" or "text".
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

    if (!startsWith(key, L"ann"))
        return {};
    int number = 0;
    for (int i = 3; i < 6; ++i)
    {
        // This also stops at the end of a key that is too short.
        if (key[i] < L'0' || key[i] > L'9')
            return {};
        number = number * 10 + (key[i] - L'0');
    }
    if (equals(key + 6, L"regex"))
        return AnnotationKey{number, AnnotationPart::Regex};
    if (equals(key + 6, L"text"))
        return AnnotationKey{number, AnnotationPart::Text};
    return {};
}
