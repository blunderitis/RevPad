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
void workspaceAction(GSimpleAction* action, GVariant*, gpointer data)
{
    auto* frame = GTK_WIDGET(data);
    auto* pane = workspacePane(frame);
    if (g_str_equal(g_action_get_name(G_ACTION(action)), "reveal-file"))
    {
        if (auto* tab = currentTab(frame); tab && tab->file)
            revealWorkspaceFile(pane, tab->file);
        return;
    }
    if (g_str_equal(g_action_get_name(G_ACTION(action)), "workspace"))
    {
        if (!workspaceFolder(pane))
        {
            auto* tab = currentTab(frame);
            auto* folder = tab && tab->file ? g_file_get_parent(tab->file) : nullptr;
            if (!folder)
                folder = g_file_new_for_path(".");
            setWorkspaceFolder(pane, folder);
            g_object_unref(folder);
        }
        else
            gtk_widget_set_visible(pane, !gtk_widget_get_visible(pane));
        return;
    }
    auto* dialog = gtk_file_chooser_dialog_new("Open Folder", GTK_WINDOW(frame), GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER,
        "_Cancel", GTK_RESPONSE_CANCEL, "_Open", GTK_RESPONSE_ACCEPT, nullptr);
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
    {
        auto* folder = gtk_file_chooser_get_file(GTK_FILE_CHOOSER(dialog));
        setWorkspaceFolder(pane, folder);
        g_object_unref(folder);
    }
    gtk_widget_destroy(dialog);
}

std::string pathAtCaret(Scintilla::ScintillaCall& editor)
{
    if (!editor.SelectionEmpty())
        return editor.StringOfRange({editor.SelectionStart(), editor.SelectionEnd()});
    const auto pos = editor.CurrentPos();
    const auto line = editor.LineFromPosition(pos);
    const auto start = editor.PositionFromLine(line);
    const auto text = editor.StringOfRange({start, editor.LineEndPosition(line)});
    const auto offset = static_cast<size_t>(pos - start);
    for (size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] != '"' && text[i] != '\'' && text[i] != '<')
            continue;
        const auto end = text.find(text[i] == '<' ? '>' : text[i], i + 1);
        if (end == text.npos)
            continue;
        if (i <= offset && offset <= end)
            return text.substr(i + 1, end - i - 1);
        i = end;
    }
    const auto part = [](unsigned char ch) {
        return g_ascii_isalnum(ch) || ch >= 128 || ch == '/' || ch == '.' || ch == '_' || ch == '-' || ch == '+';
    };
    auto first = offset, last = offset;
    while (first && part(text[first - 1])) --first;
    while (last < text.size() && part(text[last])) ++last;
    return text.substr(first, last - first);
}

void openPathAtCaret(GSimpleAction*, GVariant*, gpointer data)
{
    auto* frame = GTK_WIDGET(data);
    auto* tab = currentTab(frame);
    const auto path = pathAtCaret(tab->editor);
    if (path.empty() || path.find_first_of("\r\n") != path.npos || path.find('\0') != path.npos)
        return;
    auto* pane = workspacePane(frame);
    auto* parent = tab->file ? g_file_get_parent(tab->file) : nullptr;
    auto* workspace = workspaceFolder(pane);
    auto* file = parent ? g_file_resolve_relative_path(parent, path.c_str()) :
        workspace ? g_file_resolve_relative_path(workspace, path.c_str()) : g_file_new_for_path(path.c_str());
    g_clear_object(&parent);
    auto type = g_file_query_file_type(file, G_FILE_QUERY_INFO_NONE, nullptr);
    if (type == G_FILE_TYPE_UNKNOWN && workspace && !g_path_is_absolute(path.c_str()))
    {
        g_object_unref(file);
        file = g_file_resolve_relative_path(workspace, path.c_str());
        type = g_file_query_file_type(file, G_FILE_QUERY_INFO_NONE, nullptr);
    }
    if (type == G_FILE_TYPE_DIRECTORY)
        setWorkspaceFolder(pane, file);
    else if (type == G_FILE_TYPE_REGULAR)
        showWindow(gtk_window_get_application(GTK_WINDOW(frame)), file);
    else
    {
        auto* dialog = gtk_message_dialog_new(GTK_WINDOW(frame), GTK_DIALOG_MODAL, GTK_MESSAGE_INFO,
            GTK_BUTTONS_CLOSE, "Could not open “%s”", path.c_str());
        gtk_dialog_run(GTK_DIALOG(dialog));
        gtk_widget_destroy(dialog);
    }
    g_object_unref(file);
}

