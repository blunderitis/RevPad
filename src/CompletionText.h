#pragma once

#include <cctype>
#include <cwctype>
#include <string>

namespace CompletionText
{
inline bool isWordChar(char ch)
{
    return ch == '_' || std::isalnum(static_cast<unsigned char>(ch));
}

inline bool isAllowedBeforeDriveLetter(wchar_t c)
{
    return c == '\'' || c == '/' || c == '"' || c == '(' || c == '{' || c == '[' ||
           c == L'\u3000' || std::iswspace(c);
}

inline bool isDriveLetter(wchar_t c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

inline bool getRawPath(const std::wstring& input, std::wstring& rawPathOut)
{
    // Try to find a path in the given input.
    // Algorithm: look for a colon. The colon must be preceded by an alphabetic character.
    // The alphabetic character must, in turn, be preceded by nothing, or by whitespace, or by
    // a quotation mark.
    size_t lastOccurrence = input.rfind(':');
    if (lastOccurrence == std::string::npos) // No match.
        return false;
    else if (lastOccurrence == 0)
        return false;
    else if (lastOccurrence + 1 == input.size() || (input[lastOccurrence + 1] != L'\\' && input[lastOccurrence + 1] != L'/'))
        return false;
    else if (!isDriveLetter(input[lastOccurrence - 1]))
        return false;
    else if (lastOccurrence >= 2 && !isAllowedBeforeDriveLetter(input[lastOccurrence - 2]))
        return false;

    rawPathOut = input.substr(lastOccurrence - 1);
    return true;
}
}
