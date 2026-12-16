#include "ChoiceList.h"
#include "Theme.h"
#include "../Review/Session.h"
#include <algorithm>

static void createSearchList(GtkWidget* dialog, const char* prompt, GtkWidget*& query, GtkWidget*& list)
{
    gtk_window_set_default_size(GTK_WINDOW(dialog), 560, 420);
    auto* box = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    query = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(query), prompt);
    gtk_container_add(GTK_CONTAINER(box), query);
    list = gtk_list_box_new();
    auto* scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_container_add(GTK_CONTAINER(scroll), list);
    gtk_box_pack_start(GTK_BOX(box), scroll, TRUE, TRUE, 0);
    gtk_list_box_set_filter_func(GTK_LIST_BOX(list), +[](GtkListBoxRow* row, gpointer data) -> gboolean {
        auto* text = static_cast<const char*>(g_object_get_data(G_OBJECT(row), "search-text"));
        return g_str_match_string(gtk_entry_get_text(GTK_ENTRY(data)), text, TRUE);
    }, query, nullptr);
    g_signal_connect(query, "changed", G_CALLBACK(+[](GtkEntry*, gpointer data) {
        auto* list = GTK_LIST_BOX(data);
        gtk_list_box_invalidate_filter(list);
        gtk_list_box_unselect_all(list);
        for (int i = 0; auto* row = gtk_list_box_get_row_at_index(list, i); ++i)
            if (gtk_widget_get_child_visible(GTK_WIDGET(row)))
            {
                gtk_list_box_select_row(list, row);
                break;
            }
    }), list);
}

// The gutter diff already reports changed words as UTF-8 byte ranges,
// which are the offsets Pango uses for label attributes.
static void showComparison(GtkLabel* label, const std::string& value, const std::string& other, bool before)
{
    gtk_label_set_text(label, value.empty() && !other.empty() ? (before ? "New function" : "Removed") : value.c_str());
    const auto style = Review::statusStyle(before ? 'D' : 'A');
    const auto rgb = editorUsesDarkTheme() ? style.dark : style.light;
    auto* attrs = pango_attr_list_new();
    auto mark = [&](guint start, guint end) {
        auto* color = pango_attr_foreground_new((rgb >> 16) * 257, ((rgb >> 8) & 255) * 257, (rgb & 255) * 257);
        for (auto* attr : {color, pango_attr_weight_new(PANGO_WEIGHT_BOLD)})
        {
            attr->start_index = start;
            attr->end_index = end;
            pango_attr_list_insert(attrs, attr);
        }
    };
    if (other.empty()) mark(0, static_cast<guint>(value.size()));
    else if (!value.empty())
    {
        const auto diff = CompareGitText(std::make_shared<const std::string>(other), value, false);
        for (const auto& hunk : diff.hunks)
            for (const auto& span : hunk.spans) mark(span.offset, span.offset + span.length);
    }
    gtk_label_set_attributes(label, attrs);
    pango_attr_list_unref(attrs);
}

