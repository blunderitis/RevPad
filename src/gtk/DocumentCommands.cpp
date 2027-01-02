#include "EditorTab.h"
#include "Application.h"
#include "SchemeConsole.h"
#include "../Indentation.h"
#include "LauncherWait.h"
#include "../AutoBraces.h"
#include "Appearance.h"
#include "SpellCheck.h"
#include "SnippetConfig.h"
#include "StyleConfig.h"
#include "Theme.h"
#include <cmath>
#include "../WrapSettings.h"
#include "Launch.h"
#include "../Review/Functions.h"
#include "../Review/Work.h"
#include "../Review/Editor.h"
#include "Workspace.h"
#include "FolderSearch.h"
#include "DocumentFile.h"
#include "RegexCapture.h"
#include "Functions.h"
#include "SessionUndo.h"
#include "ClangLookup.h"
#include "../ClangProtocol.h"
#include "CodeReview.h"
#include "DependencyView.h"
#include "EditCommands.h"
#include "EditorMenu.h"
#include "SortLines.h"
#include "Ribbon.h"
#include "UserShortcuts.h"
#include "TabSwitcher.h"
#include "ChoiceList.h"
#include "Preferences.h"
#include "FileCommands.h"
#include "ClipboardHistory.h"
#include "FormattedClipboard.h"
#include "Print.h"
#include "Peek.h"

namespace RevPadGtk
{
void newDocument(GSimpleAction* action, GVariant*, gpointer data)
{
    auto& source = *currentTab(data);
    showWindow(gtk_window_get_application(GTK_WINDOW(source.frame)), nullptr);
    if (!g_str_equal(g_action_get_name(G_ACTION(action)), "new-copy"))
        return;

    auto& copy = *currentTab(data);
    auto& editor = copy.editor;
    auto& original = source.editor;
    auto text = original.StringOfRange({0, original.Length()});
    auto* name = source.file ? g_file_get_basename(source.file) :
        g_strdup(source.recoveredName.empty() ? "Untitled" : source.recoveredName.c_str());
    copy.recoveredName = std::string("Copy of ") + name;
    g_free(name);
    copy.unsavedCopy = true;
    copy.encoding = source.encoding;
    copy.encodingExplicit = copy.indentExplicit = copy.eolExplicit = true;
    copy.languageOverride = source.language;
    editor.SetEOLMode(original.EOLMode());
    editor.SetTabWidth(original.TabWidth());
    editor.SetIndent(original.Indent());
    editor.SetUseTabs(original.UseTabs());
    editor.SetUndoCollection(false);
    editor.AddText(text.size(), text.data());
    editor.SetUndoCollection(true);
    editor.EmptyUndoBuffer();
    editor.SetSavePoint();
    setFileLanguage(copy);
    editor.SetSel(original.Anchor(), original.CurrentPos());
    editor.SetFirstVisibleLine(original.FirstVisibleLine());
    editor.SetXOffset(original.XOffset());
    updateTitle(copy);
    updatePosition(copy);
    syncViewActions(copy);
    scheduleDraft(copy);
}

void goToLine(GSimpleAction*, GVariant*, gpointer data)
{
    auto& window = *currentTab(data);
    auto* dialog = gtk_dialog_new_with_buttons("Go to Line", GTK_WINDOW(window.frame), GTK_DIALOG_MODAL,
        "_Cancel", GTK_RESPONSE_CANCEL, "_Go", GTK_RESPONSE_ACCEPT, nullptr);
    auto* line = gtk_spin_button_new_with_range(1, window.editor.LineCount(), 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(line), window.editor.LineFromPosition(window.editor.CurrentPos()) + 1);
    gtk_entry_set_activates_default(GTK_ENTRY(line), TRUE);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
    auto* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(row), 12);
    auto range = "_Line (1–" + std::to_string(window.editor.LineCount()) + ")";
    auto* label = gtk_label_new_with_mnemonic(range.c_str());
    gtk_label_set_mnemonic_widget(GTK_LABEL(label), line);
    gtk_box_pack_start(GTK_BOX(row), label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), line, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), row);
    gtk_widget_show_all(row);
    gtk_editable_select_region(GTK_EDITABLE(line), 0, -1);
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
    {
        gtk_spin_button_update(GTK_SPIN_BUTTON(line));
        auto target = static_cast<Scintilla::Line>(gtk_spin_button_get_value(GTK_SPIN_BUTTON(line)));
        auto from = location(window);
        revealPosition(window.editor, window.editor.PositionFromLine(std::min(target, window.editor.LineCount()) - 1));
        trail(window.frame).record(std::move(from), location(window));
    }
    gtk_widget_destroy(dialog);
    gtk_widget_grab_focus(window.widget);
}

void setChooserFolder(GtkFileChooser* chooser, EditorTab& tab)
{
    auto* parent = tab.file ? g_file_get_parent(tab.file) : nullptr;
    auto* folder = parent ? parent : workspaceFolder(workspacePane(tab.frame));
    if (folder)
        gtk_file_chooser_set_current_folder_file(chooser, folder, nullptr);
    g_clear_object(&parent);
}

void chooseFile(GSimpleAction*, GVariant*, gpointer data)
{
    auto& window = *currentTab(data);
    auto* dialog = gtk_file_chooser_dialog_new("Open file", GTK_WINDOW(window.frame),
        GTK_FILE_CHOOSER_ACTION_OPEN, "_Cancel", GTK_RESPONSE_CANCEL, "_Open", GTK_RESPONSE_ACCEPT, nullptr);
    setChooserFolder(GTK_FILE_CHOOSER(dialog), window);
    gtk_file_chooser_set_select_multiple(GTK_FILE_CHOOSER(dialog), TRUE);
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
    {
        auto* files = gtk_file_chooser_get_files(GTK_FILE_CHOOSER(dialog));
        for (auto* node = files; node; node = node->next)
            showWindow(gtk_window_get_application(GTK_WINDOW(window.frame)), G_FILE(node->data));
        g_slist_free_full(files, g_object_unref);
    }
    gtk_widget_destroy(dialog);
}

