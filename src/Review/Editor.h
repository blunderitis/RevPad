#pragma once
#include "Session.h"
#include "../EditorHistory.h"
#include <regex>

namespace Review
{
// Locate a test in the actual editor. BraceMatch respects the lexer's
// distinction between code, strings and comments.
inline std::string testAtCaret(Scintilla::ScintillaCall& editor, const fs::path& file)
{
    const bool rust = file.extension() == ".rs";
    if (!rust && !file.filename().native().ends_with(fs::path("_test.go").native())) return {};
    static const std::regex rustTest(R"((?:^|\])\s*(?:pub\s+)?(?:async\s+)?fn\s+([A-Za-z_]\w*)\s*\()");
    static const std::regex attribute(R"(#\s*\[\s*(?:\w+::)*test\b)");
    static const std::regex goTest(R"(^\s*func\s+(Test(?:[A-Z_0-9]\w*)?)\s*\()");
    // Bound the regex work on generated sources and very long lines.
    constexpr auto maxDeclarationBytes = 1024;
    const auto caretLine = editor.LineFromPosition(editor.CurrentPos());
    for (auto line = caretLine; line >= 0; --line)
    {
        if (editor.LineLength(line) > maxDeclarationBytes) continue;
        const auto text = editor.GetLine(line);
        if (text.find(rust ? "fn" : "func") == text.npos) continue;
        std::smatch match;
        if (!std::regex_search(text, match, rust ? rustTest : goTest)) continue;
        const auto start = editor.PositionFromLine(line) + static_cast<Scintilla::Position>(match.position(1));
        const auto header = editor.StringOfRange({start, (std::min)(start + maxDeclarationBytes, editor.Length())});
        const auto open = header.find_first_of(";{}");
        if (open == header.npos || header[open] != '{') return {};
        const auto end = editor.BraceMatch(start + static_cast<Scintilla::Position>(open), 0);
        if (end < 0 || editor.LineFromPosition(end) < caretLine) return {};
        if (!rust)
        {
            // TestMain(m *testing.M) is the package harness, not a test.
            if (match[1] == "TestMain" && header.find(".M") < open) return {};
            return match[1].str();
        }
        if (std::regex_search(match.prefix().str() + match[0].str(), attribute)) return match[1].str();
        for (auto previous = line; previous > 0;)
        {
            if (editor.LineLength(--previous) > maxDeclarationBytes) break;
            auto tag = editor.GetLine(previous);
            auto first = tag.find_first_not_of(" \t\r\n");
            if (first == tag.npos || tag.compare(first, 2, "//") == 0) continue;
            if (tag.compare(first, 2, "#[") != 0) break;
            if (std::regex_search(tag, attribute)) return match[1].str();
        }
        return {};
    }
    return {};
}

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
    // Bare CR and LF on opposite sides of a splice represent separate
    // terminators. Preserve both lines when the editor would join them.
    const bool leftCR = start > 0 && current[start - 1] == '\r';
    const bool rightLF = static_cast<size_t>(hunk->end) < current.size() && current[hunk->end] == '\n';
    if (leftCR && (text.empty() ? rightLF : text.front() == '\n')) text.insert(text.begin(), '\n');
    if (!text.empty() && text.back() == '\r' && rightLF) text.push_back('\n');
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