void searchFolder(GSimpleAction* action, GVariant*, gpointer data)
{
    auto* frame = GTK_WIDGET(data);
    auto* root = workspaceFolder(workspacePane(frame));
    auto* tab = currentTab(frame);
    GFile* folder = root ? G_FILE(g_object_ref(root)) : (tab->file ? g_file_get_parent(tab->file) : nullptr);
    if (!folder)
        folder = g_file_new_for_path(".");
    auto selection = tab->editor.StringOfRange({tab->editor.SelectionStart(), tab->editor.SelectionEnd()});
    if (selection.find_first_of("\r\n") != selection.npos) selection.clear();
    bool namesOnly = g_str_equal(g_action_get_name(G_ACTION(action)), "find-file");
    findInFolder(GTK_WINDOW(frame), folder, namesOnly, selection, [](GtkApplication* app, GFile* file, int line, int column, int length) {
        showWindow(app, file);
        auto* tab = currentTab(gtk_application_get_active_window(app));
        if (tab && tab->file && g_file_equal(file, tab->file))
        {
            auto row = std::min<Scintilla::Line>(line, tab->editor.LineCount()) - 1;
            auto start = tab->editor.PositionFromLine(row);
            auto end = tab->editor.LineEndPosition(row);
            auto match = std::min(start + column, end);
            revealSelection(tab->editor, match, std::min(match + length, end));
        }
    });
    g_object_unref(folder);
}

void historyJump(GSimpleAction* action, GVariant*, gpointer data)
{
    auto* frame = GTK_WIDGET(data);
    auto& history = trail(frame);
    auto target = history.step(g_str_equal(g_action_get_name(G_ACTION(action)), "back"), location(*currentTab(frame)));
    if (!target)
        return;
    history.travelling = true;
    auto* file = g_file_new_for_uri(target->uri.c_str());
    showWindow(gtk_window_get_application(GTK_WINDOW(frame)), file);
    auto* tab = currentTab(frame);
    if (tab && tab->file && g_file_equal(file, tab->file))
    {
        tab->jumpTo(target->position);
        gtk_widget_grab_focus(tab->widget);
    }
    g_object_unref(file);
    history.travelling = false;
}