bool saveDocument(EditorTab& window, bool saveAs, bool automatic = false)
{
    if (window.saving) return false;
    window.saving = true;
    struct Reset { bool& saving; ~Reset() { saving = false; } } reset{window.saving};
    GFile* destination = nullptr;
    if (saveAs || window.needsSaveAs || !window.file)
    {
        auto* dialog = gtk_file_chooser_dialog_new("Save As", GTK_WINDOW(window.frame),
            GTK_FILE_CHOOSER_ACTION_SAVE, "_Cancel", GTK_RESPONSE_CANCEL, "_Save", GTK_RESPONSE_ACCEPT, nullptr);
        auto* chooser = GTK_FILE_CHOOSER(dialog);
        gtk_file_chooser_set_do_overwrite_confirmation(chooser, TRUE);
        if (window.needsSaveAs)
        {
            auto* parent = g_file_get_parent(window.file);
            if (parent) gtk_file_chooser_set_current_folder_file(chooser, parent, nullptr);
            g_clear_object(&parent);
            auto* name = g_file_get_basename(window.file);
            gtk_file_chooser_set_current_name(chooser, name);
            g_free(name);
        }
        else if (window.file)
            gtk_file_chooser_set_file(chooser, window.file, nullptr);
        else
            setChooserFolder(chooser, window);
        if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
            destination = gtk_file_chooser_get_file(chooser);
        gtk_widget_destroy(dialog);
        if (!destination)
            return false;
    }
    else
        destination = G_FILE(g_object_ref(window.file));

    auto* book = notebook(window.frame);
    for (int i = 0; i < gtk_notebook_get_n_pages(book); ++i)
    {
        auto* other = tabAt(book, i);
        if (other != &window && other->file && g_file_equal(other->file, destination))
        {
            auto* dialog = gtk_message_dialog_new(GTK_WINDOW(window.frame), GTK_DIALOG_MODAL, GTK_MESSAGE_INFO,
                GTK_BUTTONS_CLOSE, "That file is already open in another tab.");
            gtk_dialog_run(GTK_DIALOG(dialog));
            gtk_widget_destroy(dialog);
            g_object_unref(destination);
            return false;
        }
    }
    const auto length = window.editor.Length();
    std::string contents(length + 1, '\0');
    window.editor.GetText(length + 1, contents.data());
    GError* error = nullptr;
    gchar* newEtag = nullptr;
    const bool checkRevision = !saveAs && !window.needsSaveAs && window.file && g_file_equal(destination, window.file);
    contents.resize(length);
    auto rules = fileRules(destination);
    if (window.indentExplicit)
    {
        rules.tabWidth = window.editor.TabWidth();
        rules.indent = window.editor.Indent();
        rules.useTabs = window.editor.UseTabs();
    }
    if (window.eolExplicit)
        rules.eol = window.editor.EOLMode();
    auto edits = prepareSave(contents, rules, rules.eol.value_or(window.editor.EOLMode()), window.editor);
    auto outputEncoding = (!window.file || window.needsSaveAs) && !window.encodingExplicit && rules.encoding ?
        *rules.encoding : window.encoding;
    if (!encodeFile(contents, outputEncoding, &error) ||
        !writeDocumentBytes(destination, contents, checkRevision ? window.etag : nullptr,
                            checkRevision ? std::string_view(window.digest) : std::string_view{}, automatic, &newEtag, &error))
    {
        if (automatic)
        {
            window.autoSaveError = error->message;
            updatePosition(window);
        }
        else
        {
            auto* dialog = gtk_message_dialog_new(GTK_WINDOW(window.frame), GTK_DIALOG_MODAL,
                GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "Could not save the file: %s", error->message);
            gtk_dialog_run(GTK_DIALOG(dialog));
            gtk_widget_destroy(dialog);
        }
        g_error_free(error);
        g_object_unref(destination);
        return false;
    }
    const bool renamed = !window.file || !g_file_equal(destination, window.file);
    g_clear_object(&window.file);
    window.file = destination;
    g_free(window.etag);
    window.etag = newEtag;
    bool protectedTab = window.editor.ReadOnly();
    window.editor.SetReadOnly(false);
    edits.apply(window.editor);
    window.editor.SetReadOnly(protectedTab);
    window.autoSaveError.clear();
    window.unsavedCopy = false;
    window.needsSaveAs = false;
    window.encoding = window.savedEncoding = outputEncoding;
    if (window.encodingExplicit || window.reloadEncoding)
        window.reloadEncoding = outputEncoding;
    window.digest = contentDigest(contents);
    window.watch->reset(window.file, window.etag, window.digest);
    if (renamed)
    {
        if (window.languageOverride) Preferences::get().setSyntaxLanguage(window.file, window.languageOverride);
        else loadSyntaxOverride(window);
        setFileLanguage(window);
        if (currentTab(window.frame) == &window)
            syncViewActions(window);
        applyIndentSettings(window.editor, rules);
        window.git->setFile(window.file, window.reloadEncoding);
    }
    else
        window.git->refresh(true);
    window.editor.SetSavePoint();
    if (auto* saved = g_file_get_path(window.file))
    {
        try { Review::saveNotePositions(window.editor, workspaceReview(workspacePane(window.frame)), saved); }
        catch (const std::exception& e) { g_warning("Review notes: %s", e.what()); }
        g_free(saved);
    }
    refreshWorkspaceStatus(workspacePane(window.frame));
    Preferences::get().remember("files", window.file);
    Preferences::get().setBookmarks(window.file, bookmarkLines(window.editor));
    window.recoveredName.clear();
    snapshot(window);
    updateTitle(window);
    return true;
}

void autoSave(EditorTab& tab)
{
    if (tab.file && !tab.needsSaveAs && !tab.closing && !tab.saving && tab.modified() &&
        Preferences::get().flag("auto-save", false) && !gtk_widget_in_destruction(tab.frame))
        saveDocument(tab, false, true);
}

void save(GSimpleAction* action, GVariant*, gpointer data)
{
    saveDocument(*currentTab(data), g_str_equal(g_action_get_name(G_ACTION(action)), "save-as"));
}

void syncLaunchActions(GtkWidget* frame)
{
    auto commands = Preferences::get().launchCommands();
    for (size_t i = 0; i < commands.size(); ++i)
    {
        auto name = "launch-" + std::to_string(i);
        auto* action = g_action_map_lookup_action(G_ACTION_MAP(frame), name.c_str());
        g_simple_action_set_enabled(G_SIMPLE_ACTION(action), !commands[i].command.empty());
    }
}

