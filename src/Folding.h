#pragma once

#include "EditorHistory.h"
#include <optional>
#include <vector>

namespace Folding
{
inline void ensureStyled(Scintilla::ScintillaCall& editor)
{
    if (editor.EndStyled() < editor.Length())
        editor.Colourise(0, -1);
}

template<class Label>
void toggle(Scintilla::ScintillaCall& editor, Scintilla::Line line, const Label& label)
{
    const auto last = editor.LastChild(line, static_cast<Scintilla::FoldLevel>(-1));
    editor.ToggleFoldShowText(line, label(last - line + 1).c_str());
}

// Depth is zero-based. Lexers can skip numeric levels, so count actual ancestors.
template<class Label>
void toggleLevel(Scintilla::ScintillaCall& editor, std::optional<size_t> depth, const Label& label)
{
    ensureStyled(editor);
    std::vector<int> ancestors;
    std::optional<bool> collapse;
    const auto lines = editor.LineCount();
    for (Scintilla::Line line = 0; line < lines; ++line)
    {
        const auto info = editor.FoldLevel(line);
        if (!Scintilla::LevelIsHeader(info))
            continue;
        const int level = Scintilla::LevelNumber(info);
        while (!ancestors.empty() && ancestors.back() >= level)
            ancestors.pop_back();
        if (!depth || ancestors.size() == *depth)
        {
            const bool expanded = editor.FoldExpanded(line);
            if (!collapse.has_value())
                collapse = expanded;
            if (expanded == *collapse)
                toggle(editor, line, label);
        }
        ancestors.push_back(level);
    }
}

template<class Label>
void click(Scintilla::ScintillaCall& editor, Scintilla::Line line, bool ctrl, bool shift, const Label& label)
{
    if (ctrl && shift)
        return toggleLevel(editor, std::nullopt, label);

    ensureStyled(editor);
    const auto level = editor.FoldLevel(line);
    if (!Scintilla::LevelIsHeader(level))
        return;
    if (shift)
        editor.ExpandChildren(line, level);
    else if (ctrl)
    {
        const auto last = editor.LastChild(line, static_cast<Scintilla::FoldLevel>(-1));
        for (; line <= last; ++line)
            if (Scintilla::LevelIsHeader(editor.FoldLevel(line)) && editor.FoldExpanded(line))
                toggle(editor, line, label);
    }
    else
        toggle(editor, line, label);
}
}
