#pragma once

#include "EditorHistory.h"

namespace Search
{
inline void replaceTarget(Scintilla::ScintillaCall& editor, std::string_view replacement)
{
    if (Scintilla::FlagSet(editor.SearchFlags(), Scintilla::FindOption::RegExp))
        editor.ReplaceTargetRE(replacement);
    else
        editor.ReplaceTarget(replacement);
}

inline int replaceAll(Scintilla::ScintillaCall& editor, std::string_view query, std::string_view replacement,
                      Scintilla::Position start, Scintilla::Position limit)
{
    if (editor.ReadOnly() || query.empty())
        return 0;
    editor.SetStatus(Scintilla::Status::Ok);
    editor.BeginUndoAction();
    int count = 0;
    while (start <= limit)
    {
        editor.SetTargetRange(start, limit);
        if (editor.SearchInTarget(query) < 0)
            break;

        // Preserve the unsearched suffix even when a regex expands to a different length.
        const auto remaining = limit - editor.TargetEnd();
        const bool empty = editor.TargetStart() == editor.TargetEnd();
        replaceTarget(editor, replacement);
        ++count;
        if (empty && !remaining)
            break;
        limit = editor.TargetEnd() + remaining;
        start = empty ? editor.PositionAfter(editor.TargetEnd()) : editor.TargetEnd();
    }
    editor.EndUndoAction();
    return count;
}
}