void launchAction(GSimpleAction* action, GVariant*, gpointer data)
{
    auto* frame = GTK_WIDGET(data);
    auto name = std::string(g_action_get_name(G_ACTION(action)));
    if (name == "configure-launch")
    {
        configureLaunchers(GTK_WINDOW(frame));
        syncLaunchActions(frame);
        return;
    }
    auto& tab = *currentTab(data);
    std::string command;
    if (g_ascii_isdigit(name.back()))
    {
        command = Preferences::get().launchCommands()[name.back() - '0'].command;
        if (command.empty())
            return;
        bool needsFile = command.find("$(TAB_PATH)") != command.npos || command.find("$(TAB_EXT)") != command.npos ||
                         command.find("$(TAB_NAME)") != command.npos;
        if (needsFile && (!tab.file || tab.modified()) && !saveDocument(tab, false))
            return;
    }
    auto* path = tab.file ? g_file_get_path(tab.file) : nullptr;
    auto* workspace = workspaceFolder(workspacePane(frame));
    auto* root = workspace ? g_file_get_path(workspace) : nullptr;
    std::filesystem::path file = path ? path : "";
    std::filesystem::path directory = file.parent_path();
    if (directory.empty())
    {
        std::error_code ec;
        directory = root ? std::filesystem::path(root) : std::filesystem::current_path(ec);
        if (ec) directory = g_get_home_dir();
    }
    g_free(path);
    g_free(root);
    launchTool(GTK_WINDOW(frame), name, command, file, directory, tab.editor);
}

void saveAll(GSimpleAction*, GVariant*, gpointer data)
{
    auto* book = notebook(GTK_WIDGET(data));
    int active = gtk_notebook_get_current_page(book);
    for (int i = 0; i < gtk_notebook_get_n_pages(book); ++i)
    {
        auto* tab = tabAt(book, i);
        if (!tab->modified())
            continue;
        gtk_notebook_set_current_page(book, i);
        if (!saveDocument(*tab, false))
            return;
    }
    gtk_notebook_set_current_page(book, active);
}

bool reloadBuffer(EditorTab& tab, std::optional<Encoding> hint, bool following)
{
    std::string text;
    Encoding encoding;
    gchar* tag = nullptr;
    GError* error = nullptr;
    std::string digest;
    if (!loadText(tab.file, text, encoding, &tag, &error, &digest, hint))
    {
        if (following)
        {
            g_clear_error(&error);
            g_free(tag);
            return false;
        }
        auto* dialog = gtk_message_dialog_new(GTK_WINDOW(tab.frame), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR,
            GTK_BUTTONS_CLOSE, "%s", error->message);
        gtk_dialog_run(GTK_DIALOG(dialog));
        gtk_widget_destroy(dialog);
        g_error_free(error);
        g_free(tag);
        return false;
    }
    auto caret = tab.editor.CurrentPos();
    auto marks = bookmarkLines(tab.editor);
    bool protectedTab = tab.editor.ReadOnly();
    tab.editor.SetReadOnly(false);
    auto length = static_cast<size_t>(tab.editor.Length());
    bool append = following && text.starts_with(std::string_view(static_cast<const char*>(tab.editor.CharacterPointer()), length));
    if (append)
        tab.editor.AppendText(text.size() - length, text.data() + length);
    else
    {
        tab.editor.ClearAll();
        tab.editor.AddText(text.size(), text.data());
    }
    if (!append || length == 0)
        setFileLanguage(tab);
    tab.editor.SetEOLMode(detectEndOfLine(text));
    applyIndentSettings(tab.editor, fileRules(tab.file));
    tab.editor.EmptyUndoBuffer();
    tab.editor.SetSavePoint();
    tab.editor.GotoPos(following ? tab.editor.Length() : std::min(caret, tab.editor.Length()));
    if (following)
        tab.editor.ScrollCaret();
    if (!append)
        restoreBookmarks(tab.editor, marks);
    tab.editor.SetReadOnly(protectedTab);
    g_free(tab.etag);
    tab.etag = tag;
    tab.encoding = tab.savedEncoding = encoding;
    tab.unsavedCopy = tab.needsSaveAs = false;
    updateTitle(tab);
    tab.reloadEncoding = hint;
    tab.indentExplicit = false;
    tab.eolExplicit = false;
    tab.digest = std::move(digest);
    tab.watch->reset(tab.file, tab.etag, tab.digest);
    tab.git->setFile(tab.file, hint);
    snapshot(tab);
    return true;
}

void reload(GSimpleAction* action, GVariant*, gpointer data)
{
    auto& tab = *currentTab(data);
    if (!tab.file)
        return;
    auto hint = tab.reloadEncoding;
    if (action && g_str_equal(g_action_get_name(G_ACTION(action)), "reload-as"))
    {
        auto* dialog = gtk_dialog_new_with_buttons("Reload with Encoding", GTK_WINDOW(tab.frame), GTK_DIALOG_MODAL,
            "_Cancel", GTK_RESPONSE_CANCEL, "_Reload", GTK_RESPONSE_ACCEPT, nullptr);
        auto* choices = gtk_combo_box_text_new();
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(choices), "Automatic (detect encoding)");
        const auto& encodings = availableEncodings(true);
        int selected = 0;
        for (size_t i = 0; i < std::size(encodings); ++i)
        {
            gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(choices), encodingName(encodings[i]));
            if (hint == encodings[i])
                selected = i + 1;
        }
        gtk_combo_box_set_active(GTK_COMBO_BOX(choices), selected);
        gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), choices);
        gtk_widget_show_all(dialog);
        auto response = gtk_dialog_run(GTK_DIALOG(dialog));
        selected = gtk_combo_box_get_active(GTK_COMBO_BOX(choices));
        gtk_widget_destroy(dialog);
        if (response != GTK_RESPONSE_ACCEPT)
            return;
        hint = selected > 0 ? std::optional(encodings[selected - 1]) : std::nullopt;
    }
    if (tab.modified())
    {
        auto* dialog = gtk_message_dialog_new(GTK_WINDOW(tab.frame), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION,
            GTK_BUTTONS_NONE, "Discard local edits and reload this tab from disk?");
        gtk_dialog_add_buttons(GTK_DIALOG(dialog), "_Cancel", GTK_RESPONSE_CANCEL, "_Reload", GTK_RESPONSE_ACCEPT, nullptr);
        auto response = gtk_dialog_run(GTK_DIALOG(dialog));
        gtk_widget_destroy(dialog);
        if (response != GTK_RESPONSE_ACCEPT)
            return;
    }
    reloadBuffer(tab, hint, tab.following);
}

