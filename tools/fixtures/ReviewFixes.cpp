#include "../../src/ClangProtocol.h"
#include "../../src/EditorCharacter.h"
#include "../../src/gtk/TextFormat.h"
#include "../../src/gtk/DocumentFile.h"
#include "../../src/gtk/Application.h"
#include "../../src/gtk/EditorTab.h"
#include "ILexer.h"
#include "Lexilla.h"
#include "../../src/gtk/Drafts.h"
#include "../../src/gtk/Preferences.h"
#include "../../src/gtk/SessionUndo.h"
#include "../../src/gtk/Language.h"
#include "../../src/BoundedExpression.h"
#include "../../src/IncludeGraph.h"
#include "../../src/LineComments.h"
#include "../../src/RegexPattern.h"
#include "../../src/ReplaceAll.h"
#include "../../src/Review/Editor.h"
#include "../../src/Review/Functions.h"
#include "Scintilla.h"
#include "SciLexer.h"
#include "ScintillaWidget.h"
#include <sys/stat.h>
#include <sys/file.h>
#include <fcntl.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/xattr.h>
#endif
#include <iostream>
#include "../../src/gtk/FolderSearch.h"
#include "../../src/Review/OutputCapture.h"

namespace fs = std::filesystem;
static void check(bool result, const char* message)
{
    if (!result) throw std::runtime_error(message);
}

static std::string readBytes(const fs::path& file)
{
    std::ifstream input(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), {});
}

static void editorConfig(const fs::path& home)
{
    // Only a sanitizer build notices if a long name overruns the parser's buffer.
    const auto longNameDir = home / "long name";
    fs::create_directories(longNameDir);
    std::ofstream(longNameDir / ".editorconfig") << "root = true\n[*]\n" << std::string(250, 'A') << " = 1\ntab_width = 6\n";
    auto* longNameFile = g_file_new_for_path((longNameDir / "main.cpp").c_str());
    check(fileRules(longNameFile).tabWidth == 6, "A long EditorConfig property name broke the rules after it");
    g_object_unref(longNameFile);

    // A semicolon after the UTF-8 byte 0xa0 is not a comment delimiter.
    const auto unicode = home / "日Łא";
    fs::create_directories(unicode);
    std::ofstream(unicode / ".editorconfig") << "root = true\n[à;b.cpp]\ncharset = utf-8-bom\ntab_width = 5\n";
    auto* source = g_file_new_for_path((unicode / "à;b.cpp").c_str());
    const auto rules = fileRules(source);
    g_object_unref(source);
    check(rules.tabWidth == 5 && rules.encoding == Encoding::Utf8Bom, "Unicode EditorConfig path or section lost");

    // The escaped brace leaves the list open. The parser used to crash on it.
    const auto braceDir = home / "braces";
    fs::create_directories(braceDir);
    std::ofstream(braceDir / ".editorconfig") << "root = true\n[{a,b\\}]\ntab_width = 3\n[*.cpp]\ntab_width = 6\n";
    auto braceWidth = [&](const char* name) {
        auto* file = g_file_new_for_path((braceDir / name).c_str());
        auto width = fileRules(file).tabWidth;
        g_object_unref(file);
        return width;
    };
    check(braceWidth("main.cpp") == 6 && braceWidth("{a,b}") == 3, "EditorConfig mishandled an escaped closing brace");
}

