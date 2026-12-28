// Fuzzes RevPad's own lexers through Scintilla's document, the way the editor runs them.
// Input: a byte that picks the lexer, a byte that picks the line to restart from, then the text.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ScintillaTypes.h"
#include "ILoader.h"
#include "ILexer.h"
#include "Debugging.h"
#include "CharacterCategoryMap.h"
#include "Position.h"
#include "SplitVector.h"
#include "Partitioning.h"
#include "RunStyles.h"
#include "CellBuffer.h"
#include "CharClassify.h"
#include "Decoration.h"
#include "CaseFolder.h"
#include "Document.h"
#include "LexerModule.h"

extern Lexilla::LexerModule lmAhk, lmLog, lmSimple, lmSnippets;

namespace
{
using Settings = std::initializer_list<std::pair<const char*, const char*>>;

Scintilla::ILexer5* create(unsigned choice)
{
    Scintilla::ILexer5* lexer = nullptr;
    const auto          set   = [&](Settings settings) {
        for (const auto& [key, value] : settings)
            lexer->PropertySet(key, value);
    };
    switch (choice % 4)
    {
        case 0:
            lexer = lmAhk.Create();
            set({{"fold", "1"}});
            for (int list = 0; list < 8; ++list)
                lexer->WordListSet(list, "if else msgbox include a_index f1 enter");
            break;
        case 1:
            lexer = lmLog.Create();
            // From Properties.ini.
            set({{"debugstrings", "debug dbg {d}"},
                 {"infostrings", "inf info information {i}"},
                 {"warnstrings", "warn warning {w}"},
                 {"errorstrings", "err error {e} crit critical {c} failed failure"}});
            break;
        case 2:
            // Users configure this lexer for their own languages, so turn everything on.
            lexer = lmSimple.Create();
            set({{"fold", "1"}, {"foldComments", "1"}, {"foldAtWS1", "1"}, {"foldAtWS2", "1"},
                 {"stylenumbers", "1"}, {"stringchars", "\"'"}, {"operators", "+ - * / == ( )"},
                 {"linecomment", "// #"}, {"inlineCommentStart", "/*"}, {"inlineCommentEnd", "*/"},
                 {"markedWords1", "$"}, {"markedWords2", "@@"}, {"ws2CaseSensitive", "1"}});
            lexer->WordListSet(0, "begin if");
            lexer->WordListSet(1, "End @word");
            break;
        default:
            lexer = lmSnippets.Create();
            break;
    }
    return lexer;
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    using namespace Scintilla::Internal;
    if (size < 2)
        return 0;
    const std::string_view text(reinterpret_cast<const char*>(data + 2), size - 2);

    Document document(Scintilla::DocumentOption::Default);
    document.SetDBCSCodePage(65001);
    document.InsertString(0, text);
    document.SetLexInterface(std::make_unique<LexInterface>(&document));
    auto* lexing = document.GetLexInterface();
    lexing->SetInstance(create(data[0]));
    lexing->Colourise(0, -1);
    // An edit restyles from the start of a line, using the style before it.
    lexing->Colourise(document.LineStart(data[1] % document.LinesTotal()), -1);
    return 0;
}
