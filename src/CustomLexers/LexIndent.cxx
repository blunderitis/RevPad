// Scintilla source code edit control
/** @file LexIndent.cxx
 ** Lexer for no language. Used for indentation-based folding of files.
 **/
// The ext/lexilla/License.txt file describes the conditions under which this software may be distributed.

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <assert.h>

#include <string>
#include <string_view>

#include "ILexer.h"
#include "Scintilla.h"
#include "SciLexer.h"

#include "WordList.h"
#include "LexAccessor.h"
#include "Accessor.h"
#include "StyleContext.h"
#include "CharacterSet.h"
#include "LexerModule.h"

using namespace Lexilla;

static void ColouriseIndentDoc(Sci_PositionU startPos, Sci_Position length, int, WordList *[],
                            Accessor &styler) {
	// Indent language means all style bytes are 0 so just mark the end - no need to fill in.
	if (length > 0) {
		styler.StartAt(startPos + length - 1);
		styler.StartSegment(startPos + length - 1);
		styler.ColourTo(startPos + length - 1, 0);
	}
}

static void FoldIndentDoc(Sci_PositionU startPos, Sci_Position length, int /* initStyle */, WordList *[], Accessor &styler) {

    if (length <= 0) return;
    const auto limit = startPos + length;
    const auto level = [&](Sci_Position line) {
        auto indent = SC_FOLDLEVELBASE;
        const auto end = static_cast<Sci_PositionU>(styler.LineEnd(line));
        for (auto i = static_cast<Sci_PositionU>(styler.LineStart(line)); i < end && i < limit; ++i) {
            if (!isspacechar(styler[i])) return indent;
            ++indent;
        }
        return indent | SC_FOLDLEVELWHITEFLAG;
    };
    auto line = styler.GetLine(startPos);
    int current = level(line);
    while (line < styler.GetLine(styler.Length()) + 1 &&
           static_cast<Sci_PositionU>(styler.LineStart(line)) < limit) {
        const int next = level(line + 1);
        if (!(current & SC_FOLDLEVELWHITEFLAG) && (next & SC_FOLDLEVELNUMBERMASK) > current)
            current |= SC_FOLDLEVELHEADERFLAG;
        styler.SetLevel(line++, current);
        current = next;
    }

}

extern const LexerModule lmIndent(SCLEX_INDENT, ColouriseIndentDoc, "indent", FoldIndentDoc);