static void files(const fs::path& root)
{
    auto path = root / "test.txt";
    std::ofstream(path) << "previous";
    chmod(path.c_str(), 0750);
    auto* file = g_file_new_for_path(path.c_str());
    const auto digest = contentDigest("previous");
    GError* error = nullptr;
    check(!writeDocumentBytes(file, "lost", nullptr, contentDigest("other"), false, nullptr, &error) &&
          g_error_matches(error, G_IO_ERROR, G_IO_ERROR_WRONG_ETAG) && readBytes(path) == "previous", "save conflict");
    g_clear_error(&error);
#ifdef __linux__
    const bool xattr = setxattr(path.c_str(), "user.review", "abc", 3, 0) == 0;
#endif
    check(writeDocumentBytes(file, "new", nullptr, digest, false, nullptr, &error), "save");
    struct stat status{};
    check(stat(path.c_str(), &status) == 0 && (status.st_mode & 0777) == 0750 && readBytes(path) == "new", "file mode");
#ifdef __linux__
    char value[3]{};
    check(!xattr || (getxattr(path.c_str(), "user.review", value, sizeof(value)) == 3 &&
                     std::string_view(value, 3) == "abc"), "extended attributes");
#endif
    fs::remove(path);
    check(!writeDocumentBytes(file, "auto", nullptr, digest, true, nullptr, &error) && !fs::exists(path), "auto recreation");
    g_clear_error(&error);
    fs::create_symlink("missing.txt", path);
    check(writeDocumentBytes(file, "saved", nullptr, digest, false, nullptr, &error) &&
          fs::is_symlink(path) && readBytes(root / "missing.txt") == "saved", "dangling link");
    fs::remove(path);
    check(mkfifo(path.c_str(), 0600) == 0, "create FIFO");
    std::string bytes = "unchanged";
    check(!readDocumentBytes(file, bytes, nullptr, &error) && bytes == "unchanged", "FIFO");
    g_clear_error(&error);
    fs::remove(path);
    std::ofstream(path) << "a";
    fs::resize_file(path, 1ULL << 31);
    check(!readDocumentBytes(file, bytes, nullptr, &error) && bytes == "unchanged", "oversize file");
    g_clear_error(&error);
    fs::remove(path);
    g_object_unref(file);

    Draft draft;
    draft.text = "first";
    check(writeDraft(draft, &error) && readDrafts(true).empty(), "active draft stolen");
    draft.text = "latest";
    check(writeDraft(draft, &error), "draft update");
    draft.lease.reset();
    auto recovered = readDrafts(true);
    check(recovered.size() == 1 && recovered.front().text == "latest", "recovered wrong revision");
    check(!readDraft(draft.path, true), "reopen stole a leased draft");
    recovered.clear();
    check(!readDraft(draft.path, true, 1) && fs::exists(draft.path), "oversized draft discarded");
    auto retry = readDraft(draft.path, true);
    check(retry && retry->text == "latest", "retry lost the draft");
    check(removeDraft(draft.path, &error), "draft cleanup");

    auto& prefs = Preferences::get();
    prefs.setNumber("first", 1);
    auto ini = root / "revpad/settings.ini";
    std::ofstream(ini) << "[editor]\nfirst=7\nother=23\n";
    const int lock = open((ini.string() + ".lock").c_str(), O_RDWR);
    check(lock >= 0 && flock(lock, LOCK_EX | LOCK_NB) == 0, "test settings lock");
    prefs.setNumber("second", 9);
    check(readBytes(ini).find("second") == std::string::npos, "bypassed settings lock");
    close(lock);
    const auto deadline = g_get_monotonic_time() + G_TIME_SPAN_SECOND * 2;
    while (readBytes(ini).find("second") == std::string::npos && g_get_monotonic_time() < deadline)
    {
        g_main_context_iteration(nullptr, FALSE);
        g_usleep(1000);
    }
    auto* config = g_key_file_new();
    check(g_key_file_load_from_file(config, ini.c_str(), G_KEY_FILE_NONE, &error) &&
          g_key_file_get_integer(config, "editor", "first", nullptr) == 7 &&
          g_key_file_get_integer(config, "editor", "second", nullptr) == 9 &&
          g_key_file_get_integer(config, "editor", "other", nullptr) == 23, "settings merge");
    g_key_file_unref(config);
    // A concurrent writer added undo after our baseline was read.
    std::ofstream(ini, std::ios::app) << "\n[session-undo]\n0=other-document\n";
    EditorSession next;
    next.files.push_back({"file:///second", 0, 0, 0});
    const int held = open((ini.string() + ".lock").c_str(), O_RDWR);
    check(held >= 0 && flock(held, LOCK_EX | LOCK_NB) == 0, "session lock");
    check(!prefs.setSession(next), "reported a pending session write as successful");
    close(held);
    check(prefs.setSession(next), "session retry");
    config = g_key_file_new();
    check(g_key_file_load_from_file(config, ini.c_str(), G_KEY_FILE_NONE, &error) &&
          !g_key_file_has_key(config, "session-undo", "0", nullptr) &&
          g_key_file_get_integer(config, "editor", "other", nullptr) == 23, "mixed two sessions");
    g_key_file_unref(config);
    const std::string invalid = "[editor]\nfirst=7\ninvalid line\n";
    std::ofstream(ini) << invalid;
    prefs.setNumber("first", 99);
    check(readBytes(ini) == invalid, "invalid preferences overwritten");
    fs::remove(ini);
}

