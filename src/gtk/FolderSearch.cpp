#include "FolderSearch.h"
#include "Preferences.h"

#include <algorithm>
#include <json-c/json.h>
#include <tuple>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

std::string searchPreviewMarkup(std::string_view line, size_t start, size_t end)
{
    constexpr size_t previewBytes = 480;
    if (start > end || end > line.size()) return {};
    // Keep the match visible even on minified lines, with enough context on each side.
    size_t first = start > previewBytes / 2 ? start - previewBytes / 2 : 0;
    while (first < start && (static_cast<unsigned char>(line[first]) & 0xc0) == 0x80) ++first;
    size_t last = std::min(line.size(), first + previewBytes);
    while (last > start && last < line.size() && (static_cast<unsigned char>(line[last]) & 0xc0) == 0x80) --last;
    end = std::min(end, last);
    auto escape = [&](size_t from, size_t to) {
        auto* valid = g_utf8_make_valid(line.data() + from, to - from);
        auto* markup = g_markup_escape_text(valid, -1);
        std::string result(markup);
        g_free(valid);
        g_free(markup);
        return result;
    };
    return (first ? "… " : "") + escape(first, start) + "<b>" + escape(start, end) + "</b>" +
           escape(end, last) + (last < line.size() ? " …" : "");
}

namespace
{
constexpr size_t maxMatches = 2000;
constexpr size_t maxRecordBytes = 4 * 1024 * 1024;
constexpr size_t maxResultBytes = 8 * 1024 * 1024;

struct Match { std::string path, text; int line, column, length; };
struct Query
{
    std::string folder, text, glob, exclusions;
    bool regex, matchCase, wholeWord, recursive, filenames;
    std::vector<Match> matches;
    bool truncated = false;
    size_t remaining = maxResultBytes;

    void add(Match match)
    {
        const auto size = match.path.size() + match.text.size();
        if (size > remaining || matches.size() >= maxMatches)
        {
            truncated = true;
            return;
        }
        remaining -= size;
        matches.push_back(std::move(match));
    }
};

struct Search
{
    GtkWidget* dialog;
    GtkWidget* entry;
    GtkWidget* folder;
    GtkWidget* status;
    GtkListStore* results;
    GtkWidget *regex, *matchCase, *wholeWord, *glob, *exclusions, *recursive, *filenames;
    GtkTreeView* list;
    OpenSearchMatch open;
    GCancellable* cancel{};

    void stop()
    {
        if (cancel)
        {
            g_cancellable_cancel(cancel);
            g_clear_object(&cancel);
        }
    }

