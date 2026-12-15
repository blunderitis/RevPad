#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <limits>
#include <vector>
#include "../ext/scintilla/include/ScintillaTypes.h"
#include "../ext/scintilla/include/ScintillaCall.h"

namespace EditorHistory
{
enum class Command { Undo, Redo };

inline bool Available(Scintilla::ScintillaCall& editor, Command command)
{
    return command == Command::Undo ? editor.CanUndo() : editor.CanRedo();
}

inline void Execute(Scintilla::ScintillaCall& editor, Command command)
{
    if (command == Command::Undo)
        editor.Undo();
    else
        editor.Redo();
}

struct Action
{
    int type = 0;
    Scintilla::Position position = 0;
    std::string text;
};

// Scintilla exposes insertion (0) and deletion (1), optionally coalesced.
// Container actions require state held by their owner and cannot be replayed.
constexpr int coalesceFlag = 0x100;

inline bool IsTextAction(int type)
{
    return (type & ~coalesceFlag) == 0 || (type & ~coalesceFlag) == 1;
}

inline bool ValidIndices(size_t count, int current, int savePoint, int tentative, int detach = -1)
{
    auto inRange = [count](int i) { return i == -1 || (i >= 0 && static_cast<size_t>(i) <= count); };
    return count && current >= 0 && inRange(current) && inRange(savePoint) && inRange(tentative) && inRange(detach);
}

inline bool Restore(Scintilla::ScintillaCall& editor, const std::vector<Action>& actions,
                    int current, int savePoint, int tentative, int detach = -1)
{
    using Scintilla::Position;
    if (!ValidIndices(actions.size(), current, savePoint, tentative, detach))
        return false;

    // Check both undo and redo against the length at each step. A bad record
    // must not clear the live document's existing undo buffer.
    Position length = editor.Length();
    auto step = [&](const Action& action, bool reverse) {
        if (!IsTextAction(action.type) || action.position < 0 || action.position > length || action.text.empty())
            return false;
        const bool insert = (action.type & ~coalesceFlag) == 0;
        const auto room = insert != reverse ? (std::numeric_limits<Position>::max)() - length : length - action.position;
        if (action.text.size() > static_cast<size_t>(room))
            return false;
        const auto size = static_cast<Position>(action.text.size());
        length += insert != reverse ? size : -size;
        return true;
    };
    for (int i = current; i > 0; --i)
        if (!step(actions[i - 1], true))
            return false;
    for (const auto& action : actions)
        if (!step(action, false))
            return false;

    editor.EmptyUndoBuffer();
    for (const auto& action : actions)
    {
        editor.PushUndoActionType(action.type, action.position);
        editor.ChangeLastUndoActionText(action.text.size(), action.text.data());
    }
    editor.SetUndoSavePoint(savePoint);
    editor.SetUndoDetach(detach);
    editor.SetUndoTentative(tentative);
    editor.SetUndoCurrent(current);
    return true;
}
}