static void git(const fs::path& root)
{
    auto repo = root / "repo";
    fs::create_directory(repo);
    auto run = [&](const char* command, bool success = true) {
        int status = -1;
        gchar** args = nullptr;
        check(g_shell_parse_argv(command, nullptr, &args, nullptr), "git arguments");
        const auto started = g_spawn_sync(repo.c_str(), args, nullptr, G_SPAWN_SEARCH_PATH, nullptr,
                                           nullptr, nullptr, nullptr, &status, nullptr);
        g_strfreev(args);
        check(started && (status == 0) == success, command);
    };
    run("git init -q -b main");
    run("git config user.name Tester");
    run("git config user.email revpad@example.invalid");
    run("git config core.filemode true");
    std::ofstream(repo / "file") << "first\n";
    run("git add file");
    fs::remove(repo / "file");
    Review::Session review(repo, root / "state");
    check(review.changes(false).empty(), "deleted file in unborn repo");
    run("git restore --worktree file");
    run("git commit -qm base");
    run("git init -q -b main nested");
    run("git -C nested config user.name Tester");
    run("git -C nested config user.email revpad@example.invalid");
    run("git -C nested commit -qm first --allow-empty");
    run("git -c advice.addEmbeddedRepo=false add nested");
    run("git commit -qm gitlink");
    run("git -C nested commit -qm second --allow-empty");
    review.mark("nested", review.changes(false).at("nested"), true);
    check(review.changes(false).at("nested").reviewed, "submodule mark");
    run("git -C nested commit -qm third --allow-empty");
    check(review.changes(false).at("nested").outdated, "submodule review stayed current");
    run("git -C nested checkout -q HEAD~2");
    std::ofstream(repo / "file") << "second\n";
    auto change = review.changes(false).at("file");
    review.mark("file", change, true);
    check(review.changes(false).at("file").reviewed, "mark reviewed");
    chmod((repo / "file").c_str(), 0755);
    check(review.changes(false).at("file").outdated, "mode change did not invalidate review");
    std::ofstream(repo / "other") << "untracked";
    chmod((repo / "other").c_str(), 0);
    auto changes = review.changes(false);
    check(changes.contains("file") && changes.contains("other"), "one unreadable file hid other changes");
    fs::remove(repo / "other");
    review.saveCheckpoint(false);
    review.select(Review::Mode::Checkpoint);
    fs::remove(repo / "file");
    fs::create_symlink("nonexistent", repo / "file");
    check(review.changes(false).at("file").added == -1, "checkpoint followed link");
    fs::remove(repo / "file");
    run("git checkout -qb branch");
    std::ofstream(repo / "file") << "branch\n";
    run("git commit -qam branch");
    run("git checkout -q main");
    std::ofstream(repo / "file") << "main\n";
    run("git commit -qam main");
    run("git merge branch", false);
    review.select(Review::Mode::Staged);
    bool conflict = false;
    try { review.texts("file", false); }
    catch (const std::runtime_error& e) { conflict = std::string_view(e.what()).find("conflict") != std::string_view::npos; }
    check(conflict, "conflict shown as deletion");
}