int chooseRow(GtkWindow* parent, const char* title, const char* prompt, const char* accept,
              const std::vector<ChoiceRow>& rows, int initial, const std::vector<ChoiceComparison>& comparisons)
{
    auto* dialog = gtk_dialog_new_with_buttons(title, parent, GTK_DIALOG_MODAL,
        "_Cancel", GTK_RESPONSE_CANCEL, accept, GTK_RESPONSE_ACCEPT, nullptr);
    GtkWidget *query, *list;
    createSearchList(dialog, prompt, query, list);
    struct Preview
    {
        const std::vector<ChoiceComparison>& rows;
        GtkWidget* dialog;
        GtkLabel* before{};
        GtkLabel* after{};
    } preview{comparisons, dialog};
    const bool compare = !comparisons.empty() && comparisons.size() == rows.size();
    if (compare)
    {
        const int visibleRows = static_cast<int>(std::clamp<size_t>(rows.size(), 3, 10));
        gtk_window_set_default_size(GTK_WINDOW(dialog), 840, 190 + 30 * visibleRows);
        auto* panes = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        gtk_box_set_homogeneous(GTK_BOX(panes), TRUE);
        gtk_container_set_border_width(GTK_CONTAINER(panes), 10);
        auto pane = [&](const char* title) {
            auto* section = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
            auto* heading = gtk_label_new(nullptr);
            gtk_label_set_markup(GTK_LABEL(heading), title);
            gtk_label_set_xalign(GTK_LABEL(heading), 0);
            gtk_box_pack_start(GTK_BOX(section), heading, FALSE, FALSE, 0);
            auto* scroll = gtk_scrolled_window_new(nullptr, nullptr);
            gtk_widget_set_size_request(scroll, -1, 72);
            auto* label = GTK_LABEL(gtk_label_new(nullptr));
            gtk_label_set_line_wrap(label, TRUE);
            gtk_label_set_line_wrap_mode(label, PANGO_WRAP_WORD_CHAR);
            gtk_label_set_xalign(label, 0);
            gtk_label_set_yalign(label, 0);
            gtk_label_set_selectable(label, TRUE);
            gtk_style_context_add_class(gtk_widget_get_style_context(GTK_WIDGET(label)), GTK_STYLE_CLASS_MONOSPACE);
            gtk_container_add(GTK_CONTAINER(scroll), GTK_WIDGET(label));
            gtk_box_pack_start(GTK_BOX(section), scroll, TRUE, TRUE, 0);
            gtk_box_pack_start(GTK_BOX(panes), section, TRUE, TRUE, 0);
            return label;
        };
        preview.before = pane("<b>Before</b>");
        preview.after = pane("<b>After</b>");
        gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), panes);
        g_signal_connect(list, "row-selected", G_CALLBACK(+[](GtkListBox*, GtkListBoxRow* row, gpointer data) {
            auto& view = *static_cast<Preview*>(data);
            if (gtk_widget_in_destruction(view.dialog)) return;
            const auto index = row ? gtk_list_box_row_get_index(row) : -1;
            const ChoiceComparison empty;
            const auto& change = static_cast<size_t>(index) < view.rows.size() ? view.rows[index] : empty;
            showComparison(view.before, change.before, change.after, true);
            showComparison(view.after, change.after, change.before, false);
            gtk_dialog_set_response_sensitive(GTK_DIALOG(view.dialog), GTK_RESPONSE_ACCEPT, !change.after.empty());
        }), &preview);
    }
    for (size_t i = 0; i < rows.size(); ++i)
    {
        const auto& choice = rows[i];
        auto* row = gtk_list_box_row_new();
        auto search = choice.title + " " + choice.detail;
        if (compare)
        {
            const auto& change = comparisons[i];
            search += " " + change.before + " " + change.after;
        }
        auto* text = g_strdup(search.c_str());
        g_object_set_data_full(G_OBJECT(row), "search-text", text, g_free);
        auto* items = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_container_set_border_width(GTK_CONTAINER(items), 4);
        gtk_container_add(GTK_CONTAINER(items), gtk_label_new(choice.title.c_str()));
        auto* detail = gtk_label_new(choice.detail.c_str());
        gtk_label_set_ellipsize(GTK_LABEL(detail), PANGO_ELLIPSIZE_MIDDLE);
        gtk_label_set_xalign(GTK_LABEL(detail), 1);
        gtk_widget_set_tooltip_text(row, choice.detail.c_str());
        gtk_box_pack_end(GTK_BOX(items), detail, TRUE, TRUE, 0);
        gtk_container_add(GTK_CONTAINER(row), items);
        gtk_container_add(GTK_CONTAINER(list), row);
    }
    auto acceptSelection = +[](GtkDialog* dlg) {
        if (gtk_widget_is_sensitive(gtk_dialog_get_widget_for_response(dlg, GTK_RESPONSE_ACCEPT)))
            gtk_dialog_response(dlg, GTK_RESPONSE_ACCEPT);
    };
    g_signal_connect_swapped(query, "activate", G_CALLBACK(acceptSelection), dialog);
    g_signal_connect_swapped(list, "row-activated", G_CALLBACK(acceptSelection), dialog);
    gtk_widget_show_all(dialog);
    gtk_list_box_select_row(GTK_LIST_BOX(list), gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), initial));
    gtk_widget_grab_focus(query);
    int selected = -1;
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
        if (auto* row = gtk_list_box_get_selected_row(GTK_LIST_BOX(list)); row && gtk_widget_get_child_visible(GTK_WIDGET(row)))
            selected = gtk_list_box_row_get_index(row);
    gtk_widget_destroy(dialog);
    return selected;
}

void showSwitchList(GtkWindow* parent, const std::vector<ChoiceRow>& options)
{
    auto* dialog = gtk_dialog_new_with_buttons("Preferences", parent, GTK_DIALOG_MODAL,
        "_Close", GTK_RESPONSE_CLOSE, nullptr);
    gtk_widget_insert_action_group(dialog, "win", G_ACTION_GROUP(parent));
    GtkWidget *query, *list;
    createSearchList(dialog, "Find a setting", query, list);
    auto* empty = gtk_label_new("No matching settings");
    gtk_widget_show(empty);
    gtk_list_box_set_placeholder(GTK_LIST_BOX(list), empty);
    for (const auto& option : options)
    {
        auto* row = gtk_list_box_row_new();
        g_object_set_data_full(G_OBJECT(row), "search-text", g_strdup(option.title.c_str()), g_free);
        auto* button = gtk_check_button_new_with_label(option.title.c_str());
        gtk_container_set_border_width(GTK_CONTAINER(row), 4);
        gtk_actionable_set_action_name(GTK_ACTIONABLE(button), option.detail.c_str());
        gtk_container_add(GTK_CONTAINER(row), button);
        gtk_container_add(GTK_CONTAINER(list), row);
    }
    g_signal_connect(list, "row-activated", G_CALLBACK(+[](GtkListBox*, GtkListBoxRow* row, gpointer) {
        gtk_button_clicked(GTK_BUTTON(gtk_bin_get_child(GTK_BIN(row))));
    }), nullptr);
    g_signal_connect(query, "activate", G_CALLBACK(+[](GtkEntry*, gpointer data) {
        auto* list = GTK_LIST_BOX(data);
        auto* row = gtk_list_box_get_selected_row(list);
        if (row && gtk_widget_get_child_visible(GTK_WIDGET(row)))
            g_signal_emit_by_name(list, "row-activated", row);
    }), list);
    gtk_widget_show_all(dialog);
    gtk_list_box_select_row(GTK_LIST_BOX(list), gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), 0));
    gtk_widget_grab_focus(query);
    gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
}