void recent(GSimpleAction* action, GVariant*, gpointer data)
{
    auto& tab = *currentTab(data);
    bool folders = g_str_equal(g_action_get_name(G_ACTION(action)), "recent-folders");
    auto& prefs = Preferences::get();
    std::vector<RecentItem<std::string>> entries;
    auto* dialog = gtk_dialog_new_with_buttons(folders ? "Recent Folders" : "Open Recent", GTK_WINDOW(tab.frame),
        GTK_DIALOG_MODAL, "_Cancel", GTK_RESPONSE_CANCEL, "_Open", GTK_RESPONSE_ACCEPT, nullptr);
    auto* list = gtk_list_box_new();
    g_signal_connect(list, "style-updated", G_CALLBACK(+[](GtkWidget* list, gpointer) {
        auto* style = gtk_widget_get_style_context(list);
        if (editorUsesDarkTheme())
            gtk_style_context_add_class(style, "revpad-dark-recents");
        else
            gtk_style_context_remove_class(style, "revpad-dark-recents");
    }), nullptr);
    auto* scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_container_add(GTK_CONTAINER(scroll), list);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), scroll, TRUE, TRUE, 0);
    constexpr int pinResponse = 1, clearResponse = 2, removeResponse = 3;
    gtk_dialog_add_button(GTK_DIALOG(dialog), "Toggle _Pin", pinResponse);
    gtk_dialog_add_button(GTK_DIALOG(dialog), "_Remove from List", removeResponse);
    gtk_dialog_add_button(GTK_DIALOG(dialog), "_Clear List", clearResponse);
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_BROWSE);
    gtk_list_box_set_header_func(GTK_LIST_BOX(list), +[](GtkListBoxRow* row, GtkListBoxRow* before, gpointer) {
        auto group = g_object_get_data(G_OBJECT(row), "recent-group");
        if (before && group == g_object_get_data(G_OBJECT(before), "recent-group"))
        {
            gtk_list_box_row_set_header(row, nullptr);
            return;
        }
        auto* heading = gtk_label_new(group ? "Folders" : "Files");
        gtk_widget_set_halign(heading, GTK_ALIGN_START);
        gtk_style_context_add_class(gtk_widget_get_style_context(heading), GTK_STYLE_CLASS_TITLE);
        auto* header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_box_pack_start(GTK_BOX(header), heading, FALSE, FALSE, 0);
        auto* divider = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
        gtk_widget_set_valign(divider, GTK_ALIGN_CENTER);
        gtk_box_pack_start(GTK_BOX(header), divider, TRUE, TRUE, 0);
        gtk_widget_show_all(header);
        gtk_list_box_row_set_header(row, header);
    }, nullptr, nullptr);
    auto refresh = [&](const std::string& selected) {
        auto* children = gtk_container_get_children(GTK_CONTAINER(list));
        for (auto* child = children; child; child = child->next)
            gtk_widget_destroy(GTK_WIDGET(child->data));
        g_list_free(children);
        entries = prefs.recentItems(folders);
        int index = 0;
        for (const auto& entry : entries)
        {
            auto* file = g_file_new_for_uri(entry.path.c_str());
            auto* name = g_file_get_parse_name(file);
            auto* label = gtk_label_new((std::string(entry.pinned ? "★  " : "") + name).c_str());
            gtk_widget_set_halign(label, GTK_ALIGN_START);
            auto* row = gtk_list_box_row_new();
            g_object_set_data(G_OBJECT(row), "recent-group", GINT_TO_POINTER(entry.folder));
            gtk_container_add(GTK_CONTAINER(row), label);
            gtk_container_add(GTK_CONTAINER(list), row);
            g_free(name);
            g_object_unref(file);
            auto rowIndex = static_cast<int>(&entry - entries.data());
            if (entry.path == selected)
                index = rowIndex;
        }
        gtk_widget_show_all(list);
        gtk_list_box_select_row(GTK_LIST_BOX(list), gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), index));
        for (int response : {int(GTK_RESPONSE_ACCEPT), pinResponse, clearResponse, removeResponse})
            gtk_dialog_set_response_sensitive(GTK_DIALOG(dialog), response, !entries.empty());
    };
    refresh({});
    gtk_window_set_default_size(GTK_WINDOW(dialog), 540, 320);
    g_signal_connect(list, "row-activated", G_CALLBACK(+[](GtkListBox*, GtkListBoxRow*, gpointer d) {
        gtk_dialog_response(GTK_DIALOG(d), GTK_RESPONSE_ACCEPT);
    }), dialog);
    gtk_widget_show_all(dialog);
    GFile* chosen = nullptr;
    while (true)
    {
        int response = gtk_dialog_run(GTK_DIALOG(dialog));
        auto* row = gtk_list_box_get_selected_row(GTK_LIST_BOX(list));
        if (response == clearResponse)
        {
            prefs.clearRecent("folders");
            if (!folders) prefs.clearRecent("files");
            refresh({});
        }
        else if (row && response == removeResponse)
        {
            auto index = static_cast<size_t>(gtk_list_box_row_get_index(row));
            prefs.forgetRecent(entries[index].folder ? "folders" : "files", entries[index].path);
            std::string next;
            if (index + 1 < entries.size())
                next = entries[index + 1].path;
            else if (index > 0)
                next = entries[index - 1].path;
            refresh(next);
        }
        else if (row && response == pinResponse)
        {
            const auto entry = entries[gtk_list_box_row_get_index(row)];
            prefs.setPinned(entry.folder ? "folders" : "files", entry.path, !entry.pinned);
            refresh(entry.path);
        }
        else
        {
            if (row && response == GTK_RESPONSE_ACCEPT)
            {
                const auto& entry = entries[gtk_list_box_row_get_index(row)];
                chosen = g_file_new_for_uri(entry.path.c_str());
                if (!g_file_query_exists(chosen, nullptr))
                {
                    prefs.forgetRecent(entry.folder ? "folders" : "files", entry.path);
                    g_clear_object(&chosen);
                    refresh({});
                    continue;
                }
            }
            break;
        }
    }
    gtk_widget_destroy(dialog);
    if (chosen)
    {
        showWindow(gtk_window_get_application(GTK_WINDOW(tab.frame)), chosen);
        g_object_unref(chosen);
    }
}

bool cancelClose(EditorTab& window)
{
    window.keepDraft = false;
    autoSave(window);
    if (!window.modified())
        return FALSE;
    auto* dialog = gtk_message_dialog_new(GTK_WINDOW(window.frame), GTK_DIALOG_MODAL,
        GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "Save changes to %s before closing?", gtk_label_get_text(GTK_LABEL(window.tabLabel)));
    gtk_dialog_add_buttons(GTK_DIALOG(dialog), "_Discard", GTK_RESPONSE_NO, "_Keep Draft", GTK_RESPONSE_APPLY, "_Cancel", GTK_RESPONSE_CANCEL,
        "_Save", GTK_RESPONSE_YES, nullptr);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_YES);
    auto response = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    if (response == GTK_RESPONSE_APPLY)
    {
        window.keepDraft = snapshot(window);
        return !window.keepDraft;
    }
    return !(response == GTK_RESPONSE_NO || (response == GTK_RESPONSE_YES && saveDocument(window, false)));
}