    ~Search() { stop(); }
};

std::string resultBytes(json_object* field)
{
    if (!json_object_is_type(field, json_type_object)) return {};
    if (auto* text = json_object_object_get(field, "text"); json_object_is_type(text, json_type_string))
        return {json_object_get_string(text), static_cast<size_t>(json_object_get_string_len(text))};
    auto* bytes = json_object_object_get(field, "bytes");
    if (!json_object_is_type(bytes, json_type_string)) return {};
    gsize length = 0;
    auto* decoded = g_base64_decode(json_object_get_string(bytes), &length);
    if (!decoded) return {};
    std::string result(reinterpret_cast<char*>(decoded), length);
    g_free(decoded);
    return result;
}

void readMatches(Query& query, const char* record)
{
    std::unique_ptr<json_object, decltype(&json_object_put)> json(json_tokener_parse(record), json_object_put);
    if (!json_object_is_type(json.get(), json_type_object) ||
        g_strcmp0(json_object_get_string(json_object_object_get(json.get(), "type")), "match")) return;
    auto* data = json_object_object_get(json.get(), "data");
    if (!json_object_is_type(data, json_type_object)) return;
    auto path = resultBytes(json_object_object_get(data, "path"));
    auto line = resultBytes(json_object_object_get(data, "lines"));
    auto number = [](json_object* value) {
        if (!json_object_is_type(value, json_type_int))
            return -1;
        const auto n = json_object_get_int64(value);
        return n >= 0 && n <= G_MAXINT ? static_cast<int>(n) : -1;
    };
    auto row = number(json_object_object_get(data, "line_number"));
    auto* matches = json_object_object_get(data, "submatches");
    if (!json_object_is_type(matches, json_type_array) || path.empty() || path.find('\0') != path.npos || row < 1)
        return;
    line.erase(line.find_last_not_of("\r\n") + 1);
    for (size_t i = 0; i < json_object_array_length(matches) && !query.truncated && query.matches.size() < maxMatches; ++i)
    {
        auto* match = json_object_array_get_idx(matches, i);
        if (!json_object_is_type(match, json_type_object)) continue;
        int start = number(json_object_object_get(match, "start"));
        int end = number(json_object_object_get(match, "end"));
        if (start < 0 || end < start || static_cast<size_t>(end) > line.size()) continue;
        query.add({path, searchPreviewMarkup(line, start, end), row, start, end - start});
    }
}

std::vector<std::string> splitPatterns(const std::string& list)
{
    std::vector<std::string> result;
    auto** terms = g_strsplit(list.c_str(), ";", -1);
    for (auto** term = terms; *term; ++term)
        if (*g_strstrip(*term)) result.emplace_back(*term);
    g_strfreev(terms);
    return result;
}

void run(GTask* task, gpointer, gpointer data, GCancellable* cancel)
{
    auto& query = *static_cast<Query*>(data);
    auto* launcher = g_subprocess_launcher_new(static_cast<GSubprocessFlags>(
        G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE));
    g_subprocess_launcher_set_cwd(launcher, query.folder.c_str());
    GError* error = nullptr;
    std::vector<const gchar*> args{"rg", "--no-config", "--hidden", "--no-ignore"};
    if (!query.recursive) args.insert(args.end(), {"--max-depth", "1"});
    auto globs = splitPatterns(query.glob);
    if (globs.empty())
        globs.emplace_back("!*.{exe,dll,obj,lib,ilk,iobj,ipdb,idb,pch,ipch,sdf,pdb,res,db,iso,tlog,svn-base,bmp,png,jpg,ico,cur}");
    for (auto& glob : globs)
        if (glob == "*.*") glob = "*";
    for (const auto& folder : splitPatterns(query.exclusions))
    {
        std::string pattern = "!**/";
        for (char c : folder)
        {
            if (std::string_view("*?[]{}\\").find(c) != std::string_view::npos) pattern += '\\';
            pattern += c;
        }
        globs.push_back(pattern + "/**");
    }
    for (const auto& glob : globs)
        args.insert(args.end(), {"--iglob", glob.c_str()});
    if (query.filenames)
        args.insert(args.end(), {"--files", "--null"});
    else
    {
        args.push_back("--json");
        args.push_back(query.matchCase ? "--case-sensitive" : "--ignore-case");
        if (!query.regex) args.push_back("--fixed-strings");
        if (query.wholeWord) args.push_back("--word-regexp");
        args.insert(args.end(), {"-e", query.text.c_str()});
    }
    args.insert(args.end(), {"--", ".", nullptr});
    auto* process = g_subprocess_launcher_spawnv(launcher, args.data(), &error);
    g_object_unref(launcher);
    if (!process)
    {
        g_task_return_error(task, error);
        return;
    }
    auto* stream = g_subprocess_get_stdout_pipe(process);
    std::string record;
    const char delimiter = query.filenames ? '\0' : '\n';
    while (!g_cancellable_is_cancelled(cancel) && !query.truncated)
    {
        char chunk[16384];
        const auto count = g_input_stream_read(stream, chunk, sizeof(chunk), cancel, &error);
        if (count <= 0) break;
        std::string_view bytes(chunk, static_cast<size_t>(count));
        while (!bytes.empty() && !query.truncated)
        {
            auto end = bytes.find(delimiter);
            auto piece = bytes.substr(0, end);
            if (piece.size() > maxRecordBytes - record.size())
            {
                query.truncated = true;
                break;
            }
            record.append(piece);
            if (end == bytes.npos) break;
            if (query.filenames) query.add({record, "", 1, 0, 0});
            else readMatches(query, record.c_str());
            record.clear();
            bytes.remove_prefix(end + 1);
            if (query.matches.size() >= maxMatches) query.truncated = true;
        }
    }
    if (error || query.truncated || g_cancellable_is_cancelled(cancel))
        g_subprocess_force_exit(process);
    else if (g_subprocess_wait(process, cancel, &error) &&
             (!g_subprocess_get_if_exited(process) || g_subprocess_get_exit_status(process) > 1))
        g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_FAILED, "Search failed. Check the pattern, file filter, and folder permissions.");
    std::sort(query.matches.begin(), query.matches.end(), [](const Match& a, const Match& b) {
        auto key = [](const Match& m) {
            std::string_view path(m.path);
            return std::tuple{path.substr(path.rfind('/') + 1), path, m.line, m.column};
        };
        return key(a) < key(b);
    });
    g_object_unref(process);
    if (error)
        g_task_return_error(task, error);
    else
        g_task_return_boolean(task, TRUE);
}

