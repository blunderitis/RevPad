#pragma once

#include "EditorHistory.h"
#include "ReplacementEscapes.h"
#include <vector>

namespace Search
{
inline void replaceTarget(Scintilla::ScintillaCall& editor, std::string_view replacement)
{
    if (Scintilla::FlagSet(editor.SearchFlags(), Scintilla::FindOption::RegExp))
        editor.ReplaceTarget(expandReplacementEscapes(replacement, [&](char n) { return editor.Tag(n - '0'); }));
    else
        editor.ReplaceTarget(replacement);
}

// Limit the plan for regex edits. A negative count means the operation was
// refused before changing the document. Literal edits need no match storage.
inline constexpr size_t maxPlanBytes = 64 * 1024 * 1024;

inline int replaceAll(Scintilla::ScintillaCall& editor, std::string_view query, std::string_view replacement,
                      Scintilla::Position start, Scintilla::Position limit, size_t budget = maxPlanBytes)
{
    if (editor.ReadOnly() || query.empty())
        return 0;
    editor.SetStatus(Scintilla::Status::Ok);
    if (!Scintilla::FlagSet(editor.SearchFlags(), Scintilla::FindOption::RegExp))
    {
        int count = 0;
        editor.BeginUndoAction();
        while (start < limit)
        {
            editor.SetTargetRange(start, limit);
            if (editor.SearchInTarget(query) < 0 || editor.TargetEnd() <= start)
                break;
            const auto remaining = limit - editor.TargetEnd();
            editor.ReplaceTarget(replacement);
            start = editor.TargetEnd();
            limit = start + remaining;
            ++count;
        }
        editor.EndUndoAction();
        return count;
    }

    // Find against the original text so deleting a prefix cannot expose another ^ match.
    struct Match { Scintilla::Position start, end; std::string text; };
    std::vector<Match> matches;
    while (start <= limit)
    {
        editor.SetTargetRange(start, limit);
        if (editor.SearchInTarget(query) < 0)
            break;
        const auto first = editor.TargetStart();
        const auto end = editor.TargetEnd();
        if (budget < sizeof(Match)) return -1;
        budget -= sizeof(Match);
        auto text = expandReplacementEscapes(replacement, [&](char n) { return editor.Tag(n - '0'); });
        if (text.size() > budget) return -1;
        budget -= text.size();
        matches.push_back({first, end, std::move(text)});
        if (first == end && end >= limit) break;
        start = first == end ? editor.PositionAfter(end) : end;
    }
    if (editor.Status() != Scintilla::Status::Ok || matches.empty()) return 0;
    editor.BeginUndoAction();
    for (auto it = matches.rbegin(); it != matches.rend(); ++it)
    {
        editor.SetTargetRange(it->start, it->end);
        editor.ReplaceTarget(it->text);
    }
    editor.EndUndoAction();
    return static_cast<int>(matches.size());
}
}