bool finishClose(EditorTab& tab)
{
    if (tab.file)
        Preferences::get().setBookmarks(tab.file, bookmarkLines(tab.editor));
    if (tab.keepDraft)
        return true;
    GError* error = nullptr;
    if (removeDraft(tab.draftPath, &error))
        return true;
    tab.draftError = error->message;
    g_error_free(error);
    updatePosition(tab);
    return false;
}

ClosedTabs& closedTabs(GtkWidget* frame)
{
    return *static_cast<ClosedTabs*>(g_object_get_data(G_OBJECT(frame), "closed-tabs"));
}

void syncReopen(GtkWidget* frame)
{
    auto* action = g_action_map_lookup_action(G_ACTION_MAP(frame), "reopen");
    g_simple_action_set_enabled(G_SIMPLE_ACTION(action), !closedTabs(frame).empty());
}

void reopen(GSimpleAction*, GVariant*, gpointer data)
{
    auto* frame = GTK_WIDGET(data);
    auto& closed = closedTabs(frame);
    if (closed.empty())
        return;
    const auto entry = closed.back();
    auto* app = gtk_window_get_application(GTK_WINDOW(frame));
    std::optional<Draft> draft;
    if (!entry.draftPath.empty())
    {
        draft = readDraft(entry.draftPath, true);
        if (!draft)
        {
            auto* dialog = gtk_message_dialog_new(GTK_WINDOW(frame), GTK_DIALOG_MODAL,
                GTK_MESSAGE_WARNING, GTK_BUTTONS_CLOSE, "The draft is unavailable. Try reopening it later.");
            gtk_dialog_run(GTK_DIALOG(dialog));
            gtk_widget_destroy(dialog);
            return;
        }
    }
    auto* file = entry.uri.empty() ? nullptr : g_file_new_for_uri(entry.uri.c_str());
    if (draft) openDocument(app, file, &*draft);
    else if (file) showWindow(app, file);
    auto* tab = currentTab(frame);
    if (tab && !closed.empty() && closed.back() == entry &&
        (draft ? tab->draftPath == entry.draftPath : file && tab->file && g_file_equal(file, tab->file)))
    {
        closed.pop_back();
        syncReopen(frame);
        auto length = tab->editor.Length();
        tab->editor.SetSel(std::min(entry.anchor, length), std::min(entry.caret, length));
        tab->editor.SetFirstVisibleLine(entry.firstVisible);
    }
    g_clear_object(&file);
}

void removeTab(EditorTab& tab, bool remember)
{
    tab.closing = true;
    auto* book = notebook(tab.frame);
    if (gtk_notebook_get_n_pages(book) == 1)
    {
        g_object_set_data(G_OBJECT(book), "untitled-count", nullptr);
        showWindow(gtk_window_get_application(GTK_WINDOW(tab.frame)), nullptr);
    }
    if (remember || tab.keepDraft)
    {
        auto& closed = closedTabs(tab.frame);
        closed.push_back({location(tab).uri, tab.keepDraft ? tab.draftPath : "", tab.editor.Anchor(),
                          tab.editor.CurrentPos(), tab.editor.FirstVisibleLine()});
        syncReopen(tab.frame);
    }
    gtk_widget_destroy(tab.page);
}

bool closeTab(EditorTab& tab)
{
    if (gtk_notebook_get_n_pages(notebook(tab.frame)) == 1 && !tab.file && !tab.modified() &&
        tab.draftPath.empty() && tab.waiters.empty() && tab.editor.Length() == 0 &&
        !tab.editor.CanUndo() && !tab.editor.CanRedo())
        return true;
    if (cancelClose(tab) || !finishClose(tab))
        return false;
    removeTab(tab, tab.file != nullptr);
    return true;
}

void deleteFile(GSimpleAction*, GVariant*, gpointer data)
{
    auto& tab = *currentTab(data);
    if (!tab.file || tab.needsSaveAs || tab.saving || tab.closing) return;
    std::unique_ptr<GFile, decltype(&g_object_unref)> confirmed(G_FILE(g_object_ref(tab.file)), g_object_unref);
    auto* parent = GTK_WINDOW(tab.frame);
    auto* name = g_file_get_parse_name(confirmed.get());
    auto* dialog = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION,
        GTK_BUTTONS_NONE, "Move %s to the Trash?", name);
    g_free(name);
    gtk_dialog_add_buttons(GTK_DIALOG(dialog), "_Cancel", GTK_RESPONSE_CANCEL, "_Move to Trash", GTK_RESPONSE_ACCEPT, nullptr);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
    auto response = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    auto sameTarget = [&] {
        return currentTab(data) == &tab && !tab.closing && tab.file && !tab.needsSaveAs &&
               g_file_equal(confirmed.get(), tab.file);
    };
    if (response != GTK_RESPONSE_ACCEPT || !sameTarget() || cancelClose(tab) || !sameTarget())
        return;
    GError* error = nullptr;
    if (!g_file_trash(confirmed.get(), nullptr, &error))
    {
        tab.keepDraft = false;
        dialog = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE,
            "%s", error->message);
        g_error_free(error);
        gtk_dialog_run(GTK_DIALOG(dialog));
        gtk_widget_destroy(dialog);
        return;
    }
    auto uri = location(tab).uri;
    Preferences::get().forgetRecent("files", uri);
    auto& closed = closedTabs(tab.frame);
    std::erase_if(closed, [&](const ClosedTab& entry) { return entry.uri == uri && entry.draftPath.empty(); });
    syncReopen(tab.frame);
    if (finishClose(tab))
        removeTab(tab, false);
}

void closeOtherTabs(EditorTab& keep)
{
    auto* book = notebook(keep.frame);
    for (int i = gtk_notebook_get_n_pages(book) - 1; i >= 0; --i)
    {
        auto* tab = tabAt(book, i);
        if (tab == &keep)
            continue;
        gtk_notebook_set_current_page(book, i);
        if (!closeTab(*tab))
            return;
    }
}

void selectOpenTab(GtkWindow* parent, GtkNotebook* book)
{
    std::vector<ChoiceRow> rows;
    auto* pages = g_ptr_array_new_with_free_func(g_object_unref);
    for (int i = 0; i < gtk_notebook_get_n_pages(book); ++i)
    {
        auto* tab = tabAt(book, i);
        char* path = tab->file ? g_file_get_parse_name(tab->file) : nullptr;
        rows.push_back({gtk_label_get_text(GTK_LABEL(tab->tabLabel)), path ? path : ""});
        g_free(path);
        g_ptr_array_add(pages, g_object_ref(tab->page));
    }
    int selected = chooseRow(parent, "Open Tabs", "Find an open document", "_Switch", rows,
                             gtk_notebook_get_current_page(book));
    if (selected >= 0)
    {
        int page = gtk_notebook_page_num(book, GTK_WIDGET(g_ptr_array_index(pages, selected)));
        if (page >= 0)
            gtk_notebook_set_current_page(book, page);
    }
    g_ptr_array_unref(pages);
}