static void editing(const fs::path& root)
{
    auto* widget = scintilla_object_new();
    g_object_ref_sink(widget);
    Scintilla::ScintillaCall editor;
    auto* object = SCINTILLA_OBJECT(widget);
    editor.SetFnPtr(reinterpret_cast<Scintilla::FunctionDirect>(
        scintilla_object_send_message(object, SCI_GETDIRECTSTATUSFUNCTION, 0, 0)),
        scintilla_object_send_message(object, SCI_GETDIRECTPOINTER, 0, 0));
    editor.SetCodePage(SC_CP_UTF8);
    auto text = [&] { return editor.StringOfRange({0, editor.Length()}); };
    editor.SetSearchFlags(Scintilla::FindOption::RegExp | Scintilla::FindOption::Cxx11RegEx);
    editor.SetText("aaa\naa");
    editor.SetTargetRange(0, editor.Length());
    check(editor.SearchInTarget(std::string_view("a[", 1)) == 0, "regex ignored query length");
    editor.SetTargetRange(0, editor.Length());
    check(editor.SearchInTarget(std::string_view("a\0b", 3)) == -1 &&
          editor.Status() == Scintilla::Status::RegEx, "regex accepted a truncated query");
    check(Search::replaceAll(editor, "^a", "", 0, editor.Length()) == 2 && text() == "aa\na", "anchor moved");
    editor.Undo();
    check(text() == "aaa\naa", "replace all undo");
    editor.EmptyUndoBuffer();
    check(Search::replaceAll(editor, "a", "b", 0, editor.Length(), 100) < 0 &&
          text() == "aaa\naa" && !editor.CanUndo(), "partial replace under memory pressure");
    editor.SetText("x");
    check(Search::replaceAll(editor, "(x)", R"(\1\u20AC\xE9\\n)", 0, 1) == 1 && text() == "x€é\\n", "replacement escapes");
    editor.SetText(std::string(500000, 'a').c_str());
    editor.SetTargetRange(0, editor.Length());
    check(editor.SearchInTarget(".*") == 0 && editor.TargetEnd() == editor.Length(), "long line regex");
    editor.SetText("one\ntwo\nthree");
    editor.SetSel(8, 0);
    for (int i = 0; i < 2; ++i) toggleLineComments(editor, "//", "", false, true);
    check(text() == "one\ntwo\nthree", "comment toggle lost selection");
    editor.EmptyUndoBuffer();
    editor.AppendText(1, "!");
    const auto history = sessionUndoHistory(editor);
    editor.SetText("one\ntwo\nfour!!");
    editor.EmptyUndoBuffer();
    check(!history.empty() && !restoreSessionUndo(editor, history) && !editor.CanUndo(), "stale history accepted");
    editor.EmptyUndoBuffer();
    editor.SetText(std::string(1100000, 'a').c_str());
    check(sessionUndoHistory(editor).empty(), "large undo serialized");
    editor.SetText("");
    FileRules rules;
    rules.finalNewline = true;
    std::string empty;
    prepareSave(empty, rules, Scintilla::EndOfLine::Lf, editor);
    check(empty.empty(), "empty save added newline");
    editor.SetText("a  \nb\t");
    editor.EmptyUndoBuffer();
    editor.SetSel(3, 1);
    auto staged = text();
    rules.trim = true;
    auto edits = prepareSave(staged, rules, Scintilla::EndOfLine::Lf, editor);
    check(staged == "a\nb\n" && text() == "a  \nb\t" && !editor.CanUndo() &&
          editor.Anchor() == 3 && editor.CurrentPos() == 1, "staging modified the live editor");
    edits.apply(editor);
    check(text() == staged, "save edits differ from written bytes");
    editor.Undo();
    check(text() == "a  \nb\t" && !editor.CanUndo(), "save edits did not undo together");
    editor.Redo();
    check(text() == staged, "could not redo save edits");
    editor.SetText("é語🌙");
    for (int byte = 0; byte < 9; ++byte)
        check(editorCharacterAt(editor, byte) == (byte < 2 ? "é" : byte < 5 ? "語" : "🌙"),
              "script character read split a UTF-8 sequence");
    check(editorCharacterAt(editor, -1).empty() && editorCharacterAt(editor, 9).empty(),
          "script character read outside the document");
    const std::string family = "Noto Sans Mono CJK Japanese Regular 日本語";
    editor.StyleSetFont(0, family.c_str());
    check(editor.StyleGetFont(0) == family, "multibyte font family was truncated");
    editor.SetText("a\rb\nc\n");
    editor.SetEOLMode(Scintilla::EndOfLine::Lf);
    const auto base = std::make_shared<const std::string>("a\n\nc\n");
    auto overlay = CompareGitText(base, text(), false);
    check(Review::revert(editor, overlay, 1) && NormalizeGitText(text()) == *base, "CR-LF splice");
    Review::Session session;
    session.root = root;
    std::ofstream(root / "test.cpp") << "// (\nint func() {\n if (c == '{') return 0;\n return 1;\n}\n";
    std::ofstream(root / "test.py") << "def f():\n    pass\ndef g():\n    return {}\n";
    auto functions = Review::changedFunctions(session, {{"test.cpp", {{4,4}}}, {"test.py", {{4,4}}}}, editor,
        [](const fs::path& file) { return functionDefinition(languageForFile(file.filename().string())); });
    check(functions.size() == 2 && functions.front().line == 2 && functions.back().line == 3, "function ranges");
    configureLanguage(editor, "Julia");
    check(editor.Lexer() == SCLEX_JULIA, "Julia lexer not selected");
    editor.SetText("x('}");
    editor.Colourise(0, -1);
    check(editor.Length() == 4, "Julia EOF");
    for (auto* lexer : {"indent", "abaqus", "freebasic", "blitzbasic", "purebasic"})
    {
        auto* selected = CreateLexer(lexer);
        check(selected != nullptr, "missing lexer");
        editor.SetILexer(selected);
        editor.SetProperty("fold", "1");
        editor.SetText("\n\n\n abc\n   *é,\n*é,Æ\nx=aĆ\n\n");
        editor.Colourise(0, -1);
    }
    editor.SetILexer(nullptr);

    editor.SetUndoCollection(true);
    editor.SetText("copy");
    editor.EmptyUndoBuffer();
    editor.SetSavePoint();
    editor.AppendText(1, "!");
    editor.Undo();
    Draft copy;
    copy.name = "Copy of test";
    copy.text = text();
    check(writeDraft(copy, nullptr), "save copy");
    EditorSession saved;
    auto& entry = saved.files.emplace_back();
    entry.draftPath = copy.path;
    entry.undoHistory = sessionUndoHistory(editor);
    check(!entry.undoHistory.empty(), "missing copy undo");
    Preferences::get().setSession(saved);
    g_object_unref(widget);
}