void lookupSymbol(GSimpleAction* action, GVariant*, gpointer data)
{
    auto* frame = GTK_WIDGET(data);
    auto& tab = *currentTab(frame);
    if (tab.language == "Scheme") return schemeCommand(frame, g_action_get_name(G_ACTION(action)));
    if (!tab.file || !g_file_is_native(tab.file))
    {
        auto* dialog = gtk_message_dialog_new(GTK_WINDOW(frame), GTK_DIALOG_MODAL, GTK_MESSAGE_INFO,
            GTK_BUTTONS_CLOSE, "Save this source file locally before looking up a symbol.");
        gtk_dialog_run(GTK_DIALOG(dialog));
        gtk_widget_destroy(dialog);
        return;
    }
    auto* root = workspaceFolder(workspacePane(frame));
    auto* folder = root ? G_FILE(g_object_ref(root)) : g_file_get_parent(tab.file);
    auto* path = folder ? g_file_get_path(folder) : nullptr;
    g_clear_object(&folder);
    if (!path)
        return;

    auto* activePath = g_file_get_path(tab.file);
    if (!activePath) { g_free(path); return; }
    const auto tool = LanguageServer::tool(activePath);
    const auto project = LanguageServer::projectRoot(path, activePath);
    g_free(activePath);
    g_free(path);
    std::vector<SourceBuffer> buffers;
    auto append = [&](EditorTab& doc) {
        auto* uri = g_file_get_uri(doc.file);
        auto& editor = doc.editor;
        buffers.push_back({uri, std::string(static_cast<const char*>(editor.CharacterPointer()), editor.Length())});
        g_free(uri);
    };
    append(tab);
    auto* book = notebook(frame);
    for (int i = 0; i < gtk_notebook_get_n_pages(book); ++i)
    {
        auto* other = tabAt(book, i);
        if (other == &tab || !other->file || !g_file_is_native(other->file)) continue;
        auto* otherPath = g_file_get_path(other->file);
        if (otherPath && LanguageServer::tool(otherPath) == tool &&
            (tool == LanguageServer::Tool::Clangd ? other->editor.Lexer() == 3 : LanguageServer::contains(project, otherPath)))
            append(*other);
        g_free(otherPath);
    }
    auto pos = tab.editor.CurrentPos();
    auto line = tab.editor.LineFromPosition(pos);
    auto column = tab.editor.CountCodeUnits(tab.editor.PositionFromLine(line), pos);
    SourceLocation destination;
    auto* client = static_cast<ClangLookup*>(g_object_get_data(G_OBJECT(frame), "clang-client"));
    std::string_view command = g_action_get_name(G_ACTION(action));
    auto kind = command == "corresponding" ? LookupKind::CorrespondingFile :
        command == "references" ? LookupKind::References : LookupKind::Definition;
    bool found = client->lookup(GTK_WINDOW(frame), project.string(), std::move(buffers), line, column,
        kind, destination);
    if (found)
    {
        auto* file = g_file_new_for_uri(destination.uri.c_str());
        auto from = location(tab);
        if (g_str_equal(g_action_get_name(G_ACTION(action)), "peek"))
        {
            std::string source;
            bool available = false;
            for (int i = 0; i < gtk_notebook_get_n_pages(book); ++i)
            {
                auto* doc = tabAt(book, i);
                if (doc->file && g_file_equal(file, doc->file))
                {
                    source.assign(static_cast<const char*>(doc->editor.CharacterPointer()), doc->editor.Length());
                    available = true;
                    break;
                }
            }
            if (!available)
            {
                Encoding encoding;
                available = loadText(file, source, encoding, nullptr, nullptr);
            }
            char* name = g_file_get_parse_name(file);
            bool open = available && peekDefinition(GTK_WINDOW(frame), name, source, destination.line);
            g_free(name);
            if (!open)
            {
                g_object_unref(file);
                return;
            }
        }
        trail(frame).travelling = true;
        showWindow(gtk_window_get_application(GTK_WINDOW(frame)), file);
        auto* target = currentTab(frame);
        if (target && target->file && g_file_equal(file, target->file))
        {
            auto start = target->editor.PositionFromLine(destination.line);
            auto end = target->editor.LineEndPosition(destination.line);
            auto length = target->editor.CountCodeUnits(start, end);
            target->jumpTo(target->editor.PositionRelativeCodeUnits(start,
                std::clamp<Scintilla::Position>(destination.character, 0, length)));
        }
        trail(frame).travelling = false;
        if (target)
            trail(frame).record(std::move(from), location(*target));
        g_object_unref(file);
    }
}

std::optional<std::string> reviewInput(GtkWindow* parent, const char* title, const char* hint, const std::string& value)
{
    auto* dialog = gtk_dialog_new_with_buttons(title, parent, GTK_DIALOG_MODAL,
        "_Cancel", GTK_RESPONSE_CANCEL, "_Apply", GTK_RESPONSE_ACCEPT, nullptr);
    auto* box = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(box), 10);
    gtk_container_add(GTK_CONTAINER(box), gtk_label_new(hint));
    auto* entry = GTK_ENTRY(gtk_entry_new());
    gtk_entry_set_width_chars(entry, 55);
    gtk_entry_set_text(entry, value.c_str());
    gtk_entry_set_activates_default(entry, TRUE);
    gtk_container_add(GTK_CONTAINER(box), GTK_WIDGET(entry));
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
    gtk_widget_show_all(dialog);
    std::optional<std::string> result;
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
        result = gtk_entry_get_text(entry);
    gtk_widget_destroy(dialog);
    return result;
}

bool completeReviewWork(GtkWindow* parent, Review::Work& work)
{
    if (!work.quick())
    {
        auto* dialog = gtk_dialog_new_with_buttons("Review Tools", parent, GTK_DIALOG_MODAL,
                                                  "_Cancel", GTK_RESPONSE_CANCEL, nullptr);
        auto* box = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
        gtk_container_set_border_width(GTK_CONTAINER(box), 14);
        auto* spinner = gtk_spinner_new();
        gtk_spinner_start(GTK_SPINNER(spinner));
        gtk_container_add(GTK_CONTAINER(box), spinner);
        gtk_container_add(GTK_CONTAINER(box), gtk_label_new(work.operation == Review::Work::Job::Checkpoint ?
            "Saving review checkpoint…" : "Reading changes…"));
        gtk_widget_show_all(dialog);
        g_object_set_data(G_OBJECT(dialog), "work", &work);
        auto timer = g_timeout_add(75, +[](gpointer data) -> gboolean {
            if (static_cast<Review::Work*>(g_object_get_data(G_OBJECT(data), "work"))->ready())
                gtk_dialog_response(GTK_DIALOG(data), GTK_RESPONSE_ACCEPT);
            return G_SOURCE_CONTINUE;
        }, dialog);
        if (gtk_dialog_run(GTK_DIALOG(dialog)) != GTK_RESPONSE_ACCEPT) work.stop = true;
        g_source_remove(timer);
        gtk_widget_destroy(dialog);
    }
    return work.finish();
}