void finished(GObject* object, GAsyncResult* result, gpointer)
{
    auto* task = G_TASK(result);
    auto* search = static_cast<Search*>(g_object_get_data(object, "folder-search"));
    if (!search || search->cancel != g_task_get_cancellable(task))
        return;
    const auto& query = *static_cast<Query*>(g_task_get_task_data(task));
    GError* error = nullptr;
    g_task_propagate_boolean(task, &error);
    for (const auto& match : query.matches)
    {
        gchar* path = g_build_filename(query.folder.c_str(), match.path.c_str(), nullptr);
        gchar* display = g_filename_display_name(match.path.c_str());
        gtk_list_store_insert_with_values(search->results, nullptr, -1, 0, display, 1, match.line,
            2, match.text.c_str(), 3, path, 4, match.column, 5, match.length, -1);
        g_free(display);
        g_free(path);
    }
    std::string status = std::to_string(query.matches.size()) + (query.filenames ? " matching files" : " matches");
    if (query.truncated)
        status = "Showing the first " + status + " (search limit reached)";
    if (error)
    {
        status += std::string(" — ") + error->message;
        g_error_free(error);
    }
    gtk_label_set_text(GTK_LABEL(search->status), status.c_str());
    g_clear_object(&search->cancel);
}

void refreshHistory(GtkWidget* entry, const char* key)
{
    auto* history = gtk_list_store_new(1, G_TYPE_STRING);
    for (const auto& item : Preferences::get().history("folder-search", key))
        gtk_list_store_insert_with_values(history, nullptr, -1, 0, item.c_str(), -1);
    auto* completion = gtk_entry_completion_new();
    gtk_entry_completion_set_model(completion, GTK_TREE_MODEL(history));
    gtk_entry_completion_set_text_column(completion, 0);
    gtk_entry_set_completion(GTK_ENTRY(entry), completion);
    g_object_unref(completion);
    g_object_unref(history);
}

void start(GtkWidget*, gpointer data)
{
    auto& search = *static_cast<Search*>(data);
    search.stop();
    gtk_list_store_clear(search.results);
    const char* text = gtk_entry_get_text(GTK_ENTRY(search.entry));
    bool filenames = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(search.filenames));
    if (!*text && !filenames)
    {
        gtk_label_set_text(GTK_LABEL(search.status), "");
        gtk_widget_grab_focus(search.entry);
        return;
    }
    char* directory = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(search.folder));
    if (!directory)
    {
        gtk_label_set_text(GTK_LABEL(search.status), "Choose a local folder.");
        return;
    }
    auto active = [](GtkWidget* toggle) { return gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(toggle)) != FALSE; };
    auto* query = new Query{directory, text, gtk_entry_get_text(GTK_ENTRY(search.glob)),
        gtk_entry_get_text(GTK_ENTRY(search.exclusions)), active(search.regex), active(search.matchCase),
        active(search.wholeWord), active(search.recursive), filenames, {}};
    Preferences::get().setExcludedSearchFolders(query->exclusions);
    auto& prefs = Preferences::get();
    if (!filenames && !query->text.empty()) prefs.rememberHistory("folder-search", "queries", query->text);
    if (!query->glob.empty()) prefs.rememberHistory("folder-search", "patterns", query->glob);
    prefs.rememberHistory("folder-search", "folders", query->folder);
    refreshHistory(search.entry, "queries");
    refreshHistory(search.glob, "patterns");
    g_free(directory);
    gtk_label_set_text(GTK_LABEL(search.status), "Searching…");
    search.cancel = g_cancellable_new();
    auto* task = g_task_new(search.dialog, search.cancel, finished, nullptr);
    g_task_set_task_data(task, query, [](gpointer data) { delete static_cast<Query*>(data); });
    g_task_run_in_thread(task, run);
    g_object_unref(task);
}
}