void tabCommand(GSimpleAction* action, GVariant* parameter, gpointer data)
{
    auto* book = notebook(GTK_WIDGET(data));
    std::string_view command = g_action_get_name(G_ACTION(action));
    if (command == "select-tab")
    {
        int number = g_variant_get_int32(parameter);
        int count = gtk_notebook_get_n_pages(book);
        if (number == 9 || (number >= 1 && number <= count))
            gtk_notebook_set_current_page(book, number == 9 ? count - 1 : number - 1);
    }
    else if (command == "close")
        closeTab(*currentTab(data));
    else if (command == "tab-list")
        selectOpenTab(GTK_WINDOW(data), book);
    else if (command == "close-all")
    {
        for (int remaining = gtk_notebook_get_n_pages(book); remaining > 0; --remaining)
        {
            auto* tab = currentTab(data);
            if (!closeTab(*tab))
                break;
        }
    }
    else if (command == "close-others")
        closeOtherTabs(*currentTab(data));
    else
    {
        int count = gtk_notebook_get_n_pages(book);
        int delta = g_str_equal(g_action_get_name(G_ACTION(action)), "previous-tab") ? -1 : 1;
        gtk_notebook_set_current_page(book, (gtk_notebook_get_current_page(book) + count + delta) % count);
    }
}

std::string sessionId(EditorTab& tab)
{
    if (!tab.draftPath.empty() && (tab.keepDraft || tab.modified()))
        return "revpad-draft:" + tab.draftPath;
    return location(tab).uri;
}

bool saveSession(GtkWidget* frame, EditorTab* selected, bool quitting)
{
    EditorSession session;
    if (auto* folder = workspaceFolder(workspacePane(frame)))
    {
        auto* uri = g_file_get_uri(folder);
        session.folder = uri;
        g_free(uri);
    }
    auto* book = notebook(frame);
    for (int i = 0; i < gtk_notebook_get_n_pages(book); ++i)
    {
        auto& tab = *tabAt(book, i);
        auto uri = location(tab).uri;
        const bool hasDraft = tab.keepDraft || (!quitting && tab.modified() && !tab.draftPath.empty());
        if (uri.empty() && !hasDraft) continue;
        if (&tab == selected)
            session.active = hasDraft ? sessionId(tab) : uri;
        auto& editor = tab.editor;
        SessionFile file{std::move(uri), editor.Anchor(), editor.CurrentPos(), editor.FirstVisibleLine(),
                         static_cast<int>(editor.SelectionMode()), editor.ScrollWidth(), editor.XOffset()};
        if (tab.keepDraft || !tab.modified()) file.undoHistory = sessionUndoHistory(editor);
        if (hasDraft) file.draftPath = tab.draftPath;
        for (auto line = editor.ContractedFoldNext(0); line >= 0; line = editor.ContractedFoldNext(line + 1))
            file.folds.push_back(line);
        session.files.push_back(std::move(file));
    }
    return Preferences::get().setSession(session);
}

static gboolean saveOpenTabs(gpointer window)
{
    auto* frame = GTK_WIDGET(window);
    g_object_set_data(G_OBJECT(frame), "session-timer", nullptr);
    if (Preferences::get().flag("restore-on-start", true) && currentTab(frame))
        saveSession(frame, currentTab(frame));
    return G_SOURCE_REMOVE;
}

void queueSessionSave(GtkNotebook*, GtkWidget*, guint, gpointer frame)
{
    if (g_object_get_data(G_OBJECT(frame), "session-timer")) return;
    const auto timer = g_timeout_add_seconds(2, saveOpenTabs, frame);
    g_object_set_data(G_OBJECT(frame), "session-timer", GUINT_TO_POINTER(timer));
}

void cancelSessionSave(GtkWidget* frame, gpointer)
{
    auto timer = GPOINTER_TO_UINT(g_object_steal_data(G_OBJECT(frame), "session-timer"));
    if (timer) g_source_remove(timer);
}

void restoreSessionView(Scintilla::ScintillaCall& editor, const SessionFile& entry)
{
    if (!entry.folds.empty())
    {
        editor.Colourise(0, -1);
        for (auto line : entry.folds)
            if (line >= 0 && line < editor.LineCount() &&
                (editor.FoldLevel(line) & Scintilla::FoldLevel::HeaderFlag) != Scintilla::FoldLevel::None)
                editor.FoldLine(line, Scintilla::FoldAction::Contract);
    }
    editor.SetSelectionMode(static_cast<Scintilla::SelectionMode>(std::clamp(entry.selectionMode, 0, 3)));
    editor.SetAnchor(std::clamp<Scintilla::Position>(entry.anchor, 0, editor.Length()));
    editor.SetCurrentPos(std::clamp<Scintilla::Position>(entry.caret, 0, editor.Length()));
    editor.Cancel();
    if (entry.scrollWidth > 0 && editor.WrapMode() == Scintilla::Wrap::None)
    {
        editor.SetScrollWidth(entry.scrollWidth);
        editor.SetXOffset(std::max(0, entry.xOffset));
    }
    editor.SetFirstVisibleLine(std::max<gint64>(entry.firstVisible, 0));
}

