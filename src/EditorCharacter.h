#pragma once

#include <string>
#include "../ext/scintilla/include/ScintillaTypes.h"
#include "../ext/scintilla/include/ScintillaCall.h"

// Script positions are byte offsets, including offsets inside UTF-8 characters.
inline std::string editorCharacterAt(Scintilla::ScintillaCall& editor, Scintilla::Position offset)
{
    if (offset < 0 || offset >= editor.Length()) return {};
    const auto start = editor.PositionBefore(offset + 1);
    return editor.StringOfRange({start, editor.PositionAfter(start)});
}
