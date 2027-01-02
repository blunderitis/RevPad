#pragma once

#include <string>
#include <vector>
#include <utility>
#include "../ext/scintilla/include/ScintillaTypes.h"
#include "../ext/scintilla/include/ScintillaCall.h"

struct SaveEdits
{
    std::vector<std::pair<size_t,size_t>> spaces;
    std::string newline;
    void apply(Scintilla::ScintillaCall& editor) const;
};

inline SaveEdits prepareSaveText(std::string& text, bool trim, bool finalNewline, Scintilla::EndOfLine eol, Scintilla::ScintillaCall& editor)
{
    SaveEdits edits;
    if (trim)
    {
        size_t output = 0;
        size_t start = 0;
        const auto lines = editor.LineCount();
        for (Scintilla::Line row = 0; row < lines; ++row)
        {
            auto end = static_cast<size_t>(editor.LineEndPosition(row));
            auto trimmed = end;
            while (trimmed > start && (text[trimmed - 1] == ' ' || text[trimmed - 1] == '\t')) --trimmed;
            if (trimmed < end)
                edits.spaces.emplace_back(trimmed, end - trimmed);
            auto count = trimmed - start;
            if (output != start && count)
                std::char_traits<char>::move(text.data() + output, text.data() + start, count);
            output += count;
            size_t next = row + 1 == lines ? text.size() : static_cast<size_t>(editor.PositionFromLine(row + 1));
            while (end < next) text[output++] = text[end++];
            start = end;
        }
        text.resize(output);
    }
    bool unicode = editor.LineEndTypesActive() == Scintilla::LineEndType::Unicode;
    bool terminated = text.ends_with('\r') || text.ends_with('\n') ||
                      (unicode && (text.ends_with("\xc2\x85") || text.ends_with("\xe2\x80\xa8") || text.ends_with("\xe2\x80\xa9")));
    if (finalNewline && !text.empty() && !terminated)
    {
        edits.newline = eol == Scintilla::EndOfLine::CrLf ? "\r\n" : eol == Scintilla::EndOfLine::Cr ? "\r" : "\n";
        text += edits.newline;
    }
    return edits;
}

inline void SaveEdits::apply(Scintilla::ScintillaCall& editor) const
{
    if (spaces.empty() && newline.empty())
        return;
    editor.BeginUndoAction();
    for (auto it = spaces.rbegin(); it != spaces.rend(); ++it)
        editor.DeleteRange(it->first, it->second);
    if (!newline.empty())
        editor.AppendText(newline.size(), newline.data());
    editor.EndUndoAction();
}