void loadSession(GtkApplication* app, bool restoreFolder)
{
    auto session = Preferences::get().session();
    GtkWidget* placeholder = nullptr;
    if (auto* existing = gtk_application_get_active_window(app))
    {
        auto* book = notebook(GTK_WIDGET(existing));
        auto* tab = currentTab(existing);
        if (gtk_notebook_get_n_pages(book) == 1 && tab && !tab->file && !tab->modified() &&
            tab->draftPath.empty() && tab->editor.Length() == 0)
            placeholder = tab->page;
    }
    // Opening the files first avoids an extra blank tab when a workspace is restored.
    std::vector<GtkWidget*> documents;
    GtkWidget* activePage = nullptr;
    for (const auto& entry : session.files)
    {
        bool recovered = false;
        if (!entry.draftPath.empty())
        {
            if (auto* frame = gtk_application_get_active_window(app))
            {
                auto* book = notebook(GTK_WIDGET(frame));
                for (int i = 0; i < gtk_notebook_get_n_pages(book); ++i)
                {
                    auto* tab = tabAt(book, i);
                    if (tab->draftPath != entry.draftPath) continue;
                    recovered = true;
                    if (session.active == sessionId(*tab)) activePage = tab->page;
                    documents.push_back(tab->page);
                    restoreSessionView(tab->editor, entry);
                    break;
                }
            }
        }
        if (recovered || entry.uri.empty()) continue;
        auto* file = g_file_new_for_uri(entry.uri.c_str());
        if (g_file_query_file_type(file, G_FILE_QUERY_INFO_NONE, nullptr) == G_FILE_TYPE_REGULAR)
        {
            showWindow(app, file);
            auto* frame = gtk_application_get_active_window(app);
            auto* tab = frame ? currentTab(frame) : nullptr;
            if (tab && tab->file && g_file_equal(file, tab->file))
            {
                documents.push_back(tab->page);
                if (session.active == entry.uri || (!entry.draftPath.empty() && session.active == "revpad-draft:" + entry.draftPath))
                    activePage = tab->page;
                if (!tab->modified())
                {
                    if (!tab->editor.CanUndo() && !tab->editor.CanRedo() && restoreSessionUndo(tab->editor, entry.undoHistory))
                        syncHistory(*tab);
                    restoreSessionView(tab->editor, entry);
                }
            }
        }
        g_object_unref(file);
    }
    if (restoreFolder && !session.folder.empty())
    {
        auto* folder = g_file_new_for_uri(session.folder.c_str());
        if (g_file_query_file_type(folder, G_FILE_QUERY_INFO_NONE, nullptr) == G_FILE_TYPE_DIRECTORY)
            showWindow(app, folder);
        g_object_unref(folder);
    }
    if (auto* frame = gtk_application_get_active_window(app))
    {
        auto* book = notebook(GTK_WIDGET(frame));
        if (placeholder && gtk_notebook_get_n_pages(book) > 1)
            gtk_widget_destroy(placeholder);
        if (documents.size() == static_cast<size_t>(gtk_notebook_get_n_pages(book)))
            for (size_t i = 0; i < documents.size(); ++i)
                gtk_notebook_reorder_child(book, documents[i], i);
        if (activePage)
            gtk_notebook_set_current_page(book, gtk_notebook_page_num(book, activePage));
    }
}

void sessionCommand(GSimpleAction* action, GVariant*, gpointer data)
{
    auto* frame = GTK_WIDGET(data);
    if (g_str_equal(g_action_get_name(G_ACTION(action)), "restore-session"))
        loadSession(gtk_window_get_application(GTK_WINDOW(frame)));
    else
    {
        const auto* key = g_action_get_name(G_ACTION(action));
        bool enabled = !Preferences::get().flag(key, true);
        Preferences::get().setFlag(key, enabled);
        g_simple_action_set_state(action, g_variant_new_boolean(enabled));
    }
}

gboolean closeWindow(GtkWidget* frame, GdkEvent*, gpointer)
{
    auto* selected = currentTab(frame);
    auto* book = notebook(frame);
    for (int i = 0; i < gtk_notebook_get_n_pages(book); ++i)
    {
        auto* tab = tabAt(book, i);
        if (tab->modified())
        {
            autoSave(*tab);
            if (!tab->modified()) continue;
            if ((!tab->file || Preferences::get().flag("save-session-drafts", true)) && snapshot(*tab))
            {
                tab->keepDraft = true;
                continue;
            }
            gtk_notebook_set_current_page(book, i);
            if (cancelClose(*tab))
                return TRUE;
        }
    }
    auto& prefs = Preferences::get();
    auto* normal = static_cast<GdkRectangle*>(g_object_get_data(G_OBJECT(frame), "normal-size"));
    prefs.setNumber("window-width", normal->width);
    prefs.setNumber("window-height", normal->height);
    prefs.setFlag("maximized", gtk_window_is_maximized(GTK_WINDOW(frame)));
    auto* workspace = workspacePane(frame);
    if (gtk_widget_get_visible(workspace))
        prefs.setNumber("workspace-width", gtk_paned_get_position(GTK_PANED(gtk_widget_get_parent(workspace))));
    cancelSessionSave(frame, nullptr);
    if (!saveSession(frame, selected, true))
    {
        auto* dialog = gtk_message_dialog_new(GTK_WINDOW(frame), GTK_DIALOG_MODAL,
            GTK_MESSAGE_WARNING, GTK_BUTTONS_NONE, "Could not save the session. Keep the window open to retry?");
        gtk_dialog_add_buttons(GTK_DIALOG(dialog), "_Keep Open", GTK_RESPONSE_CANCEL,
                               "Close Without Saving _Session", GTK_RESPONSE_ACCEPT, nullptr);
        gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
        const auto response = gtk_dialog_run(GTK_DIALOG(dialog));
        gtk_widget_destroy(dialog);
        if (response != GTK_RESPONSE_ACCEPT) return TRUE;
    }
    for (int i = 0; i < gtk_notebook_get_n_pages(book); ++i)
        if (!finishClose(*tabAt(book, i)))
            return TRUE;
    return FALSE;
}

constexpr Scintilla::EndOfLine eolChoices[] = {Scintilla::EndOfLine::Lf, Scintilla::EndOfLine::CrLf, Scintilla::EndOfLine::Cr};

Encoding defaultEncoding()
{
    auto stored = Preferences::get().number("new-encoding", static_cast<int>(Encoding::Utf8));
    for (auto encoding : availableEncodings())
        if (static_cast<int>(encoding) == stored)
            return encoding;
    return Encoding::Utf8;
}

Scintilla::EndOfLine defaultEol()
{
    auto stored = Preferences::get().number("new-eol", static_cast<int>(Scintilla::EndOfLine::Lf));
    for (auto mode : eolChoices)
        if (static_cast<int>(mode) == stored)
            return mode;
    return Scintilla::EndOfLine::Lf;
}