void showChangedFunctions(GtkWidget* frame, const Review::Session& session, bool signatures)
{
    Review::Work work(session, signatures ? Review::Work::Job::Signatures : Review::Work::Job::Ranges);
    if (!completeReviewWork(GTK_WINDOW(frame), work) || session.root != work.session.root) return;
    auto* widget = scintilla_object_new();
    g_object_ref_sink(widget);
    std::unique_ptr<GtkWidget, decltype(&g_object_unref)> keep(widget, g_object_unref);
    auto* sci = SCINTILLA_OBJECT(widget);
    Scintilla::ScintillaCall scratch;
    scratch.SetFnPtr(reinterpret_cast<Scintilla::FunctionDirect>(
        scintilla_object_send_message(sci, SCI_GETDIRECTSTATUSFUNCTION, 0, 0)),
        scintilla_object_send_message(sci, SCI_GETDIRECTPOINTER, 0, 0));
    auto lookup = [](const auto& file) { return functionDefinition(languageForFile(file.filename().string())); };
    const auto functions = signatures ? Review::changedSignatures(work.sources, scratch, lookup, work.callers)
                                      : Review::changedFunctions(session, work.ranges, scratch, lookup);
    if (functions.empty()) throw std::runtime_error(signatures ? "No signature changes found in C/C++, Rust, Go or Scheme."
                                                               : "No changed functions found in saved files.");
    std::vector<ChoiceRow> rows;
    std::vector<ChoiceComparison> comparisons;
    for (const auto& fn : functions)
    {
        rows.push_back({fn.label, fn.file.string() + (fn.line ? ":" + std::to_string(fn.line) : "")});
        if (signatures) comparisons.push_back({fn.before, fn.after});
    }
    const int choice = chooseRow(GTK_WINDOW(frame), signatures ? "Signature Changes" : "Changed Functions",
                                 signatures ? "Find a name, type or file" : "Find a function or file", "_Go", rows, 0, comparisons);
    if (choice < 0 || !functions[choice].line) return;
    const auto& fn = functions[choice];
    auto* file = g_file_new_for_path((session.root / fn.file).c_str());
    showWindow(gtk_window_get_application(GTK_WINDOW(frame)), file);
    auto* tab = currentTab(frame);
    if (tab && tab->file && g_file_equal(file, tab->file))
        tab->jumpTo(tab->editor.PositionFromLine(fn.line - 1));
    g_object_unref(file);
}

