#pragma once
#include "Session.h"
#include "../EditorHistory.h"

namespace Review
{
inline bool revert(Scintilla::ScintillaCall& editor, const GitOverlay& overlay, int line)
{
    if (editor.ReadOnly() || !overlay.baseline || !fitsGitOverlay(editor.Length(), editor.LineCount())) return false;
    auto* hunk = overlay.at(line);
    if (!hunk || hunk->start < 0) return false;
    // The overlay is asynchronous. Refuse stale positions even when the
    // user types between opening the context menu and selecting Revert.
    auto current = editor.StringOfRange({0, editor.Length()});
    const auto fresh = CompareGitText(overlay.baseline, current, false);
    auto* confirmed = fresh.at(line);
    if (!confirmed || *confirmed != *hunk) return false;
    std::string text;
    auto mode = editor.EOLMode();
    for (char c : hunk->original)
    {
        if (c == '\n' && mode != Scintilla::EndOfLine::Lf) text += '\r';
        if (c != '\n' || mode != Scintilla::EndOfLine::Cr) text += c;
    }
    const auto start = hunk->start;
    editor.BeginUndoAction();
    editor.SetTargetRange(start, hunk->end);
    editor.ReplaceTarget(text);
    editor.EndUndoAction();
    editor.GotoPos(start);
    return true;
}

inline constexpr int noteMarker = 18;
inline constexpr auto notePrefix = "   \xe2\x97\x86 ";

inline void saveNotePositions(Scintilla::ScintillaCall& editor, const Session& session, const fs::path& file)
{
    if (!session.contains(file)) return;
    std::map<int, std::string> positions;
    for (auto line = editor.MarkerNext(0, 1 << noteMarker); line >= 0; line = editor.MarkerNext(line + 1, 1 << noteMarker))
    {
        auto body = editor.EOLAnnotationGetText(line);
        if (body.starts_with(notePrefix))
            positions.emplace(static_cast<int>(line + 1), body.substr(std::string_view(notePrefix).size()));
    }
    if (!positions.empty()) session.moveNotes(file.lexically_relative(session.root), positions);
}

inline void paintNotes(Scintilla::ScintillaCall& editor, const Session& session, const fs::path& file)
{
    editor.MarkerDefine(noteMarker, Scintilla::MarkerSymbol::Empty);
    for (auto line = editor.MarkerNext(0, 1 << noteMarker); line >= 0; line = editor.MarkerNext(line + 1, 1 << noteMarker))
        if (editor.EOLAnnotationGetText(line).starts_with(notePrefix))
            editor.EOLAnnotationSetText(line, nullptr);
    editor.MarkerDeleteAll(noteMarker);
    if (!session.contains(file)) return;
    auto relative = file.lexically_relative(session.root);
    for (const auto& [key, body] : session.notes())
    {
        if (key.first != relative || key.second > editor.LineCount()) continue;
        editor.EOLAnnotationSetVisible(Scintilla::EOLAnnotationVisible::Boxed);
        editor.MarkerAdd(key.second - 1, noteMarker);
        editor.EOLAnnotationSetText(key.second - 1, (notePrefix + body).c_str());
        editor.EOLAnnotationSetStyle(key.second - 1, static_cast<int>(Scintilla::StylesCommon::FoldDisplayText));
    }
}
}