#ifdef __linux__
static void drainEvents()
{
    for (int i = 0; i < 50 && g_main_context_pending(nullptr); ++i)
        g_main_context_iteration(nullptr, FALSE);
}

static void findMenuButton(GtkWidget* widget, gpointer result)
{
    if (GTK_IS_MENU_BUTTON(widget) && gtk_widget_get_mapped(widget) &&
        gtk_menu_button_get_popup(GTK_MENU_BUTTON(widget)))
        *static_cast<GtkWidget**>(result) = widget;
    if (GTK_IS_CONTAINER(widget))
        gtk_container_foreach(GTK_CONTAINER(widget), findMenuButton, result);
}

static void documents(const fs::path& root)
{
    using namespace RevPadGtk;
    auto* app = createRevPadApplication();
    g_application_set_flags(G_APPLICATION(app), static_cast<GApplicationFlags>(G_APPLICATION_HANDLES_OPEN | G_APPLICATION_NON_UNIQUE));
    check(g_application_register(G_APPLICATION(app), nullptr, nullptr), "register application");
    g_application_activate(G_APPLICATION(app));
    auto* frame = gtk_application_get_active_window(app);
    auto* copy = currentTab(frame);
    check(copy && !copy->file && copy->modified() && copy->editor.CanRedo() && !copy->editor.Modify() &&
          snapshot(*copy) && fs::is_regular_file(copy->draftPath), "lost unsaved copy at save point");

    auto file = root / "reload.txt";
    const std::string original = "hello wide text\r\nsecond line\n";
    std::ofstream(file) << original;
    auto* source = g_file_new_for_path(file.c_str());
    showWindow(app, source);
    g_object_unref(source);
    drainEvents();
    auto* tab = currentTab(frame);
    check(tab && tab != copy && tab->file, "active document");
    auto& editor = tab->editor;
    Preferences::get().setFlag("auto-save", true);
    editor.AppendText(1, "!");
    g_idle_add(+[](gpointer data) -> gboolean {
        auto* frame = GTK_WINDOW(data);
        GdkEventFocus event{};
        event.type = GDK_FOCUS_CHANGE;
        gboolean handled = FALSE;
        g_signal_emit_by_name(frame, "focus-out-event", &event, &handled);
        auto* windows = gtk_window_list_toplevels();
        for (auto* item = windows; item; item = item->next)
            if (GTK_IS_MESSAGE_DIALOG(item->data) &&
                gtk_window_get_transient_for(GTK_WINDOW(item->data)) == frame)
                gtk_dialog_response(GTK_DIALOG(item->data), GTK_RESPONSE_ACCEPT);
        g_list_free(windows);
        return G_SOURCE_REMOVE;
    }, frame);
    reload(nullptr, nullptr, frame);
    check(readBytes(file) == original && !tab->modified() &&
          editor.StringOfRange({0, editor.Length()}) == original, "reload saved the discarded changes");

    editor.SetViewEOL(true);
    editor.SetZoom(12);
    editor.SetMarginWidthN(0, 4000);
    editor.SetTargetRange(0, editor.Length());
    editor.LinesSplit(1);
    check(editor.Length() > static_cast<Scintilla::Position>(original.size()), "split failed");
    editor.Undo();
    check(editor.StringOfRange({0, editor.Length()}) == original, "split undo");

    drainEvents();
    GtkWidget* active = nullptr;
    findMenuButton(GTK_WIDGET(frame), &active);
    check(active != nullptr, "ribbon menu missing");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(active), TRUE);
    drainEvents();
    check(gtk_widget_get_mapped(GTK_WIDGET(gtk_menu_button_get_popup(GTK_MENU_BUTTON(active)))), "menu did not open");
    gtk_widget_destroy(GTK_WIDGET(frame));
    drainEvents();
    g_object_unref(app);
}
#endif

