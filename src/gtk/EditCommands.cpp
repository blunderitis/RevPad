#include "EditCommands.h"
#include "RevealPosition.h"
#include "../BraceNavigation.h"
#include "../Folding.h"
#include "Language.h"
#include "Preferences.h"
#include "../LineComments.h"
#include "../Whitespace.h"
#include "../LineCommands.h"
#include "../EditorHistory.h"
#include "Scintilla.h"
#include <algorithm>
#include <optional>

namespace
{
constexpr int bookmark = 4;
void toggleBlockComment(Scintilla::ScintillaCall& editor, const CommentStyle& comment)
{
    std::string_view open = comment.begin, close = comment.end;
    if (open.empty() || close.empty())
        return;
    auto start = editor.SelectionStart(), end = editor.SelectionEnd();
    bool reverse = editor.CurrentPos() == start;
    auto opening = static_cast<Scintilla::Position>(open.size());
    auto closing = static_cast<Scintilla::Position>(close.size());
    bool inside = start >= opening && end + closing <= editor.Length() &&
        editor.StringOfRange({start - opening, start}) == open && editor.StringOfRange({end, end + closing}) == close;
    bool outside = end - start >= opening + closing &&
        editor.StringOfRange({start, start + opening}) == open && editor.StringOfRange({end - closing, end}) == close;
    editor.BeginUndoAction();
    if (inside || outside)
    {
        if (outside)
        {
            start += opening;
            end -= closing;
        }
        editor.DeleteRange(end, closing);
        editor.DeleteRange(start - opening, opening);
        start -= opening;
        end -= opening;
    }
    else
    {
        editor.InsertText(end, comment.end.c_str());
        editor.InsertText(start, comment.begin.c_str());
        start += opening;
        end += opening;
    }
    editor.SetSel(reverse ? end : start, reverse ? start : end);
    editor.EndUndoAction();
}

std::string foldLabel(Scintilla::Line count)
{
    return "{ " + std::to_string(count) + " lines }";
}

void fold(Scintilla::ScintillaCall& editor, std::string_view command)
{
    using namespace Scintilla;
    if (command == "fold-all")
        return Folding::toggleLevel(editor, std::nullopt, foldLabel);
    if (command.starts_with("fold-level-") && command.back() >= '0' && command.back() <= '9')
        return Folding::toggleLevel(editor, command.back() - '0', foldLabel);

    Folding::ensureStyled(editor);
    if (command == "fold-current")
    {
        auto line = editor.LineFromPosition(editor.CurrentPos());
        if (!LevelIsHeader(editor.FoldLevel(line)))
            line = editor.FoldParent(line);
        if (line >= 0)
            Folding::toggle(editor, line, foldLabel);
        return;
    }
    if (command == "fold-expand")
    {
        editor.FoldAll(FoldAction::Expand);
        return;
    }
    if (command == "fold-collapse")
    {
        editor.FoldAll(static_cast<FoldAction>(static_cast<int>(FoldAction::Contract) |
                                               static_cast<int>(FoldAction::ContractEveryLevel)));
        return;
    }
}

void moveBookmark(Scintilla::ScintillaCall& editor, bool previous)
{
    auto line = editor.LineFromPosition(editor.CurrentPos());
    auto target = previous ? (line == 0 ? -1 : editor.MarkerPrevious(line - 1, 1 << bookmark))
                           : editor.MarkerNext(line + 1, 1 << bookmark);
    if (target < 0)
        target = previous ? editor.MarkerPrevious(editor.LineCount() - 1, 1 << bookmark) : editor.MarkerNext(0, 1 << bookmark);
    if (target >= 0)
        revealPosition(editor, editor.PositionFromLine(target));
}
}

void clickFoldingMargin(Scintilla::ScintillaCall& editor, Scintilla::Line line, int modifiers)
{
    Folding::click(editor, line, (modifiers & SCMOD_CTRL) != 0, (modifiers & SCMOD_SHIFT) != 0, foldLabel);
}

void applyFoldingMargin(Scintilla::ScintillaCall& editor)
{
    bool show = Preferences::get().flag("folding-margin", true);
    if (!show) editor.FoldAll(Scintilla::FoldAction::Expand);
    editor.SetMarginWidthN(2, show ? 12 : 0);
}

