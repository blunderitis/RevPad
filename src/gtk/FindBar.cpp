#include "FindBar.h"
#include "../ReplaceAll.h"
#include "../ReplacementEscapes.h"
#include "RevealPosition.h"
#include "../EditorHistory.h"

namespace
{
GtkWidget* button(GtkWidget* row, const char* text, const char* action)
{
    auto* widget = gtk_button_new_with_label(text);
    gtk_actionable_set_action_name(GTK_ACTIONABLE(widget), action);
    gtk_box_pack_start(GTK_BOX(row), widget, FALSE, FALSE, 0);
    return widget;
}
}

FindBar::FindBar(Scintilla::ScintillaCall& editor, GtkWidget* editorWidget)
    : editor(editor), editorWidget(editorWidget)
{
    layout = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    auto* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_container_add(GTK_CONTAINER(layout), row);
    query = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(query), "Find in document");
    gtk_box_pack_start(GTK_BOX(row), query, TRUE, TRUE, 0);
    button(row, "Previous", "win.find-previous");
    button(row, "Next", "win.find-next");
    matchCase = gtk_check_button_new_with_label("Match case");
    wholeWord = gtk_check_button_new_with_label("Whole word");
    gtk_container_add(GTK_CONTAINER(row), matchCase);
    gtk_container_add(GTK_CONTAINER(row), wholeWord);
    regex = gtk_check_button_new_with_label("Regex");
    gtk_widget_set_name(regex, "regex");
    gtk_widget_set_tooltip_text(regex, "Use a regular expression. In replacements, use \\1 through \\9 for capture groups.");
    gtk_container_add(GTK_CONTAINER(row), regex);
    g_signal_connect(regex, "toggled", G_CALLBACK(+[](GtkToggleButton* button, gpointer data) {
        auto& bar = *static_cast<FindBar*>(data);
        bar.emptyMatch = -1;
        gtk_widget_set_sensitive(bar.wholeWord, !gtk_toggle_button_get_active(button));
    }), this);
    auto* dismiss = gtk_button_new_from_icon_name("window-close-symbolic", GTK_ICON_SIZE_BUTTON);
    gtk_widget_set_tooltip_text(dismiss, "Close search");
    gtk_box_pack_end(GTK_BOX(row), dismiss, FALSE, FALSE, 0);
    status = gtk_label_new("");
    gtk_widget_set_name(status, "search-status");
    gtk_container_add(GTK_CONTAINER(row), status);
    replaceRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_container_add(GTK_CONTAINER(layout), replaceRow);
    replacement = gtk_entry_new();
    gtk_widget_set_name(replacement, "replacement");
    gtk_entry_set_placeholder_text(GTK_ENTRY(replacement), "Replace with");
    gtk_box_pack_start(GTK_BOX(replaceRow), replacement, TRUE, TRUE, 0);
    button(replaceRow, "Replace", "win.replace-one");
    button(replaceRow, "Replace All", "win.replace-all");

    g_signal_connect(dismiss, "clicked", G_CALLBACK(+[](GtkButton*, gpointer self) {
        static_cast<FindBar*>(self)->close();
    }), this);
    g_signal_connect(query, "stop-search", G_CALLBACK(+[](GtkSearchEntry*, gpointer self) {
        static_cast<FindBar*>(self)->close();
    }), this);
    g_signal_connect(query, "changed", G_CALLBACK(+[](GtkEditable*, gpointer self) {
        auto& bar = *static_cast<FindBar*>(self);
        bar.emptyMatch = -1;
        gtk_label_set_text(GTK_LABEL(bar.status), "");
    }), this);
    g_signal_connect(query, "activate", G_CALLBACK(+[](GtkEntry*, gpointer self) {
        static_cast<FindBar*>(self)->search(false);
    }), this);
    g_signal_connect(replacement, "activate", G_CALLBACK(+[](GtkEntry*, gpointer self) {
        static_cast<FindBar*>(self)->replace(false);
    }), this);
    g_signal_connect(layout, "key-press-event", G_CALLBACK(+[](GtkWidget*, GdkEventKey* key, gpointer self) -> gboolean {
        if (key->keyval != GDK_KEY_Escape)
            return FALSE;
        static_cast<FindBar*>(self)->close();
        return TRUE;
    }), this);
}

