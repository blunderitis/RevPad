#pragma once

#include "EditorHistory.h"
#include <istream>
#include <optional>

struct CUndoData
{
    static constexpr int maxActions = 8192;
    std::string content;
    int m_savePoint = -1;
    int m_currentAction = 0;
    int m_tentative = -1;
    std::vector<EditorHistory::Action> m_actions;
};

class CPosData
{
public:
    Scintilla::Line m_nFirstVisibleLine = 0;
    Scintilla::Line m_nWrapLineOffset = 0;
    Scintilla::Position m_nStartPos = 0;
    Scintilla::Position m_nEndPos = 0;
    Scintilla::Position m_xOffset = 0;
    Scintilla::SelectionMode m_nSelMode = Scintilla::SelectionMode::Stream;
    Scintilla::Position m_nScrollWidth = 1;
    std::vector<Scintilla::Line> m_lineStateVector;
    Scintilla::Line m_lastStyleLine = 0;
    CUndoData m_undoData;
};

// Read each '*' terminated field as it arrives. A peer can supply a bogus count.
template<class Decode>
std::optional<CPosData> readTabState(std::wistream& input, Decode decode)
{
    input >> std::noskipws;
    auto field = [&](auto& value) { return (input >> value) && input.get() == L'*'; };
    CPosData pos;
    int mode, folds, actions;
    if (!field(pos.m_nFirstVisibleLine) || !field(pos.m_nWrapLineOffset) ||
        !field(pos.m_nStartPos) || !field(pos.m_nEndPos) || !field(pos.m_xOffset) ||
        !field(mode) || mode < 0 || mode > static_cast<int>(Scintilla::SelectionMode::Thin) ||
        !field(pos.m_nScrollWidth) || !field(pos.m_lastStyleLine) || !field(folds) || folds < 0)
        return {};
    if (pos.m_nFirstVisibleLine < 0 || pos.m_nWrapLineOffset < 0 || pos.m_nStartPos < 0 ||
        pos.m_nEndPos < 0 || pos.m_xOffset < 0 || pos.m_nScrollWidth < 0 || pos.m_lastStyleLine < 0)
        return {};
    pos.m_nSelMode = static_cast<Scintilla::SelectionMode>(mode);
    for (int i = 0; i < folds; ++i)
    {
        Scintilla::Line line;
        if (!field(line) || line < 0)
            return {};
        pos.m_lineStateVector.push_back(line);
    }
    auto& undo = pos.m_undoData;
    if (!field(actions) || actions < 0)
        return {};
    if (actions && (!field(undo.m_currentAction) || !field(undo.m_savePoint) || !field(undo.m_tentative) ||
                    !EditorHistory::ValidIndices(actions, undo.m_currentAction, undo.m_savePoint, undo.m_tentative)))
        return {};
    for (int i = 0; i < actions; ++i)
    {
        EditorHistory::Action action;
        std::wstring encoded;
        if (!field(action.type) || !EditorHistory::IsTextAction(action.type) ||
            !field(action.position) || action.position < 0 ||
            !std::getline(input, encoded, L'*') || input.eof() || !decode(encoded, action.text))
            return {};
        undo.m_actions.push_back(std::move(action));
    }
    if (input.peek() != std::char_traits<wchar_t>::eof() || input.bad())
        return {};
    return pos;
}