void findInFolder(GtkWindow* parent, GFile* folder, bool namesOnly, const std::string& selection, OpenSearchMatch open)
{
    if (auto* previous = static_cast<Search*>(g_object_get_data(G_OBJECT(parent), "folder-search-window")))
    {
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(previous->filenames), namesOnly);
        if (!selection.empty()) gtk_entry_set_text(GTK_ENTRY(previous->entry), selection.c_str());
        gtk_window_present(GTK_WINDOW(previous->dialog));
        gtk_widget_grab_focus(namesOnly ? previous->glob : previous->entry);
        return;
    }
    auto* dialog = gtk_dialog_new_with_buttons("Find in Folder", parent, GTK_DIALOG_DESTROY_WITH_PARENT,
        "_Close", GTK_RESPONSE_CLOSE, "_Open Match", GTK_RESPONSE_ACCEPT, nullptr);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 800, 480);
    auto* layout = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(layout), 8);
    auto* controls = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    auto* entry = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "Find in files");
    gtk_box_pack_start(GTK_BOX(controls), entry, TRUE, TRUE, 0);
    auto* chooser = gtk_file_chooser_button_new("Search folder", GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER);
    for (const auto& recent : Preferences::get().history("folder-search", "folders"))
        if (g_file_test(recent.c_str(), G_FILE_TEST_IS_DIR))
            gtk_file_chooser_add_shortcut_folder(GTK_FILE_CHOOSER(chooser), recent.c_str(), nullptr);
    gtk_file_chooser_set_file(GTK_FILE_CHOOSER(chooser), folder, nullptr);
    gtk_entry_set_text(GTK_ENTRY(entry), selection.c_str());
    refreshHistory(entry, "queries");
    gtk_container_add(GTK_CONTAINER(controls), chooser);
    auto* go = gtk_button_new_with_label("Search");
    gtk_container_add(GTK_CONTAINER(controls), go);
    gtk_container_add(GTK_CONTAINER(layout), controls);
    auto* options = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    auto* regex = gtk_check_button_new_with_label("Regex");
    auto* matchCase = gtk_check_button_new_with_label("Match case");
    auto* wholeWord = gtk_check_button_new_with_label("Whole word");
    for (auto* toggle : {regex, matchCase, wholeWord})
        gtk_container_add(GTK_CONTAINER(options), toggle);
    auto* glob = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(glob), "File patterns (e.g. *.cpp;*.h)");
    gtk_widget_set_tooltip_text(glob, "Include files matching this glob, or prefix it with ! to exclude matches.");
    gtk_widget_set_name(glob, "file-pattern");
    refreshHistory(glob, "patterns");
    gtk_box_pack_start(GTK_BOX(options), glob, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(layout), options);
    auto* scope = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    auto* recursive = gtk_check_button_new_with_label("Search subfolders");
    gtk_widget_set_name(recursive, "search-subfolders");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(recursive), TRUE);
    auto* filenames = gtk_check_button_new_with_label("Find files by name");
    gtk_widget_set_name(filenames, "filenames-only");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(filenames), namesOnly);
    for (auto* toggle : {recursive, filenames}) gtk_container_add(GTK_CONTAINER(scope), toggle);
    auto* exclusions = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(exclusions), "Excluded folders");
    gtk_widget_set_tooltip_text(exclusions, "Folder names separated by semicolons");
    gtk_widget_set_name(exclusions, "excluded-folders");
    gtk_entry_set_text(GTK_ENTRY(exclusions), Preferences::get().excludedSearchFolders().c_str());
    gtk_box_pack_start(GTK_BOX(scope), exclusions, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(layout), scope);
    for (auto* widget : {entry, regex, matchCase, wholeWord})
        g_object_bind_property(filenames, "active", widget, "sensitive",
                               static_cast<GBindingFlags>(G_BINDING_SYNC_CREATE | G_BINDING_INVERT_BOOLEAN));
    auto* status = gtk_label_new("");
    gtk_widget_set_halign(status, GTK_ALIGN_START);
    gtk_container_add(GTK_CONTAINER(layout), status);
    auto* results = gtk_list_store_new(6, G_TYPE_STRING, G_TYPE_INT, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_INT, G_TYPE_INT);
    auto* list = gtk_tree_view_new_with_model(GTK_TREE_MODEL(results));
    g_object_unref(results);
    const char* titles[] = {"File", "Line", "Text"};
    for (int i = 0; i < 3; ++i)
        gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(list), -1, titles[i],
            gtk_cell_renderer_text_new(), i == 2 ? "markup" : "text", i, nullptr);
    auto* scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_container_add(GTK_CONTAINER(scroll), list);
    gtk_box_pack_start(GTK_BOX(layout), scroll, TRUE, TRUE, 0);
    auto* search = new Search{dialog, entry, chooser, status, results, regex, matchCase, wholeWord, glob, exclusions, recursive, filenames, GTK_TREE_VIEW(list), open};
    g_object_set_data(G_OBJECT(parent), "folder-search-window", search);
    g_object_set_data(G_OBJECT(dialog), "folder-search", search);
    g_signal_connect(dialog, "destroy", G_CALLBACK(+[](GtkWidget* widget, gpointer data) {
        g_object_set_data(G_OBJECT(data), "folder-search-window", nullptr);
        delete static_cast<Search*>(g_object_steal_data(G_OBJECT(widget), "folder-search"));
    }), parent);
    g_signal_connect(go, "clicked", G_CALLBACK(start), search);
    g_signal_connect(exclusions, "activate", G_CALLBACK(start), search);
    g_signal_connect(glob, "activate", G_CALLBACK(start), search);
    g_signal_connect(entry, "activate", G_CALLBACK(start), search);
    g_signal_connect(list, "row-activated", G_CALLBACK(+[](GtkTreeView*, GtkTreePath*, GtkTreeViewColumn*, gpointer dialog) {
        gtk_dialog_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
    }), dialog);
    g_signal_connect(dialog, "response", G_CALLBACK(+[](GtkDialog* dialog, gint response, gpointer data) {
        auto& search = *static_cast<Search*>(data);
        if (response != GTK_RESPONSE_ACCEPT)
        {
            gtk_widget_destroy(GTK_WIDGET(dialog));
            return;
        }
        GtkTreeIter iter;
        auto* selection = gtk_tree_view_get_selection(search.list);
        if (!gtk_tree_selection_get_selected(selection, nullptr, &iter)) return;
        char* path = nullptr;
        int line;
        int column;
        int length;
        auto* model = GTK_TREE_MODEL(search.results);
        gtk_tree_model_get(model, &iter, 3, &path, 1, &line, 4, &column, 5, &length, -1);
        GFile* file = g_file_new_for_path(path);
        g_free(path);
        GdkModifierType modifiers{};
        gtk_get_current_event_state(&modifiers);
        bool close = gtk_tree_model_iter_n_children(model, nullptr) == 1 || (modifiers & GDK_SHIFT_MASK);
        auto* parent = gtk_window_get_transient_for(GTK_WINDOW(dialog));
        auto* app = gtk_window_get_application(parent);
        auto openMatch = search.open;
        if (close) gtk_widget_destroy(GTK_WIDGET(dialog));
        openMatch(app, file, line, column, length);
        g_object_unref(file);
    }), search);
    gtk_widget_show_all(dialog);
    gtk_widget_grab_focus(namesOnly ? glob : entry);
}
