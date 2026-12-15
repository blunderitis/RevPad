// Part of RevPad, derived from BowPad.
//
// Copyright (C) 2013-2018, 2020-2023 - Stefan Kueng
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// See <http://www.gnu.org/licenses/> for a copy of the full license text
//

#pragma once

#include "EditorHistory.h"
#include "../ext/scintilla/include/ScintillaStructures.h"
#include <algorithm>
#include <string>
#include <vector>

namespace FunctionSignature
{
inline void Trim(std::string& value)
{
    value.erase(value.find_last_not_of(" \t\n\r") + 1);
    value.erase(0, value.find_first_not_of(" \t\n\r"));
}

// Turns "Hello/* there */world" into "Helloworld"
inline void StripComments(std::string& f)
{
    constexpr std::string_view open = "/*", close = "*/";
    for (size_t pos = 0; (pos = f.find(open, pos)) != f.npos;)
    {
        const auto end = f.find(close, pos + open.size());
        if (end == f.npos)
            break;
        f.erase(pos, end + close.size() - pos);
    }
}

inline void Normalize(std::string& f, const std::vector<std::string>& functionRegexTrim)
{
    // Remove certain chars and replace adjacent whitespace inside the string.
    // Remember to patch up the size to reflect what we remove.
    StripComments(f);
    std::erase_if(f, [](auto c) {
        return c == '\r' || c == '{';
    });
    std::replace_if(
        f.begin(), f.end(), [](auto c) {
            return c == '\n' || c == '\t';
        },
        ' ');
    auto newEnd = std::unique(f.begin(), f.end(), [](auto lhs, auto rhs) -> bool {
        return (lhs == ' ' && rhs == ' ');
    });
    f.erase(newEnd, f.end());
    for (const auto& token : functionRegexTrim)
        if (!token.empty())
            for (size_t pos = 0; (pos = f.find(token, pos)) != f.npos;) f.erase(pos, token.size());
    Trim(f);
}

// Properties and some languages have names without an argument list.
inline bool ParseSignature(const std::string& sig, std::string& name, std::string& label)
{
    const auto paren = sig.find('(');
    const auto prefix = std::string_view(sig).substr(0, paren);
    const auto end = prefix.find_last_not_of(" \t");
    if (end == prefix.npos)
        return false;
    const auto separator = prefix.find_last_of("\t :,.", end);
    auto start = separator == prefix.npos ? 0 : separator + 1;
    while (start <= end && (sig[start] == '*' || sig[start] == '&' || sig[start] == '^'))
        ++start;
    if (start > end)
        return false;
    name.assign(sig, start, end - start + 1);
    label.assign(sig, start);
    return true;
}

template<class Visit>
Scintilla::Status ForEach(Scintilla::ScintillaCall& editor, const std::string& pattern,
                          const std::vector<std::string>& trim, Visit visit)
{
    Scintilla::TextToFindFull search{{0, editor.Length()}, pattern.c_str(), {}};
    const auto flags = Scintilla::FindOption::RegExp | Scintilla::FindOption::Cxx11RegEx;
    while (search.chrg.cpMin <= search.chrg.cpMax)
    {
        if (editor.FindTextFull(flags, &search) < 0)
            return editor.statusLastCall;
        auto start = search.chrgText.cpMin;
        const auto end = search.chrgText.cpMax;
        while (start < end && std::string_view("\r\n;} \t").find(editor.CharAt(start)) != std::string_view::npos)
            ++start;
        auto signature = editor.StringOfRange({start, end});
        Normalize(signature, trim);
        std::string name, label;
        if (ParseSignature(signature, name, label))
            visit(start, std::move(name), std::move(label));

        if (end >= search.chrg.cpMax)
            break;
        search.chrg.cpMin = end == search.chrgText.cpMin ? editor.PositionAfter(end) : end;
    }
    return Scintilla::Status::Ok;
}
}
