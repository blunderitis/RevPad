#pragma once
#include "EditorHistory.h"
#include "SchemeRuntime.h"
#include <algorithm>
#include <set>

namespace Scheme
{
using Editor = Scintilla::ScintillaCall;
inline std::string buffer(Editor& editor)
{
    if (editor.Length() > 8 * 1024 * 1024) return {};
    return editor.StringOfRange({0, editor.Length()});
}

// The Lisp lexer uses no lexer indicators. Keep the application indicators
// available for search, Git changes, spelling and brace matching.
constexpr int delimiterIndicator = 7;

inline void colour(Editor& editor, const Source* source, bool dark)
{
    const int old = editor.IndicatorCurrent(), value = editor.IndicatorValue();
    editor.SetIndicatorCurrent(delimiterIndicator);
    editor.IndicatorClearRange(0, editor.Length());
    if (source)
    {
        constexpr int night[]{0x00d7ff, 0xd670da, 0xffbf17};
        constexpr int day[]{0x005a91, 0x971c88, 0xa65500};
        editor.IndicSetStyle(delimiterIndicator, Scintilla::IndicatorStyle::TextFore);
        editor.IndicSetFlags(delimiterIndicator, Scintilla::IndicFlag::ValueFore);
        source->delimiters([&](size_t pos, int depth) {
            editor.SetIndicatorValue(static_cast<int>(Scintilla::IndicValue::Bit) |
                                     (dark ? night : day)[depth % 3]);
            editor.IndicatorFillRange(static_cast<Scintilla::Position>(pos), 1);
        });
    }
    editor.SetIndicatorValue(value);
    editor.SetIndicatorCurrent(old);
}

inline void typed(Editor& editor, int ch, const Names* project = nullptr)
{
    if (editor.Selections() != 1 || editor.Length() > 1024 * 1024) return;
    const auto pos = editor.CurrentPos();
    if (ch == (editor.EOLMode() == Scintilla::EndOfLine::Cr ? '\r' : '\n'))
    {
        const auto line = editor.LineFromPosition(pos);
        if (pos != editor.PositionFromLine(line)) return;
        auto code = editor.StringOfRange({0, pos});
        const Source doc(code);
        editor.SetLineIndentation(line, doc.indentation(pos, (std::max)(1, editor.TabWidth())));
        editor.GotoPos(editor.LineIndentPosition(line));
    }
    else if (ch == ' ' && !editor.AutoCActive())
    {
        auto code = editor.StringOfRange({0, pos});
        auto help = Source(code).hint(pos, project);
        if (!help.empty()) editor.CallTipShow(pos, help.c_str());
    }
    else if ((ch == ')' || ch == ']') && editor.CallTipActive()) editor.CallTipCancel();
}

inline void navigate(Editor& editor, std::string_view action)
{
    auto text = buffer(editor);
    const Source doc(text);
    auto range = action == "scheme-expand"
               ? doc.expression(editor.SelectionStart(), editor.SelectionEnd(), true)
               : doc.adjacent(editor.CurrentPos(), action == "scheme-next");
    if (!range) return;
    if (action == "scheme-expand") editor.SetSel(range->start, range->end);
    else editor.GotoPos(range->start);
    editor.ScrollCaret();
}

inline Request submission(Editor& editor, fs::path workspace, fs::path file, Operation op, bool whole, bool topLevel = false)
{
    Request job{op, std::move(workspace), std::move(file), {}};
    if (op == Operation::Compile || op == Operation::Tests || op == Operation::Install) return job;
    auto first = editor.SelectionStart(), last = editor.SelectionEnd();
    if (whole) { first = 0; last = editor.Length(); }
    else if (first == last || topLevel)
    {
        auto text = buffer(editor);
        const Source doc(text);
        auto span = topLevel ? doc.topLevel(editor.CurrentPos()) : doc.expression(first, last);
        if (!span) throw std::runtime_error("Select an expression or place the caret inside a form.");
        first = span->start;
        last = span->end;
    }
    if (last - first > 1024 * 1024) throw std::runtime_error("Select up to 1 MiB of Scheme source.");
    job.line = static_cast<int>(editor.LineFromPosition(first)) + 1;
    job.source = editor.StringOfRange({first, last});
    // Retain original columns on the first line of a selection.
    job.source.insert(0, static_cast<size_t>(first - editor.PositionFromLine(job.line - 1)), ' ');
    if (job.source.starts_with("#!/"))
    {
        auto end = job.source.find_first_of("\r\n");
        job.source.replace(0, end, "; interpreter");
    }
    return job;
}

inline std::string prefix(Editor& editor)
{
    auto end = editor.CurrentPos();
    auto start = (std::max)(Scintilla::Position{0}, end - 128);
    auto value = editor.StringOfRange({start, end});
    const auto sep = value.find_last_of(" \t\r\n()[];\"'|,`");
    if (sep != value.npos) value.erase(0, sep + 1);
    return value;
}
}
