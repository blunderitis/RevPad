#include "EditorMenu.h"
#include "SpellCheck.h"
#include "../EditorHistory.h"

namespace
{
void popup(GtkWidget* widget, Scintilla::ScintillaCall& editor, GdkEvent* event)
{
    auto* menu = gtk_menu_new();
    gtk_menu_attach_to_widget(GTK_MENU(menu), widget, nullptr);
    auto item = [&](const char* title, const char* action, bool enabled = true) {
        auto* button = gtk_menu_item_new_with_label(title);
        if (enabled)
            gtk_actionable_set_action_name(GTK_ACTIONABLE(button), action);
        else
            gtk_widget_set_sensitive(button, FALSE);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), button);
    };
    auto separator = [&] { gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new()); };
    const bool writable = !editor.ReadOnly();
    if (event && event->button.x >= editor.MarginWidthN(0) &&
        event->button.x < editor.MarginWidthN(0) + editor.MarginWidthN(1))
    {
        item("Revert Change", "win.revert-change", writable);
        item("Review Note", "win.review-note");
        separator();
    }
    if (editor.IndicatorValueAt(spellingIndicator, editor.CurrentPos()))
    {
        item("Check Spelling", "win.spell-correct");
        separator();
    }
    item("Undo", "win.undo", writable && editor.CanUndo());
    item("Redo", "win.redo", writable && editor.CanRedo());
    separator();
    item("Select All", "win.select-all");
    item("Delete", "win.delete-selection", writable);
    separator();
    item("Cut", "win.cut", writable);
    item("Copy", "win.copy");
    item("Paste", "win.paste", writable && editor.CanPaste());
    separator();
    item("Uppercase", "win.uppercase", writable);
    item("Lowercase", "win.lowercase", writable);
    separator();
    item("Open Path at Cursor", "win.open-path");
    item("Go to Definition", "win.definition");
    item("Find References", "win.references");
    auto* markMenu = gtk_menu_new();
    auto* markGroup = gtk_menu_item_new_with_label("Mark Selection");
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(markGroup), markMenu);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), markGroup);
    for (int i = 1; i <= 4; ++i)
    {
        auto label = "Style " + std::to_string(i);
        auto action = "win.mark-" + std::to_string(i);
        auto* mark = gtk_menu_item_new_with_label(label.c_str());
        gtk_actionable_set_action_name(GTK_ACTIONABLE(mark), action.c_str());
        gtk_menu_shell_append(GTK_MENU_SHELL(markMenu), mark);
    }
    auto* clear = gtk_menu_item_new_with_label("Clear All Styles");
    gtk_actionable_set_action_name(GTK_ACTIONABLE(clear), "win.clear-marks");
    gtk_menu_shell_append(GTK_MENU_SHELL(markMenu), clear);
    auto* folds = g_menu_new();
    g_menu_append(folds, "Toggle All Folds", "win.fold-all");
    g_menu_append(folds, "Show Folding Margin", "win.folding-on");
    g_menu_append(folds, "Hide Folding Margin", "win.folding-off");
    auto* levels = g_menu_new();
    for (int level = 0; level <= 9; ++level)
    {
        auto number = std::to_string(level);
        g_menu_append(levels, ("Toggle Level " + number).c_str(), ("win.fold-level-" + number).c_str());
    }
    g_menu_append_section(folds, nullptr, G_MENU_MODEL(levels));
    g_object_unref(levels);
    auto* foldGroup = gtk_menu_item_new_with_label("Folding");
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(foldGroup), gtk_menu_new_from_model(G_MENU_MODEL(folds)));
    g_object_unref(folds);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), foldGroup);
    gtk_widget_show_all(menu);
    g_signal_connect_swapped(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), menu);
    if (event)
        gtk_menu_popup_at_pointer(GTK_MENU(menu), event);
    else
    {
        const auto pos = editor.CurrentPos();
        GdkRectangle caret{editor.PointXFromPosition(pos), editor.PointYFromPosition(pos), 1,
                           editor.TextHeight(editor.LineFromPosition(pos))};
        gtk_menu_popup_at_rect(GTK_MENU(menu), gtk_widget_get_window(widget), &caret,
                               GDK_GRAVITY_SOUTH_WEST, GDK_GRAVITY_NORTH_WEST, nullptr);
    }
}
}

void installEditorMenu(GtkWidget* widget, Scintilla::ScintillaCall& editor)
{
    g_signal_connect(widget, "button-press-event", G_CALLBACK(+[](GtkWidget* widget, GdkEventButton* click, gpointer data) -> gboolean {
        auto* event = reinterpret_cast<GdkEvent*>(click);
        if (!gdk_event_triggers_context_menu(event))
            return FALSE;
        auto& editor = *static_cast<Scintilla::ScintillaCall*>(data);
        gtk_widget_grab_focus(widget);
        if (click->x < editor.MarginWidthN(0) + editor.MarginWidthN(1) || editor.SelectionFromPoint(click->x, click->y) < 0)
            editor.SetEmptySelection(editor.PositionFromPoint(click->x, click->y));
        popup(widget, editor, event);
        return TRUE;
    }), &editor);
    g_signal_connect(widget, "popup-menu", G_CALLBACK(+[](GtkWidget* widget, gpointer data) -> gboolean {
        popup(widget, *static_cast<Scintilla::ScintillaCall*>(data), nullptr);
        return TRUE;
    }), &editor);
}