void documentFormat(EditorTab& tab, bool defaults)
{
    auto* dialog = gtk_dialog_new_with_buttons(defaults ? "New Document Defaults" : "Document Format", GTK_WINDOW(tab.frame), GTK_DIALOG_MODAL,
        "_Cancel", GTK_RESPONSE_CANCEL, "_Apply", GTK_RESPONSE_ACCEPT, nullptr);
    auto* grid = gtk_grid_new();
    gtk_container_set_border_width(GTK_CONTAINER(grid), 12);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), grid);
    auto addChoice = [&](const char* title, int row) {
        auto* label = gtk_label_new_with_mnemonic(title);
        auto* combo = gtk_combo_box_text_new();
        gtk_label_set_xalign(GTK_LABEL(label), 0);
        gtk_label_set_mnemonic_widget(GTK_LABEL(label), combo);
        gtk_grid_attach(GTK_GRID(grid), label, 0, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), combo, 1, row, 1, 1);
        return GTK_COMBO_BOX_TEXT(combo);
    };

    const auto& encodingChoices = availableEncodings();
    auto* encodings = addChoice("_Encoding", 0);
    bool allowAutomatic = !defaults && !tab.file;
    auto encoding = defaults ? defaultEncoding() : tab.encoding;
    if (allowAutomatic)
        gtk_combo_box_text_append_text(encodings, "Automatic (EditorConfig or new document default)");
    for (size_t i = 0; i < std::size(encodingChoices); ++i)
    {
        gtk_combo_box_text_append_text(encodings, encodingName(encodingChoices[i]));
        if (encodingChoices[i] == encoding)
            gtk_combo_box_set_active(GTK_COMBO_BOX(encodings), i + allowAutomatic);
    }
    if (allowAutomatic && !tab.encodingExplicit)
        gtk_combo_box_set_active(GTK_COMBO_BOX(encodings), 0);
    auto* endings = addChoice("_Line endings", 1);
    for (auto label : {"LF (Unix)", "CRLF (Windows)", "CR (classic Mac)"})
        gtk_combo_box_text_append_text(endings, label);
    for (int i = 0; i < 3; ++i)
        if (eolChoices[i] == (defaults ? defaultEol() : tab.editor.EOLMode()))
            gtk_combo_box_set_active(GTK_COMBO_BOX(endings), i);
    if (defaults)
    {
        gtk_widget_show_all(dialog);
        if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
        {
            auto& prefs = Preferences::get();
            prefs.setNumber("new-encoding", static_cast<int>(encodingChoices[gtk_combo_box_get_active(GTK_COMBO_BOX(encodings))]));
            prefs.setNumber("new-eol", static_cast<int>(eolChoices[gtk_combo_box_get_active(GTK_COMBO_BOX(endings))]));
        }
        gtk_widget_destroy(dialog);
        return;
    }
    auto addWidth = [&](const char* title, int row, int current, int minimum) {
        auto* label = gtk_label_new_with_mnemonic(title);
        auto* spin = gtk_spin_button_new_with_range(minimum, Indentation::maxWidth, 1);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), current);
        gtk_label_set_xalign(GTK_LABEL(label), 0);
        gtk_label_set_mnemonic_widget(GTK_LABEL(label), spin);
        gtk_grid_attach(GTK_GRID(grid), label, 0, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), spin, 1, row, 1, 1);
        return GTK_SPIN_BUTTON(spin);
    };
    auto* width = addWidth("_Tab width", 2, tab.editor.TabWidth(), 1);
    auto* indent = addWidth("_Indent width (0 follows tab width)", 3, tab.editor.Indent(), 0);
    auto* tabs = gtk_check_button_new_with_mnemonic("Use tab _characters for indentation");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(tabs), tab.editor.UseTabs());
    gtk_grid_attach(GTK_GRID(grid), tabs, 0, 4, 2, 1);
    gtk_widget_show_all(dialog);
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
    {
        auto mode = eolChoices[gtk_combo_box_get_active(GTK_COMBO_BOX(endings))];
        int choice = gtk_combo_box_get_active(GTK_COMBO_BOX(encodings)) - allowAutomatic;
        tab.encodingExplicit = choice >= 0;
        tab.encoding = tab.encodingExplicit ? encodingChoices[choice] : defaultEncoding();
        gtk_spin_button_update(width);
        gtk_spin_button_update(indent);
        tab.indentExplicit |= tab.editor.TabWidth() != gtk_spin_button_get_value_as_int(width) ||
                              tab.editor.Indent() != gtk_spin_button_get_value_as_int(indent) ||
                              tab.editor.UseTabs() != static_cast<bool>(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(tabs)));
        tab.eolExplicit |= mode != tab.editor.EOLMode();
        tab.editor.SetTabWidth(gtk_spin_button_get_value_as_int(width));
        tab.editor.SetIndent(gtk_spin_button_get_value_as_int(indent));
        tab.editor.SetUseTabs(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(tabs)));
        if (mode != tab.editor.EOLMode()) tab.editor.ConvertEOLs(mode);
        tab.editor.SetEOLMode(mode);
        updateTitle(tab);
        updatePosition(tab);
        scheduleDraft(tab);
    }
    gtk_widget_destroy(dialog);
}

void refreshAppearance(GtkApplication* app)
{
    for (auto* it = gtk_application_get_windows(app); it; it = it->next)
    {
        auto* frame = GTK_WIDGET(it->data);
        auto* book = notebook(frame);
        if (!book)
            continue;
        for (int i = 0; i < gtk_notebook_get_n_pages(book); ++i)
        {
            auto* doc = tabAt(book, i);
            setFileLanguage(*doc);
            refreshRegexCapture(doc->widget);
            updateLineNumbers(doc->editor);
            updateZoom(*doc);
        }
        if (auto* tab = currentTab(frame))
            syncViewActions(*tab);
    }
}

void configureShortcuts(GSimpleAction*, GVariant*, gpointer data)
{
    auto* frame = GTK_WINDOW(data);
    auto directory = std::string(g_get_user_config_dir()) + "/revpad";
    g_mkdir_with_parents(directory.c_str(), 0700);
    auto* file = g_file_new_for_path((directory + "/shortcuts.ini").c_str());
    GError* error = nullptr;
    auto* stream = g_file_create(file, G_FILE_CREATE_PRIVATE, nullptr, &error);
    if (stream)
    {
        constexpr std::string_view contents =
            "# Editor shortcuts. Reopen RevPad after saving changes.\n"
            "# Hold the modifiers while pressing each key in a two-key shortcut.\n"
            "[shortcuts]\n# cmdCodeReview=Ctrl|Shift,VK_F8\n# cmdBookmarkToggle=Ctrl,K,B\n";
        g_output_stream_write_all(G_OUTPUT_STREAM(stream), contents.data(), contents.size(), nullptr, nullptr, &error);
        if (!error) g_output_stream_close(G_OUTPUT_STREAM(stream), nullptr, &error);
        g_object_unref(stream);
    }
    else if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_EXISTS))
        g_clear_error(&error);
    if (error)
    {
        auto* dialog = gtk_message_dialog_new(frame, GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE,
                                              "%s", error->message);
        gtk_dialog_run(GTK_DIALOG(dialog));
        gtk_widget_destroy(dialog);
        g_clear_error(&error);
    }
    else
        openDocument(gtk_window_get_application(frame), file, nullptr);
    g_object_unref(file);
}

}