void reviewAction(GSimpleAction* action, GVariant*, gpointer data)
{
    auto* frame = GTK_WIDGET(data);
    auto* parent = GTK_WINDOW(frame);
    auto* pane = workspacePane(frame);
    auto& session = workspaceReview(pane);
    auto* tab = currentTab(frame);
    std::string_view command = g_action_get_name(G_ACTION(action));
    try
    {
        if (command == "review-refresh")
        {
            auto* book = notebook(frame);
            for (int i = 0; i < gtk_notebook_get_n_pages(book); ++i)
                if (auto* item = tabAt(book, i); item && item->git) item->git->setSession(session);
            return;
        }
        if (!tab) return;
        const int line = static_cast<int>(tab->editor.LineFromPosition(tab->editor.CurrentPos()));
        if (command == "revert-change")
        {
            if (!tab->git->revert(line))
                throw std::runtime_error("Choose a current, editable change. For mixed staged and unstaged edits, switch to Working tree.");
            return;
        }
        if (session.root.empty()) throw std::runtime_error("Open a local Git workspace first.");
        if (command == "review-tools")
        {
            std::vector<ChoiceRow> choices{
                {"Working tree", "Saved changes against HEAD"}, {"Staged changes", "Index against HEAD"},
                {"Previous commit", "Working tree against HEAD~1"}, {"Branch point", "Common ancestor with main"},
                {"Specific commit…", "Commit, tag or branch"}, {"Last checkpoint", "Since the last local snapshot"},
                {"Save checkpoint", "Replace the snapshot with saved files"}, {"Mark reviewed and advance", "Toggle current file"},
                {session.hideReviewed ? "Show reviewed files" : "Hide reviewed files", "Git Changes"},
                {"Changed functions", "Search all changed files"}, {"Edit review note", "Current line"},
                {"Copy review as Markdown", "All local notes"}, {"Run tests", "Active project"},
                {"Run test at caret", "Rust or Go"}, {"Signature changes", "Compare before and after"},
                {"Toggle reviewed by filename", "Includes deleted files"}};
            int selected = chooseRow(parent, "Review Tools", "Choose a comparison or action", "_Apply", choices,
                                     static_cast<int>(session.mode));
            if (selected < 0) return;
            if (selected < Review::comparisonCount)
            {
                auto mode = static_cast<Review::Mode>(selected);
                std::string ref;
                if (mode == Review::Mode::Commit)
                {
                    auto input = reviewInput(parent, "Compare with Commit", "Enter a commit, tag or branch", "");
                    if (!input) return;
                    ref = *input;
                }
                session.select(mode, ref);
                applyWorkspaceReview(pane);
                return;
            }
            if (selected == static_cast<int>(choices.size()) - 1)
            {
                Review::Work work(session, Review::Work::Job::Files);
                if (!completeReviewWork(parent, work) || work.session.root != session.root) return;
                const auto& files = work.files;
                std::vector<ChoiceRow> rows;
                for (const auto& [name, change] : files)
                    rows.push_back({name.string(), change.label(change.kind)});
                if (rows.empty()) throw std::runtime_error("No changed files.");
                auto index = chooseRow(parent, "Review Files", "Filter files, including deletions", "_Toggle", rows);
                if (index >= 0)
                {
                    auto& [name, change] = *std::next(files.begin(), index);
                    session.mark(name, change, !change.reviewed);
                    applyWorkspaceReview(pane);
                }
                return;
            }
            constexpr const char* actions[] = {"save-checkpoint", "mark-reviewed", "hide-reviewed", "changed-functions",
                                                "review-note", "copy-review", "run-tests", "run-test-at-caret", "signature-changes"};
            g_action_group_activate_action(G_ACTION_GROUP(frame), actions[selected - Review::comparisonCount], nullptr);
            return;
        }
        auto* local = tab->file ? g_file_get_path(tab->file) : nullptr;
        std::filesystem::path path = local ? local : "";
        g_free(local);
        if (command == "save-checkpoint")
        {
            Review::Work work(session, Review::Work::Job::Checkpoint);
            if (!completeReviewWork(parent, work) || work.session.root != session.root) return;
            session = std::move(work.session);
            applyWorkspaceReview(pane);
        }
        else if (command == "hide-reviewed")
        {
            session.hideReviewed = !session.hideReviewed;
            applyWorkspaceReview(pane);
        }
        else if (command == "mark-reviewed")
        {
            if (tab->modified()) throw std::runtime_error("Save the file before marking it reviewed.");
            markWorkspaceReviewed(pane, path);
        }
        else if (command == "changed-functions" || command == "signature-changes")
            showChangedFunctions(frame, session, command == "signature-changes");
        else if (command == "review-note")
        {
            if (!session.contains(path)) throw std::runtime_error("Choose a file in the active workspace.");
            auto relative = path.lexically_relative(session.root);
            auto text = reviewInput(parent, "Review Note", "Leave blank to remove the note", session.notes()[{relative, line + 1}]);
            if (text)
            {
                session.note(relative, line + 1, *text);
                Review::paintNotes(tab->editor, session, path);
            }
        }
        else if (command == "copy-review")
        {
            auto text = session.markdown();
            if (text.empty()) throw std::runtime_error("Add a review note first.");
            gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), text.c_str(), -1);
        }
    }
    catch (const std::exception& e)
    {
        auto* dialog = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, GTK_MESSAGE_INFO, GTK_BUTTONS_CLOSE, "%s", e.what());
        gtk_dialog_run(GTK_DIALOG(dialog));
        gtk_widget_destroy(dialog);
    }
}

