#include "SortLines.h"
#include "../EditorHistory.h"
#include <algorithm>
#include <set>
#include <vector>

namespace
{
struct SortOptions { bool descending, ignoreCase, numeric, unique; };

bool choose(GtkWindow* parent, SortOptions& options)
{
    auto* dialog = gtk_dialog_new_with_buttons("Sort Lines", parent, GTK_DIALOG_MODAL,
        "_Cancel", GTK_RESPONSE_CANCEL, "_Sort", GTK_RESPONSE_ACCEPT, nullptr);
    auto* box = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(box), 10);
    auto add = [&](const char* title) {
        auto* button = gtk_check_button_new_with_mnemonic(title);
        gtk_container_add(GTK_CONTAINER(box), button);
        return GTK_TOGGLE_BUTTON(button);
    };
    auto* descending = add("_Descending");
    auto* ignoreCase = add("_Ignore case");
    auto* numeric = add("Compare digits as _numbers");
    auto* unique = add("Remove _duplicate lines");
    gtk_widget_show_all(dialog);
    bool accepted = gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT;
    if (accepted)
        options = {gtk_toggle_button_get_active(descending) != FALSE, gtk_toggle_button_get_active(ignoreCase) != FALSE,
                   gtk_toggle_button_get_active(numeric) != FALSE, gtk_toggle_button_get_active(unique) != FALSE};
    gtk_widget_destroy(dialog);
    return accepted;
}

struct Item { std::string text, key; };
struct Row { Scintilla::Position start, end, padding; std::string separator; };

std::string keyFor(const std::string& text, const SortOptions& options)
{
    // Keep arbitrary file bytes intact even if the buffer contains invalid UTF-8.
    if (!g_utf8_validate(text.data(), text.size(), nullptr))
        return text;
    auto* folded = options.ignoreCase ? g_utf8_casefold(text.data(), text.size()) : nullptr;
    auto* value = folded ? folded : text.c_str();
    auto* key = options.numeric ? g_utf8_collate_key_for_filename(value, -1) : g_utf8_collate_key(value, -1);
    std::string result(key);
    g_free(key);
    g_free(folded);
    return result;
}
}

void sortLines(GtkWindow* parent, Scintilla::ScintillaCall& editor)
{
    SortOptions options{};
    if (editor.ReadOnly() || !choose(parent, options)) return;
    // The dialog runs a nested loop. Only use ranges from the current revision.
    bool rectangle = editor.SelectionIsRectangle();
    if (editor.ReadOnly() || (editor.Selections() > 1 && !rectangle))
        return;
    bool whole = editor.SelectionEmpty() && !rectangle;
    auto start = whole ? 0 : editor.SelectionStart();
    auto end = whole ? editor.Length() : editor.SelectionEnd();
    std::vector<Row> rows;
    if (rectangle)
    {
        for (int i = 0; i < editor.Selections(); ++i)
            rows.push_back({editor.SelectionNStart(i), editor.SelectionNEnd(i), editor.SelectionNStartVirtualSpace(i), {}});
        std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.start < b.start; });
    }
    else
    {
        auto first = editor.LineFromPosition(start);
        auto last = editor.LineFromPosition(end);
        if (end == editor.PositionFromLine(last))
            --last;
        for (auto line = first; line <= last; ++line)
        {
            auto begin = std::max(start, editor.PositionFromLine(line));
            auto finish = std::min(end, editor.LineEndPosition(line));
            auto next = line < last ? editor.PositionFromLine(line + 1) : finish;
            rows.push_back({begin, finish, 0, editor.StringOfRange({finish, next})});
        }
    }
    if (rows.size() < 2)
        return;
    std::vector<Item> items;
    for (const auto& row : rows)
    {
        auto text = editor.StringOfRange({row.start, row.end});
        auto key = keyFor(text, options);
        items.push_back({std::move(text), std::move(key)});
    }
    std::stable_sort(items.begin(), items.end(), [&](const Item& a, const Item& b) {
        return options.descending ? a.key > b.key : a.key < b.key;
    });
    if (options.unique)
    {
        std::set<std::string> seen;
        std::erase_if(items, [&](const Item& item) { return !seen.insert(item.text).second; });
    }
    editor.BeginUndoAction();
    if (rectangle)
    {
        for (size_t i = rows.size(); i-- > 0;)
        {
            std::string value;
            if (i < items.size() && !items[i].text.empty())
                value = std::string(rows[i].padding, ' ') + items[i].text;
            if (editor.StringOfRange({rows[i].start, rows[i].end}) != value)
            {
                editor.SetTargetRange(rows[i].start, rows[i].end);
                editor.ReplaceTarget(value);
            }
        }
    }
    else
    {
        std::string result;
        for (size_t i = 0; i < items.size(); ++i)
        {
            if (i)
                result += rows[i - 1].separator;
            result += items[i].text;
        }
        auto caret = editor.CurrentPos();
        auto tail = end - rows.back().end;
        editor.SetTargetRange(start, rows.back().end);
        if (editor.StringOfRange({start, rows.back().end}) != result)
            editor.ReplaceTarget(result);
        auto newEnd = editor.TargetEnd() + tail;
        if (whole)
            editor.GotoPos(std::min(caret, editor.Length()));
        else if (caret == start)
            editor.SetSel(newEnd, start);
        else
            editor.SetSel(start, newEnd);
    }
    editor.EndUndoAction();
}
