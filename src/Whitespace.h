#pragma once

namespace Scintilla { class ScintillaCall; }

enum class WhitespaceEdit { Trim, TrimDocument, TabsToSpaces, SpacesToTabs };
bool editWhitespace(Scintilla::ScintillaCall& editor, WhitespaceEdit command);