void codeReview(GSimpleAction* action, GVariant*, gpointer data)
{
    auto* frame = GTK_WIDGET(data);
    auto* folder = workspaceFolder(workspacePane(frame));
    auto* tab = currentTab(frame);
    auto* file = tab ? tab->file : nullptr;
    const std::string_view command = g_action_get_name(G_ACTION(action));
    if (tab && tab->language == "Scheme")
        return schemeCommand(frame, command);
    std::string testName;
    if (command == "run-test-at-caret")
    {
        auto* path = file ? g_file_get_path(file) : nullptr;
        if (path && !tab->modified()) testName = Review::testAtCaret(tab->editor, path);
        g_free(path);
        if (testName.empty())
        {
            auto* dialog = gtk_message_dialog_new(GTK_WINDOW(frame), GTK_DIALOG_MODAL, GTK_MESSAGE_INFO, GTK_BUTTONS_CLOSE,
                "Save the file and place the caret inside a Rust or Go test.");
            gtk_dialog_run(GTK_DIALOG(dialog));
            gtk_widget_destroy(dialog);
            return;
        }
    }
    showCodeReview(GTK_WINDOW(frame), folder, file, command == "build-project", [](GtkApplication* app, GFile* file, int line) {
        showWindow(app, file);
        auto* tab = currentTab(gtk_application_get_active_window(app));
        if (tab && tab->file && g_file_equal(file, tab->file))
            tab->jumpTo(tab->editor.PositionFromLine(std::clamp<Scintilla::Line>(line - 1, 0, tab->editor.LineCount() - 1)));
    }, command == "run-tests" || !testName.empty(), workspaceReview(workspacePane(frame)), testName);
}

void dependencies(GSimpleAction*, GVariant*, gpointer data)
{
    auto* frame = GTK_WIDGET(data);
    auto* tab = currentTab(frame);
    char* path = tab->file ? g_file_get_path(tab->file) : nullptr;
    if (!path)
        return;
    std::filesystem::path active(path);
    g_free(path);
    auto* folder = workspaceFolder(workspacePane(frame));
    char* directory = folder ? g_file_get_path(folder) : nullptr;
    auto root = directory ? std::filesystem::path(directory) : active.parent_path();
    g_free(directory);
    auto relative = active.lexically_relative(root);
    if (relative.empty() || *relative.begin() == "..")
        root = active.parent_path();
    Includes::Buffers edits;
    auto* book = notebook(frame);
    for (int i = 0; i < gtk_notebook_get_n_pages(book); ++i)
    {
        auto* doc = tabAt(book, i);
        char* name = doc->file && doc->editor.Modify() ? g_file_get_path(doc->file) : nullptr;
        if (name)
            edits.emplace(Includes::Key(name), std::string(static_cast<const char*>(doc->editor.CharacterPointer()), doc->editor.Length()));
        g_free(name);
    }
    auto chosen = chooseDependency(GTK_WINDOW(frame), root, active, std::move(edits));
    if (!chosen.empty())
    {
        auto* file = g_file_new_for_path(chosen.c_str());
        showWindow(gtk_window_get_application(GTK_WINDOW(frame)), file);
        g_object_unref(file);
    }
}

void navigateChangedFile(GSimpleAction* action, GVariant*, gpointer data)
{
    auto& tab = *currentTab(data);
    navigateWorkspaceChange(workspacePane(tab.frame), tab.file, g_str_equal(g_action_get_name(G_ACTION(action)), "previous-changed-file"));
}

void navigateChange(GSimpleAction* action, GVariant*, gpointer data)
{
    auto& window = *currentTab(data);
    auto from = location(window);
    window.git->navigate(g_str_equal(g_action_get_name(G_ACTION(action)), "previous-change"));
    trail(window.frame).record(std::move(from), location(window));
    gtk_widget_grab_focus(window.widget);
}

void printTab(GSimpleAction* action, GVariant*, gpointer data)
{
    auto& tab = *currentTab(data);
    if (g_str_equal(g_action_get_name(G_ACTION(action)), "page-setup"))
    {
        auto* current = Preferences::get().pageSetup();
        auto* setup = gtk_print_run_page_setup_dialog(GTK_WINDOW(tab.frame), current, nullptr);
        Preferences::get().setPageSetup(setup);
        g_object_unref(setup);
        g_object_unref(current);
        return;
    }
    auto* name = tab.file ? g_file_get_parse_name(tab.file) : g_strdup(tab.recoveredName.c_str());
    GError* error = nullptr;
    printDocument(GTK_WINDOW(tab.frame), tab.editor, name, nullptr, &error, g_str_equal(g_action_get_name(G_ACTION(action)), "print-now"));
    if (error)
    {
        auto* dialog = gtk_message_dialog_new(GTK_WINDOW(tab.frame), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR,
            GTK_BUTTONS_CLOSE, "%s", error->message);
        gtk_dialog_run(GTK_DIALOG(dialog));
        gtk_widget_destroy(dialog);
        g_error_free(error);
    }
    g_free(name);
}

}
