#pragma once

namespace Scintilla { class ScintillaCall; }

enum class WhitespaceEdit { Trim, TabsToSpaces, SpacesToTabs };
bool editWhitespace(Scintilla::ScintillaCall& editor, WhitespaceEdit command);
