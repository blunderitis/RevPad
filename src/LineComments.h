// Comment and Uncomment derived from BowPad, copyright 2013-2016, 2019, 2021-2022 Stefan Kueng.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "EditorHistory.h"
#include <vector>
#include <algorithm>
#include "../ext/scintilla/include/ScintillaStructures.h"

inline void toggleLineComments(Scintilla::ScintillaCall& sci, const std::string& prefix,
                               const std::string& suffix, bool atStart, bool spaceAfter)
{
    if (prefix.empty())
        return;
    const auto start = sci.SelectionStart();
    const bool backwards = sci.CurrentPos() == start;
    const auto end = sci.SelectionEnd();
    const auto first = sci.LineFromPosition(start);
    auto last = sci.LineFromPosition(end);
    if (end > start && end == sci.PositionFromLine(last))
        --last;

    const auto matches = [&](Scintilla::Position pos, const std::string& marker) {
        for (char c : marker)
            if (static_cast<char>(sci.CharAt(pos++)) != c)
                return false;
        return true;
    };
    struct LineEdit { Scintilla::Position start, end; };
    std::vector<LineEdit> lines;
    bool remove = true;
    const auto prefixLength = static_cast<Scintilla::Position>(prefix.size());
    const auto suffixLength = static_cast<Scintilla::Position>(suffix.size());
    for (auto line = first; line <= last; ++line)
    {
        const auto indent = sci.LineIndentPosition(line);
        const auto lineEnd = sci.LineEndPosition(line);
        if (indent == lineEnd && first != last)
            continue;
        const auto pos = atStart ? sci.PositionFromLine(line) : indent;
        lines.push_back({pos, lineEnd});
        remove = remove && lineEnd - pos >= prefixLength + suffixLength &&
                 matches(pos, prefix) && matches(lineEnd - suffixLength, suffix);
    }
    const std::string opening = spaceAfter ? prefix + " " : prefix;
    sci.BeginUndoAction();
    for (auto it = lines.rbegin(); it != lines.rend(); ++it)
    {
        if (remove)
        {
            if (suffixLength)
                sci.DeleteRange(it->end - suffixLength, suffixLength);
            auto length = prefixLength;
            if (spaceAfter && it->start + length < it->end && sci.CharAt(it->start + length) == ' ')
                ++length;
            sci.DeleteRange(it->start, length);
        }
        else
        {
            if (suffixLength)
                sci.InsertText(it->end, suffix.c_str());
            sci.InsertText(it->start, opening.c_str());
        }
    }
    if (start != end)
    {
        const auto from = sci.PositionFromLine(first);
        const auto to = last + 1 < sci.LineCount() ? sci.PositionFromLine(last + 1) : sci.Length();
        sci.SetSel(backwards ? to : from, backwards ? from : to);
    }
    sci.EndUndoAction();
}

inline void commentSelection(Scintilla::ScintillaCall& editor, const std::string& commentLine,
                             const std::string& commentStreamStart, const std::string& commentStreamEnd, bool commentLineAtStart)
{
    using Scintilla::Position;
    const bool empty = editor.SelectionEmpty();
    const auto caret = editor.CurrentPos();
    auto start = editor.SelectionStart(), end = editor.SelectionEnd();
    auto first = editor.LineFromPosition(start), last = editor.LineFromPosition(end);
    if (!empty && end == editor.PositionFromLine(last))
        end = editor.LineEndPosition(--last);
    bool partial = !empty && (start != editor.PositionFromLine(first) || end != editor.LineEndPosition(last));
    if (partial || commentLine.empty())
    {
        if (commentStreamStart.empty() || commentStreamEnd.empty()) return;
        if (empty)
        {
            start = editor.LineIndentPosition(first);
            end = editor.LineEndPosition(first);
        }
        editor.BeginUndoAction();
        editor.InsertText(end, commentStreamEnd.c_str());
        editor.InsertText(start, commentStreamStart.c_str());
        editor.EndUndoAction();
        auto shift = static_cast<Position>(commentStreamStart.size());
        editor.SetSel((empty ? caret : start) + shift, (empty ? caret : end) + shift);
        return;
    }
    auto indent = editor.LineIndentation(first);
    for (auto line = first + 1; line <= last; ++line)
        indent = (std::min)(editor.LineIndentation(line), indent);
    editor.BeginUndoAction();
    for (auto line = first; line <= last; ++line)
    {
        auto pos = editor.FindColumn(line, commentLineAtStart ? 0 : indent);
        editor.InsertText(pos, commentLine.c_str());
    }
    editor.EndUndoAction();
    auto inserted = (last - first + 1) * static_cast<Position>(commentLine.size());
    editor.SetSel(empty ? caret + inserted : start, empty ? caret + inserted : end + inserted);
}

inline void uncommentSelection(Scintilla::ScintillaCall& editor, const std::string& lineMarker,
                               const std::string& opening, const std::string& closing)
{
    using Scintilla::Position;
    auto start = editor.SelectionStart(), end = editor.SelectionEnd();
    const auto first = editor.LineFromPosition(start);
    auto last = editor.LineFromPosition(end);
    const bool empty = start == end;
    const Position openLength = opening.size(), closeLength = closing.size(), lineLength = lineMarker.size();
    auto find = [&](Position from, Position to, const std::string& marker) {
        Scintilla::TextToFindFull search{{from, to}, marker.c_str(), {}};
        return editor.FindTextFull(Scintilla::FindOption::None, &search);
    };
    auto removePair = [&](Position open, Position close) {
        editor.BeginUndoAction();
        editor.DeleteRange(close, closeLength);
        editor.DeleteRange(open, openLength);
        editor.EndUndoAction();
    };
    bool paired = openLength && closeLength;
    if (!empty && paired && start >= openLength && end + closeLength <= editor.Length() &&
        find(start - openLength, start, opening) == start - openLength && find(end, end + closeLength, closing) == end)
    {
        removePair(start - openLength, end);
        editor.SetSel(start - openLength, end - openLength);
        return;
    }
    if (!empty && start != editor.PositionFromLine(first)) return;
    if (!empty && end == editor.PositionFromLine(last)) --last;
    Position removed = 0;
    editor.BeginUndoAction();
    for (auto line = first; lineLength && line <= last; ++line)
    {
        auto indent = editor.LineIndentPosition(line);
        if (indent + lineLength <= editor.LineEndPosition(line) && find(indent, indent + lineLength, lineMarker) == indent)
        {
            editor.DeleteRange(indent, lineLength);
            removed += lineLength;
            if (empty) start -= std::clamp<Position>(start - indent, 0, lineLength);
        }
    }
    editor.EndUndoAction();
    if (removed)
        editor.SetSel(start, empty ? start : end - removed);
    else if (empty && paired)
    {
        auto open = find(start, 0, opening);
        if (open < 0 || find(start, 0, closing) > open) return;
        auto close = find(start, editor.Length(), closing);
        if (close < 0) return;
        removePair(open, close);
        editor.GotoPos(start - openLength);
    }
}
