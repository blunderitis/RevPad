#pragma once

#include <string>

namespace Search
{
// The Windows capture and search dialogs both accept \n for a line
// break. Only transform escapes outside character classes.
template<class Char>
std::basic_string<Char> windowsPattern(const std::basic_string<Char>& input)
{
    std::basic_string<Char> result;
    bool inClass = false;
    bool cr = false;
    for (size_t i = 0; i < input.size(); ++i)
    {
        if (input[i] == '\\' && i + 1 < input.size())
        {
            if (input[++i] == 'r') cr = true;
        }
    }
    const auto append = [&](const char* text) {
        while (*text) result.push_back(static_cast<Char>(*text++));
    };
    for (size_t i = 0; i < input.size(); ++i)
    {
        const auto ch = input[i];
        if (ch == '\\' && i + 1 < input.size())
        {
            const auto next = input[++i];
            if (!cr && !inClass && next == 'n') append("(?:\\r\\n|\\n\\r|\\n)");
            else
            {
                result.push_back(ch);
                result.push_back(next);
            }
            continue;
        }
        if (ch == '[') inClass = true;
        if (ch == ']') inClass = false;
        result.push_back(ch);
    }
    return result;
}
}