void FindBar::show(bool replace)
{
    if (editor.SelectionStart() != editor.SelectionEnd())
    {
        auto selection = editor.StringOfRange({editor.SelectionStart(), editor.SelectionEnd()});
        if (selection.size() < 4096 && selection.find_first_of("\r\n") == selection.npos &&
            g_utf8_validate(selection.data(), selection.size(), nullptr))
            gtk_entry_set_text(GTK_ENTRY(query), selection.c_str());
    }
    gtk_widget_show(layout);
    gtk_widget_set_visible(replaceRow, replace);
    gtk_widget_grab_focus(query);
    gtk_editable_select_region(GTK_EDITABLE(query), 0, -1);
}

void FindBar::close()
{
    gtk_widget_hide(layout);
    gtk_widget_grab_focus(editorWidget);
}

void FindBar::setFlags()
{
    int flags = 0;
    if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(matchCase)))
        flags |= static_cast<int>(Scintilla::FindOption::MatchCase);
    if (regexEnabled())
        flags |= static_cast<int>(Scintilla::FindOption::RegExp) | static_cast<int>(Scintilla::FindOption::Cxx11RegEx);
    else if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(wholeWord)))
        flags |= static_cast<int>(Scintilla::FindOption::WholeWord);
    editor.SetSearchFlags(static_cast<Scintilla::FindOption>(flags));
}

bool FindBar::regexEnabled() const
{
    return gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(regex));
}

bool FindBar::search(bool backwards)
{
    std::string_view text = gtk_entry_get_text(GTK_ENTRY(query));
    if (text.empty())
    {
        show(false);
        return false;
    }
    setFlags();
    auto start = backwards ? editor.SelectionStart() : editor.SelectionEnd();
    auto limit = backwards ? 0 : editor.Length();
    bool skip = regexEnabled() && editor.SelectionEmpty() && start == emptyMatch;
    bool wrap = skip && start == limit;
    if (skip && !wrap)
        start = backwards ? editor.PositionBefore(start) : editor.PositionAfter(start);
    editor.SetTargetRange(start, limit);
    editor.SetStatus(Scintilla::Status::Ok);
    if (wrap || editor.SearchInTarget(text) < 0)
    {
        editor.SetTargetRange(backwards ? editor.Length() : 0, limit);
        if (editor.SearchInTarget(text) < 0)
        {
            gtk_widget_show(layout);
            gtk_label_set_text(GTK_LABEL(status), editor.Status() == Scintilla::Status::RegEx ?
                "Invalid regular expression" : "No matches");
            emptyMatch = -1;
            return false;
        }
    }
    emptyMatch = editor.TargetStart() == editor.TargetEnd() ? editor.TargetStart() : -1;
    revealSelection(editor, editor.TargetStart(), editor.TargetEnd());
    gtk_label_set_text(GTK_LABEL(status), "");
    return true;
}

void FindBar::replace(bool all)
{
    if (editor.ReadOnly())
        return;
    std::string_view text = gtk_entry_get_text(GTK_ENTRY(query));
    if (text.empty())
        return;
    std::string with = gtk_entry_get_text(GTK_ENTRY(replacement));
    setFlags();
    if (!all)
    {
        auto start = editor.SelectionStart(), end = editor.SelectionEnd();
        editor.SetTargetRange(start, regexEnabled() ? editor.Length() : end);
        if (editor.SearchInTarget(text) == start && editor.TargetEnd() == end)
        {
            Search::replaceTarget(editor, with);
            emptyMatch = start == end ? editor.TargetEnd() : -1;
            editor.SetSel(start == end ? editor.TargetEnd() : start, editor.TargetEnd());
        }
        search(false);
        return;
    }
    const auto count = Search::replaceAll(editor, text, with, 0, editor.Length());
    emptyMatch = -1;
    std::string message = count ? "Replaced " + std::to_string(count) : "No matches";
    if (editor.Status() == Scintilla::Status::RegEx)
        message = "Invalid regular expression";
    else if (count < 0)
        message = "Too many replacements. Narrow the search and try again.";
    gtk_label_set_text(GTK_LABEL(status), message.c_str());
}

void FindBar::command(std::string_view action)
{
    if (action == "find" || action == "replace")
        show(action == "replace");
    else if (action == "find-selected-next" || action == "find-selected-previous")
    {
        if (editor.SelectionEmpty())
            return;
        auto selected = editor.StringOfRange({editor.SelectionStart(), editor.SelectionEnd()});
        if (!g_utf8_validate(selected.data(), selected.size(), nullptr))
            return;
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(regex), FALSE);
        gtk_entry_set_text(GTK_ENTRY(query), selected.c_str());
        search(action == "find-selected-previous");
    }
    else if (action == "replace-one" || action == "replace-all")
        replace(action == "replace-all");
    else
        search(action == "find-previous");
}