void configureEditing(Scintilla::ScintillaCall& editor)
{
    editor.SetMultiPaste(Scintilla::MultiPaste::Each);
    editor.SetMultipleSelection(true);
    editor.SetAdditionalSelectionTyping(true);
    editor.SetMarginTypeN(bookmarkMargin, Scintilla::MarginType::Symbol);
    editor.SetMarginMaskN(bookmarkMargin, 1 << bookmark);
    editor.SetMarginWidthN(bookmarkMargin, 13);
    editor.SetMarginSensitiveN(bookmarkMargin, true);
    editor.MarkerDefine(bookmark, Scintilla::MarkerSymbol::Bookmark);
    editor.MarkerSetBack(bookmark, 0x4C4CDC);
    editor.SetMarginTypeN(2, Scintilla::MarginType::Symbol);
    editor.SetMarginMaskN(2, SC_MASK_FOLDERS);
    applyFoldingMargin(editor);
    editor.SetDefaultFoldDisplayText("…");
    editor.FoldDisplayTextSetStyle(Scintilla::FoldDisplayTextStyle::Standard);
    editor.SetMarginSensitiveN(2, true);
    for (int id = SC_MARKNUM_FOLDEREND; id <= SC_MARKNUM_FOLDEROPEN; ++id)
    {
        auto symbol = Scintilla::MarkerSymbol::Empty;
        if (id == SC_MARKNUM_FOLDER || id == SC_MARKNUM_FOLDEREND)
            symbol = Scintilla::MarkerSymbol::Arrow;
        if (id == SC_MARKNUM_FOLDEROPEN || id == SC_MARKNUM_FOLDEROPENMID)
            symbol = Scintilla::MarkerSymbol::ArrowDown;
        editor.MarkerDefine(id, symbol);
        editor.MarkerSetBack(id, 0x898885);
    }
    editor.SetAutomaticFold(static_cast<Scintilla::AutomaticFold>(SC_AUTOMATICFOLD_SHOW | SC_AUTOMATICFOLD_CHANGE));
}

void indentNewLine(Scintilla::ScintillaCall& editor, int character)
{
    bool cr = editor.EOLMode() == Scintilla::EndOfLine::Cr;
    if (character != (cr ? '\r' : '\n') || editor.Selections() != 1)
        return;
    auto line = editor.LineFromPosition(editor.CurrentPos());
    if (line > 0 && editor.CurrentPos() == editor.PositionFromLine(line))
    {
        auto indent = editor.LineIndentation(line - 1);
        if (indent > 0)
        {
            editor.SetLineIndentation(line, indent);
            editor.GotoPos(editor.LineIndentPosition(line));
        }
    }
}