int main()
{
    ReviewPlatform::TempDirectory temp;
    const auto& root = temp.path;
    for (auto key : {"XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_STATE_HOME"})
        g_setenv(key, root.c_str(), true);
    try
    {
        check(ClangProtocol::matchDrive(L"c:\\p\\a.rs", L"C:\\p") == L"C:\\p\\a.rs" &&
              ClangProtocol::matchDrive(L"C:\\p\\a.rs", L"c:\\p") == L"c:\\p\\a.rs" &&
              ClangProtocol::matchDrive(L"c:\\p\\a.rs", L"D:\\p") == L"c:\\p\\a.rs" &&
              ClangProtocol::matchDrive(L"\\\\server\\a.rs", L"C:\\p") == L"\\\\server\\a.rs" &&
              ClangProtocol::matchDrive(L"", L"").empty(), "Definition path lost the workspace drive letter");
        int error = 0;
        previewExpression(std::string(100000, ','), &error);
        check(error != 0, "preview limit");
        check(Search::windowsPattern(std::string(R"(foo[^\n]*\\n\n)")) == R"(foo[^\n]*\\n(?:\r\n|\n\r|\n))", "pattern escapes");
        std::ofstream(root / "a.h") << "\n";
        std::ofstream(root / "b.h") << "\n";
        std::ofstream(root / "includes.cpp") << "#import \"a.h\"\n#include_next \"b.h\"\n";
        check(Includes::Scan(root, root / "includes.cpp", {}, false).edges.size() == 2, "include graph");
        std::string line(479, 'x');
        line += "東京" + std::string(1024 * 1024, 'x');
        const auto preview = searchPreviewMarkup(line, 0, line.size());
        check(preview.size() < 512 && preview.ends_with("</b> …") && g_utf8_validate(preview.c_str(), -1, nullptr),
              "preview did not truncate at a UTF-8 boundary");
        check(searchPreviewMarkup("a<b", 1, 2) == "a<b>&lt;</b>b", "preview escaped markup incorrectly");
        auto log = root / "compiler.log";
        std::ofstream(log, std::ios::binary) << std::string(65535, 'x') << "語" << std::string(85000, 'x');
        std::vector<std::string> lines;
        ReviewPlatform::OutputLine sink = [&](const std::string& value) { lines.push_back(value); };
        ReviewPlatform::OutputCapture capture(log, sink);
        check(capture.poll(), "could not drain compiler output");
        std::ofstream(log, std::ios::binary | std::ios::app) << "end\nnext\n";
        capture.finish();
        check(lines.size() == 2 && lines[0] == std::string(65535, 'x') + " [line truncated]" &&
              lines[1] == "next", "long diagnostic swallowed the next line");
        editorConfig(root);
        files(root);
        git(root);
        if (!gtk_init_check(nullptr, nullptr)) return 77;
        editing(root);
#ifdef __linux__
        documents(root);
#endif
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
