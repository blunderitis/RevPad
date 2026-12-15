#include "Functions.h"
#include "Language.h"
#include "RevealPosition.h"
#include "../EditorHistory.h"
#include "../FunctionSignature.h"

namespace
{
void populate(GtkListStore* store, Scintilla::ScintillaCall& editor, const FunctionDefinition& definition, GError** error)
{
    struct Found { std::string name, label; Scintilla::Position position; };
    std::vector<Found> functions;
    auto status = FunctionSignature::ForEach(editor, definition.pattern, definition.trim,
        [&](auto position, std::string name, std::string label) {
            functions.push_back({std::move(name), std::move(label), position});
        });
    if (status == Scintilla::Status::RegEx)
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "Invalid function regular expression.");
    std::stable_sort(functions.begin(), functions.end(), [](const Found& a, const Found& b) {
        auto sortName = [](const std::string& name) { return name.c_str() + (name.front() == '~'); };
        return g_ascii_strcasecmp(sortName(a.name), sortName(b.name)) < 0;
    });
    for (const auto& func : functions)
        gtk_list_store_insert_with_values(store, nullptr, -1, 0, func.label.c_str(),
            1, static_cast<int>(editor.LineFromPosition(func.position) + 1), 2, static_cast<gint64>(func.position), -1);
}

}

void showFunctions(GtkWindow* parent, Scintilla::ScintillaCall& editor, const FunctionDefinition& definition)
{
    const char* pattern = definition.pattern.c_str();
    auto* store = gtk_list_store_new(3, G_TYPE_STRING, G_TYPE_INT, G_TYPE_INT64);
    GError* error = nullptr;
    if (*pattern) populate(store, editor, definition, &error);
    GtkTreeIter first;
    if (!gtk_tree_model_get_iter_first(GTK_TREE_MODEL(store), &first))
    {
        auto* dialog = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, GTK_MESSAGE_INFO, GTK_BUTTONS_CLOSE,
            "%s", error ? error->message : *pattern ? "No functions found in this document." :
            "This language has no function list definition.");
        gtk_dialog_run(GTK_DIALOG(dialog));
        gtk_widget_destroy(dialog);
    }
    else
    {
        auto* dialog = gtk_dialog_new_with_buttons("Functions", parent, GTK_DIALOG_MODAL,
            "_Cancel", GTK_RESPONSE_CANCEL, "_Go to Function", GTK_RESPONSE_ACCEPT, nullptr);
        auto* tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store));
        gtk_tree_view_set_search_column(GTK_TREE_VIEW(tree), 0);
        const char* titles[] = {"Function", "Line"};
        for (int i = 0; i < 2; ++i)
        {
            auto* renderer = gtk_cell_renderer_text_new();
            gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(tree), i, titles[i], renderer, "text", i, nullptr);
            gtk_tree_view_column_set_sort_column_id(gtk_tree_view_get_column(GTK_TREE_VIEW(tree), i), i);
        }
        auto* scroll = gtk_scrolled_window_new(nullptr, nullptr);
        gtk_container_add(GTK_CONTAINER(scroll), tree);
        gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), scroll, TRUE, TRUE, 0);
        gtk_window_set_default_size(GTK_WINDOW(dialog), 620, 360);
        g_signal_connect_swapped(tree, "row-activated", G_CALLBACK(+[](GtkDialog* dialog) {
            gtk_dialog_response(dialog, GTK_RESPONSE_ACCEPT);
        }), dialog);
        gtk_widget_show_all(dialog);
        auto* selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(tree));
        gtk_tree_selection_select_iter(selection, &first);
        GtkTreeIter selected;
        if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT &&
            gtk_tree_selection_get_selected(selection, nullptr, &selected))
        {
            gint64 position;
            gtk_tree_model_get(GTK_TREE_MODEL(store), &selected, 2, &position, -1);
            revealPosition(editor, position);
        }
        gtk_widget_destroy(dialog);
    }
    g_clear_error(&error);
    g_object_unref(store);
}