void editCommand(Scintilla::ScintillaCall& editor, std::string_view command, const CommentStyle& comment)
{
    using Editor = Scintilla::ScintillaCall;
    struct Simple { std::string_view name; void (Editor::*execute)(); };
    static constexpr Simple simple[] = {
        {"cut", &Editor::CutAllowLine}, {"copy", &Editor::CopyAllowLine}, {"paste", &Editor::Paste}, {"select-all", &Editor::SelectAll},
        {"duplicate", &Editor::SelectionDuplicate}, {"move-up", &Editor::MoveSelectedLinesUp},
        {"move-down", &Editor::MoveSelectedLinesDown},
        {"zoom-in", &Editor::ZoomIn}, {"zoom-out", &Editor::ZoomOut},
    };
    for (auto [name, execute] : simple)
        if (command == name)
        {
            (editor.*execute)();
            return;
        }

    if (command == "uppercase" || command == "lowercase")
    {
        if (editor.Selections() == 1 && editor.SelectionEmpty())
        {
            const auto line = editor.LineFromPosition(editor.CurrentPos());
            editor.SetSel(editor.PositionFromLine(line), editor.LineEndPosition(line));
        }
        if (command == "uppercase")
            editor.UpperCase();
        else
            editor.LowerCase();
    }
    else if (command.starts_with("fold-"))
        fold(editor, command);
    else if (command == "join-lines" || command == "split-lines")
    {
        editor.TargetFromSelection();
        if (command == "join-lines")
            editor.LinesJoin();
        else
            editor.LinesSplit(0);
    }
    else if (command == "multi-edit")
    {
        if (editor.SelectionEmpty())
        {
            auto pos = editor.CurrentPos();
            editor.SetSel(editor.WordStartPosition(pos, true), editor.WordEndPosition(pos, true));
        }
        auto start = editor.SelectionStart(), end = editor.SelectionEnd();
        if (start != end && editor.LineFromPosition(start) == editor.LineFromPosition(end))
        {
            auto flags = Scintilla::FindOption::MatchCase;
            if (start == editor.WordStartPosition(start, true) && end == editor.WordEndPosition(start, true))
                flags |= Scintilla::FindOption::WholeWord;
            const auto savedFlags = editor.SearchFlags();
            const auto targetStart = editor.TargetStart(), targetEnd = editor.TargetEnd();
            const auto startSpace = editor.TargetStartVirtualSpace(), endSpace = editor.TargetEndVirtualSpace();
            const int main = editor.MainSelection();
            editor.TargetWholeDocument();
            editor.SetSearchFlags(flags);
            editor.MultipleSelectAddEach();
            editor.SetMainSelection(main);
            editor.ScrollCaret();
            editor.SetSearchFlags(savedFlags);
            editor.SetTargetRange(targetStart, targetEnd);
            editor.SetTargetStartVirtualSpace(startSpace);
            editor.SetTargetEndVirtualSpace(endSpace);
        }
    }
    else if (command == "line-ends") LineCommands::editAtLineEnds(editor);
    else if (command == "trim") editWhitespace(editor, WhitespaceEdit::Trim);
    else if (command == "tabs-to-spaces") editWhitespace(editor, WhitespaceEdit::TabsToSpaces);
    else if (command == "spaces-to-tabs") editWhitespace(editor, WhitespaceEdit::SpacesToTabs);
    else if (command == "remove-empty") LineCommands::removeEmptyLines(editor);
    else if (command == "zoom-reset") editor.SetZoom(0);
    else if (command == "wrap") editor.SetWrapMode(editor.WrapMode() == Scintilla::Wrap::None ? Scintilla::Wrap::Word : Scintilla::Wrap::None);
    else if (command == "whitespace") editor.SetViewWS(editor.ViewWS() == Scintilla::WhiteSpace::Invisible ?
        Scintilla::WhiteSpace::VisibleAlways : Scintilla::WhiteSpace::Invisible);
    else if (command == "eol") editor.SetViewEOL(!editor.ViewEOL());
    else if (command == "comment")
        commentSelection(editor, comment.line, comment.begin, comment.end, comment.atStart);
    else if (command == "uncomment")
        uncommentSelection(editor, comment.line, comment.begin, comment.end);
    else if (command == "block-comment") toggleBlockComment(editor, comment);
    else if (command == "toggle-comment")
    {
        if (!comment.line.empty())
            toggleLineComments(editor, comment.line, "", comment.atStart, false);
        else if (!comment.begin.empty() && !comment.end.empty())
            toggleLineComments(editor, comment.begin, comment.end, comment.atStart, false);
    }
    else if (command == "clear-bookmarks")
        editor.MarkerDeleteAll(bookmark);
    else if (command == "bookmark")
        toggleBookmark(editor, editor.LineFromPosition(editor.CurrentPos()));
    else if (command == "next-bookmark" || command == "previous-bookmark")
        moveBookmark(editor, command == "previous-bookmark");
    else if (command == "brace" || command == "select-braces")
        BraceNavigation::GoTo(editor, command == "select-braces");
}

void toggleBookmark(Scintilla::ScintillaCall& editor, Scintilla::Line line)
{
    if (editor.MarkerGet(line) & (1 << bookmark))
        editor.MarkerDelete(line, bookmark);
    else
        editor.MarkerAdd(line, bookmark);
}

bool hasBookmarks(Scintilla::ScintillaCall& editor)
{
    return editor.MarkerNext(0, 1 << bookmark) >= 0;
}

std::vector<int> bookmarkLines(Scintilla::ScintillaCall& editor)
{
    std::vector<int> lines;
    for (auto line = editor.MarkerNext(0, 1 << bookmark); line >= 0; line = editor.MarkerNext(line + 1, 1 << bookmark))
        lines.push_back(static_cast<int>(line));
    return lines;
}

void restoreBookmarks(Scintilla::ScintillaCall& editor, const std::vector<int>& lines)
{
    for (int line : lines)
        if (line >= 0 && line < editor.LineCount())
            editor.MarkerAdd(line, bookmark);
}

void highlightBrace(Scintilla::ScintillaCall& editor)
{
    auto pos = BraceNavigation::AtCaret(editor);
    auto match = pos >= 0 ? editor.BraceMatch(pos, 0) : -1;
    auto guide = match >= 0 && editor.IndentationGuides() != Scintilla::IndentView::None ?
        std::min(editor.Column(pos), editor.Column(match)) : 0;
    editor.SetHighlightGuide(guide);
    if (pos < 0)
        editor.BraceHighlight(-1, -1);
    else if (match >= 0)
        editor.BraceHighlight(pos, match);
    else
        editor.BraceBadLight(pos);
}
