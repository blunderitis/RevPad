#include "EditorTestSupport.h"

namespace EditorTests
{
void checkCore()
{
    std::vector<SnippetField> fields{{7, 0, 3}, {2, 4, 5}, {7, 6, 9}};
    check(snippetOrder(fields, 9) == std::vector<int>{2, 7, 0} && fields.back().start == 9,
          "Sparse or repeated snippet placeholders lost their navigation order");
    fields[0].adjust(1, 5, false, true);
    check(fields[0].start == 0 && fields[0].end == 1, "Overlapping deletion inverted a placeholder");
    fields.back().adjust(9, 3, true, false);
    check(fields.back().start == 12 && fields.back().end == 12, "Editing a field left the final caret behind");

    std::string name, label;
    check(FunctionSignature::ParseSignature("int *resolve (int n)", name, label) && name == "resolve" &&
          label == "resolve (int n)" && FunctionSignature::ParseSignature("x longProperty", name, label) &&
          name == "longProperty" && !FunctionSignature::ParseSignature("(broken)", name, label),
          "Incorrect function or property name");
    check(Indentation::parseWidth("4") == 4 && !Indentation::parseWidth("0") && !Indentation::parseWidth("-1") &&
          !Indentation::parseWidth("3abc") && !Indentation::parseWidth("2147483647") && !Indentation::parseWidth(""),
          "Unsafe indentation width accepted");
    auto wireLength = [](const std::string& headers) {
        std::istringstream input(headers);
        return ClangProtocol::contentLength([&](std::string& line) {
            return ClangProtocol::readHeaderLine(line, [&] { return input.get(); });
        });
    };
    check(wireLength("X: " + std::string(512, 'x') + "\r\nContent-Length: 42\r\n\r\n") == 42 &&
          !wireLength("X: " + std::string(17000, 'x') + "\r\nContent-Length: 42\r\n\r\n") &&
          !wireLength("X: " + std::string(9000, 'x') + "\r\nY: " + std::string(9000, 'y') +
                      "\r\nContent-Length: 42\r\n\r\n") &&
          !wireLength("Content-Length: 42\n\n"), "language server header bounds");
    auto length = [](const char* headers) {
        std::istringstream input(headers);
        return ClangProtocol::contentLength([&](std::string& line) { return bool(std::getline(input, line)); });
    };
    check(length("Content-Type: json\ncontent-length:\t42 \n\n") == 42, "Valid clangd headers rejected");
    for (auto headers : {"", "Content-Length: 42\n", "Content-Length: 1\nContent-Length: 2\n\n",
                         "Content-Length: 1x\n\n", "Content-Length: 0\n\n", "Content-Length: 999999999999999999999999\n\n",
                         "Content-Length: -1\n\n", "Content-Length: 67108865\n\n"})
        check(!length(headers), "Invalid clangd headers accepted");
    check(ClangProtocol::integer(0) == 0 && !ClangProtocol::integer(-1) && !ClangProtocol::integer(1.5) &&
          !ClangProtocol::integer(1e30), "Invalid source coordinates accepted");

    using namespace std::string_view_literals;
    auto records = "R  dir/new\nfile\0old file\0 C copy\0original\0??  leading space\0"sv;
    check(gitStatusKind('R', 'M') == 'R' && gitStatusKind('A', 'M') == 'A' && gitStatusKind('A', 'D') == 'D' &&
          gitStatusKind('A', 'A') == 'U' && gitStatusKind('D', 'D') == 'U' && gitStatusKind('U', 'D') == 'U',
          "Mixed staged and unstaged changes should have one consistent status");
    auto moved = nextGitStatus(records);
    auto copied = nextGitStatus(records);
    auto added = nextGitStatus(records);
    check(moved && moved->renamed() && moved->path == "dir/new\nfile" && moved->original == "old file" &&
          copied && !copied->renamed() && copied->original == "original" &&
          added && added->path == " leading space" && records.empty(), "Git porcelain paths lost record boundaries");
    for (auto bad : {" M "sv, " M x"sv, " M!name\0"sv, "R  new\0"sv, "R  new\0old"sv, " C a\0\0"sv})
        check(!nextGitStatus(bad), "Incomplete Git status entry accepted");

    std::atomic_bool stop{false};
    const auto base = std::make_shared<const std::string>("one\ntwo\nthree\n");
    const auto overlay = CompareGitText(base, "1\r\ntwo\r\n3\r\n", stop);
    check(overlay.hunks.size() == 2 && overlay.adjacentLine(0, true) == 2 && overlay.adjacentLine(2, false) == 0 &&
          overlay.adjacentLine(2, true) < 0 && overlay.adjacentLine(0, false) < 0, "Diff navigation wrapped or skipped a hunk");
    check(CompareGitText(base, std::string("a\0b", 3), stop).hunks.empty(), "Binary file received a Git overlay");
    stop = true;
    check(CompareGitText(base, "changed", stop).hunks.empty(), "Cancelled comparison returned changes");

    auto read = [](const std::wstring& data) {
        std::wistringstream input(data);
        return readTabState(input, [](const std::wstring& encoded, std::string& decoded) {
            decoded = "a";
            return encoded == L"YQ==";
        });
    };
    const std::wstring header = L"0*0*0*1*0*0*640*5*";
    const auto serialized = header + L"2*1*4*1*1*0*-1*256*0*YQ==*";
    const auto state = read(serialized);
    check(state && state->m_lineStateVector == std::vector<Scintilla::Line>{1, 4} &&
          state->m_undoData.m_actions.size() == 1, "Tab transfer duplicated folds or lost history");
    for (size_t n = 0; n < serialized.size(); ++n)
        check(!read(serialized.substr(0, n)), "Truncated tab state accepted");
    for (auto tail : {L"-1*0*", L"2147483647*", L"0*999999999999999999999*", L"0*0*extra",
                      L"0*1*2*0*-1*0*0*YQ==*", L"0*1*1*0*-1*0*0*bad*"})
        check(!read(header + tail), "Malformed tab state accepted");
}

void checkEditing(Scintilla::ScintillaCall& editor)
{
    auto text = [&] { return editor.StringOfRange({0, editor.Length()}); };
    auto oldMode = editor.EOLMode();
    editor.SetEOLMode(Scintilla::EndOfLine::CrLf);
    for (auto current : {"a\r\nnew\r\nc\r\n", "a\r\nc\r\n", "a\r\nb\r\nc\r\nnew", "", "a\r\nb\r\nc"})
    {
        editor.SetText(current);
        editor.EmptyUndoBuffer();
        auto base = std::make_shared<const std::string>("a\nb\nc\n");
        auto diff = CompareGitText(base, current, false);
        check(diff.hunks.size() == 1 && Review::revert(editor, diff, diff.hunks.front().line) &&
              text() == "a\r\nb\r\nc\r\n", "Revert lost deleted content, CRLF or final newline");
        editor.Undo();
        check(text() == current && !editor.CanUndo(), "Reverting a hunk was not a single undo step");
        editor.SetText("other text");
        check(!Review::revert(editor, diff, diff.hunks.front().line), "A stale diff modified a new buffer");
    }
    editor.SetEOLMode(oldMode);
    editor.SetText("a()b()");
    std::vector<std::string> names;
    FunctionSignature::ForEach(editor, R"([a-z]\(\))", {}, [&](auto, auto name, auto) { names.push_back(name); });
    check(names == std::vector<std::string>{"a", "b"}, "Adjacent function declarations were skipped");
    FunctionSignature::ForEach(editor, "$", {}, [&](auto, auto, auto) { check(false, "Empty function listed"); });

    editor.SetText("é;}  named()");
    Scintilla::Position definition = -1;
    FunctionSignature::ForEach(editor, R"([;} ]+[a-z]+\(\))", {}, [&](auto pos, auto name, auto) {
        if (name == "named")
            definition = pos;
    });
    check(definition >= 0 && editor.StringOfRange({definition, editor.Length()}) == "named()",
          "Function navigation included a separator or lost the UTF-8 byte offset");

    editor.SetText("outer\ninner\nbody\nend");
    Folding::ensureStyled(editor);
    using Scintilla::FoldLevel;
    const auto base = static_cast<int>(FoldLevel::Base);
    const auto header = static_cast<int>(FoldLevel::HeaderFlag);
    editor.SetFoldLevel(0, static_cast<FoldLevel>(base | header));
    editor.SetFoldLevel(1, static_cast<FoldLevel>((base + 4) | header));
    editor.SetFoldLevel(2, static_cast<FoldLevel>(base + 8));
    editor.SetFoldLevel(3, FoldLevel::Base);
    auto label = [](auto count) { return std::to_string(count); };
    Folding::toggleLevel(editor, 1, label);
    check(editor.FoldExpanded(0) && !editor.FoldExpanded(1), "Nested fold relied on consecutive lexer levels");
    Folding::toggleLevel(editor, 1, label);
    Folding::toggleLevel(editor, 0, label);
    check(!editor.FoldExpanded(0) && editor.FoldExpanded(1), "Level zero did not select the outer fold");
    Folding::toggleLevel(editor, 0, label);
    editor.SetText("éaaaa!");
    editor.EmptyUndoBuffer();
    editor.SetSearchFlags(Scintilla::FindOption::None);
    check(Search::replaceAll(editor, "a", "aaa", 2, 4) == 2 && text() == "éaaaaaaaa!",
          "Replace All skipped an adjacent match or escaped the selection");
    editor.Undo();
    check(text() == "éaaaa!" && !editor.CanUndo(), "Replace All did not undo as a unit");
    editor.SetReadOnly(true);
    check(!Search::replaceAll(editor, "a", "", 0, editor.Length()) && text() == "éaaaa!", "Read-only replacement succeeded");
    editor.SetReadOnly(false);
    editor.SetText("é\r\nb");
    editor.SetSearchFlags(Scintilla::FindOption::RegExp);
    check(Search::replaceAll(editor, "$", "!", 0, editor.Length()) == 2 && text() == "é!\r\nb!",
          "Zero-width replacement damaged CRLF or repeated at EOF");
    editor.SetSearchFlags(Scintilla::FindOption::None);
    editor.SetText("abc");
    editor.EmptyUndoBuffer();
    editor.AppendText(1, "x");
    const auto history = sessionUndoHistory(editor);
    const auto encoded = history.find("eA==");
    check(encoded != std::string::npos, "Missing undo text in saved history");
    auto corrupt = history;
    corrupt.insert(encoded, "!");
    check(!restoreSessionUndo(editor, corrupt) && !restoreSessionUndo(editor, history.substr(0, history.size() / 2)),
          "Corrupt session data restored");
    check(!EditorHistory::Restore(editor, {{0, 3, "x"}}, 2, 0, -1) &&
          !EditorHistory::Restore(editor, {{1, -1, "x"}}, 0, 0, -1) &&
          !EditorHistory::Restore(editor, {{0, 4, "x"}}, 1, 0, -1) &&
          !EditorHistory::Restore(editor, {{1, 4, "x"}}, 0, 0, -1) &&
          !EditorHistory::Restore(editor, {{2, 0, "x"}}, 0, 0, -1), "Invalid undo or redo state accepted");
    editor.Undo();
    check(text() == "abc", "Invalid restore replaced live undo history");
    editor.Redo();
    check(restoreSessionUndo(editor, history), "Valid history could not be restored after corruption");
    editor.EmptyUndoBuffer();
}

struct Fixture
{
    fs::path home;
    Fixture()
    {
        // GIO requires the trash and source to share the home filesystem.
        auto directory = (fs::path(g_get_home_dir()) / ".revpad-test-XXXXXX").string();
        check(g_mkdtemp(directory.data()), "Could not create fixture");
        home = directory;
        g_setenv("XDG_CONFIG_HOME", (home / "config").c_str(), TRUE);
        g_setenv("XDG_DATA_HOME", (home / "data").c_str(), TRUE);
        g_setenv("GSETTINGS_BACKEND", "memory", TRUE);
    }
    ~Fixture() { std::error_code ec; fs::remove_all(home, ec); }
};

void checkReview(const fs::path& home)
{
    auto root = home / "review workspace";
    fs::create_directory(root);
    std::ofstream(root / "first.cpp") << "int area(int width,int height) {\n if(width>37) return width*height;\n return width+1;\n}\n";
    std::ofstream(root / "second.cpp") << "int copy(int w,int h) {\n if(w>37) return w*h;\n return w+1;\n}\n";
    auto* app = createRevPadApplication();
    g_application_set_flags(G_APPLICATION(app), static_cast<GApplicationFlags>(G_APPLICATION_HANDLES_OPEN | G_APPLICATION_NON_UNIQUE));
    check(g_application_register(G_APPLICATION(app), nullptr, nullptr), "Could not register review application");
    open(app, root);
    auto* frame = gtk_application_get_active_window(app);
    g_action_group_activate_action(G_ACTION_GROUP(frame), "review", nullptr);
    auto* dialog = GTK_WIDGET(g_object_get_data(G_OBJECT(frame), "code-review"));
    check(dialog, "The review action did not open a review window");
    auto* showAll = GTK_TOGGLE_BUTTON(childOfType(dialog, GTK_TYPE_CHECK_BUTTON));
    auto* view = GTK_TREE_VIEW(childOfType(dialog, GTK_TYPE_TREE_VIEW));
    waitFor([&] { return !gtk_widget_get_sensitive(GTK_WIDGET(showAll)); }, "Non-Git review did not finish", 25);
    check(gtk_toggle_button_get_active(showAll), "Non-Git review did not show all findings");
    auto* model = gtk_tree_view_get_model(view);
    GtkTreeIter iter;
    bool duplicate = false;
    for (bool valid = gtk_tree_model_get_iter_first(model, &iter); valid; valid = gtk_tree_model_iter_next(model, &iter))
    {
        char* kind = nullptr;
        gtk_tree_model_get(model, &iter, 0, &kind, -1);
        duplicate = g_str_equal(kind, "Possible duplicate");
        g_free(kind);
        if (duplicate) break;
    }
    check(duplicate, "Code Review did not display the duplicate pair");
    gtk_tree_selection_select_iter(gtk_tree_view_get_selection(view), &iter);
    auto* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(childOfType(dialog, GTK_TYPE_TEXT_VIEW)));
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(buffer, &start, &end);
    auto* text = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
    bool both = g_strstr_len(text, -1, "first.cpp:1") && g_strstr_len(text, -1, "second.cpp:1") &&
                g_strstr_len(text, -1, "int area") && g_strstr_len(text, -1, "int copy");
    g_free(text);
    check(both, "Review selection did not preview both source locations");
    gtk_widget_destroy(dialog);
    gtk_widget_destroy(GTK_WIDGET(frame));
    g_object_unref(app);
}

void checkLanguageServers(GtkApplication* app, GtkWindow* frame, GtkNotebook* book, const fs::path& directory)
{
    fs::create_directories(directory / "src");
    // Use one root for both languages. Switching files must switch servers.
    for (bool rust : {true, false})
    {
        const auto exe = ReviewPlatform::findTool(rust ? "rust-analyzer" : "gopls");
        if (exe.empty() || ReviewPlatform::findTool(rust ? "cargo" : "go").empty()) continue;
        // A rustup proxy can be on PATH even without the component installed.
        if (ReviewPlatform::run(exe, {rust ? "--version" : "version"}, directory, directory / "version", false).code) continue;
        const auto main = directory / (rust ? "src/main.rs" : "main.go");
        const auto other = directory / (rust ? "src/helper.rs" : "helper.go");
        std::ofstream(directory / (rust ? "Cargo.toml" : "go.mod")) << (rust ?
            "[package]\nname='navigation'\nversion='0.1.0'\nedition='2021'\n" : "module example.test/navigation\n\ngo 1.20\n");
        const std::string source = rust ? "mod helper;\nfn main() { helper::sample(); }\n" :
                                          "package main\nfunc main() { sample() }\n";
        std::ofstream(main) << source;
        std::ofstream(other) << (rust ? "pub fn sample() {}\n" : "package main\nfunc sample() {}\n");
        open(app, directory);
        open(app, main);
        editor(book).GotoPos(static_cast<Scintilla::Position>(source.find("sample") + 1));
        struct Observed { bool peek = false, references = false; } observed;
        auto timer = g_timeout_add(50, +[](gpointer data) -> gboolean {
            auto& seen = *static_cast<Observed*>(data);
            auto* windows = gtk_window_list_toplevels();
            for (auto* item = windows; item; item = item->next)
            {
                auto* widget = GTK_WIDGET(item->data);
                if (!GTK_IS_DIALOG(widget) || !gtk_widget_get_visible(widget)) continue;
                auto* dialog = GTK_DIALOG(widget);
                const auto* title = gtk_window_get_title(GTK_WINDOW(widget));
                if (g_strcmp0(title, "Peek Definition") == 0) seen.peek = true;
                else if (g_strcmp0(title, "Symbol Locations") == 0)
                {
                    auto* view = GTK_TREE_VIEW(childOfType(widget, GTK_TYPE_TREE_VIEW));
                    seen.references = view && gtk_tree_model_iter_n_children(gtk_tree_view_get_model(view), nullptr) >= 2;
                }
                else if (!gtk_dialog_get_widget_for_response(dialog, GTK_RESPONSE_CLOSE)) continue;
                gtk_dialog_response(dialog, GTK_RESPONSE_CANCEL);
            }
            g_list_free(windows);
            return G_SOURCE_CONTINUE;
        }, &observed);
        for (auto action : {"peek", "references", "definition"})
            g_action_group_activate_action(G_ACTION_GROUP(frame), action, nullptr);
        g_source_remove(timer);
        check(observed.peek && observed.references &&
              std::string_view(gtk_window_get_title(frame)).find(other.filename().string()) != std::string_view::npos,
              rust ? "rust-analyzer failed the cross-file navigation test" : "gopls failed the cross-file navigation test");
    }
}

void checkLanguageDetection(Scintilla::ScintillaCall& scratch)
{
    auto detect = [&](std::string_view name, std::string_view text, std::string_view expected) {
        scratch.ClearAll();
        scratch.AddText(text.size(), text.data());
        auto actual = detectDocumentLanguage(name, {}, scratch);
        if (actual != expected)
            throw std::runtime_error("Language detection for " + std::string(name) + " expected '" +
                                     std::string(expected) + "', got '" + std::string(actual) + "'");
    };
    detect("native", "/* license */\r\n# include <stdio.h>\r\n", "C/C++");
    detect("native.unknown", "// test\nint main(void) { return 0; }", "C/C++");
    detect("native", "namespace geometry {\nclass Point {};\n}", "C/C++");
    detect("rust", "// test\npub async fn start() {}", "Rust");
    detect("rust", "#[derive(Debug)]\npub struct Point(i32, i32);", "Rust");
    detect("rust", "use std::io;\nfn main() {}", "Rust");
    detect("go", "//go:build linux\n\npackage main\n", "Go");
    detect("go", "package geometry\nfunc Area(w, h int) int { return w*h }", "Go");
    detect("go", "package geometry\n\nconst Dimensions = 2", "Go");
    detect("script", "#!/usr/bin/env -S python3.12 -u\n", "Python");
    detect("script", "def one(): pass", "Python");
    detect("script", "async def one() -> int:\n    return 1", "Python");
    detect("script", "<?php echo 42;", "PHP");
    detect("script", "#! /bin/bash\n", "Bash");
    detect("script", "#!/usr/bin/env node\n", "JavaScript");
    detect("script", "#!/usr/bin/env -S guile -s\n", "Scheme");
    detect("script", "\xEF\xBB\xBF#!r6rs\n", "Scheme");
    detect("script", "#lang scheme\n", "Scheme");
    detect("library", "#| package main |#\n ; comment\n (define-library (sample lib)\n", "Scheme");
    detect("script.unknown", "(import (scheme base) (scheme write))\n", "Scheme");
    detect("lib.SLD", "", "Scheme");
    detect("script.scm", "", "Scheme");
    detect("script.lisp", "(define x 123)", "Lisp");
    detect("source.rs", "(define x 123)", "Rust");
    detect("Makefile", "fn main() {}", "Makefile");
    detect("empty", "", "");
    detect("notes", "How to use (define x 42) in a program\n", "");
    detect("notes", "/*\n#include <vector>\n*/\n; (define x 1)\n// fn main() {}", "");
    detect("notes", "(define-something-else x)", "");
    detect("notes", "def broken(", "");
    detect("notes", "#!/usr/bin/env pythonista", "");
    detect("notes", "```rust\nfn main() {}\n```", "");
    detect("notes", std::string(16384, ' ') + "(define x 1)", "");
    detect("binary", std::string("fn main() {}") + '\0', "");
}

void checkProjectTools(const fs::path& home)
{
    // Exercise both early exits while the child is still producing output.
    auto* before = g_main_context_get_thread_default();
    for (bool cancel : {false, true})
    {
        std::atomic_bool stopped{false};
        bool handled = false;
        try
        {
            ReviewPlatform::run("/bin/sh", {"-c", "printf 'ready\\n'; sleep 5"}, home, home / "test.log", stopped,
                [&](const std::string& line) {
                    check(line == "ready", "Unexpected process output");
                    if (!cancel) throw std::runtime_error("Cannot display diagnostic");
                    stopped = true;
                });
        }
        catch (const std::runtime_error& error)
        {
            handled = std::string_view(error.what()) == (cancel ? "Cancelled" : "Cannot display diagnostic");
        }
        check(handled && g_main_context_get_thread_default() == before, "Failed build leaked its event context or error");
    }
    std::string output;
    const auto command = ReviewPlatform::run("/bin/sh", {"-c", "printf 'first\\r\\nlast'"}, home,
        home / "test.log", false, [&](const std::string& line) { output += "[" + line + "]"; });
    check(!command.code && output == "[first][last]", "Retry lost the last partial line or included old output");

    const auto rulesDir = home / "widths";
    fs::create_directories(rulesDir);
    std::ofstream(rulesDir / ".editorconfig") << "root = true\n[*]\nindent_size = 2147483647\ntab_width = 0\n"
                                              "[valid.cpp]\nindent_size = tab\ntab_width = 6\n";
    auto rulesFor = [&](const char* name) {
        auto* file = g_file_new_for_path((rulesDir / name).c_str());
        auto rules = fileRules(file);
        g_object_unref(file);
        return rules;
    };
    auto invalid = rulesFor("invalid.cpp");
    auto valid = rulesFor("valid.cpp");
    check(invalid.indent == 0 && invalid.tabWidth == Indentation::defaultWidth &&
          (valid.indent == 0 || valid.indent == 6) && valid.tabWidth == 6,
          "EditorConfig supplied an unsafe width or broke indent_size=tab");
    auto root = home / "mixed project";
    fs::create_directories(root / "native");
    fs::create_directories(root / "rust/src");
    fs::create_directories(root / "go");
    std::ofstream(root / "native/CMakeLists.txt") << "cmake_minimum_required(VERSION 3.15)\nproject(example LANGUAGES CXX)\nadd_executable(example main.cpp)\n";
    std::ofstream(root / "Cargo.toml") << "[workspace]\nmembers=['rust']\nresolver='2'\n";
    std::ofstream(root / "rust/Cargo.toml") << "[package]\nname='example'\nversion='0.1.0'\nedition='2021'\n";
    std::ofstream(root / "go/go.mod") << "module example.test/app\n\ngo 1.20\n";
    const auto c = root / "small.c";
    std::ofstream(c) << "int main() {\nreturn missing;\n}\n";
    const auto cpp = root / "native/main.cpp", rust = root / "rust/src/main.rs", go = root / "go/main.go";
    std::ofstream(cpp) << "int main() {\nreturn missing;\n}\n";
    std::ofstream(rust) << "fn main() {\nlet _ = missing;\nlet _: Option<i32> = None; let _ = r\"raw\"; if false { println!(\"{}\", 42); } // note\n}\n";
    std::ofstream(go) << "package main\nfunc main() { _ = missing }\nvar sample = `raw`\nfunc more(v int) { if true { println(42) } } // note\n";
    check(LanguageServer::projectRoot(root, rust) == root / "rust" && LanguageServer::projectRoot(root, go) == root / "go" &&
          LanguageServer::projectRoot(root, cpp) == root, "Mixed-language lookup selected the wrong project");
    auto* app = createRevPadApplication();
    g_application_set_flags(G_APPLICATION(app), static_cast<GApplicationFlags>(G_APPLICATION_HANDLES_OPEN | G_APPLICATION_NON_UNIQUE));
    check(g_application_register(G_APPLICATION(app), nullptr, nullptr), "Could not register build test");
    open(app, root);
    auto* frame = gtk_application_get_active_window(app);
    auto* book = GTK_NOTEBOOK(childOfType(GTK_WIDGET(frame), GTK_TYPE_NOTEBOOK));
    for (const auto& file : {c, cpp, rust, go})
    {
        open(app, file);
        auto sci = editor(book);
        sci.Colourise(0, -1);
        if (file == rust || file == go)
        {
            auto text = sci.StringOfRange({0, sci.Length()});
            auto checkColor = [&](const char* token, int expected) {
                auto pos = text.find(token);
                if (pos == text.npos || sci.StyleGetFore(sci.StyleIndexAt(pos)) != expected)
                    throw std::runtime_error(file.string() + " has incorrect syntax color for " + token);
            };
            check(sci.StyleGetBack(sci.StyleAt(0)) == 0x1F1F1F, "Incorrect Dark Modern background");
            checkColor(file == rust ? "fn" : "package", 0xD69C56);
            checkColor("raw", 0x7891CE);
            checkColor("if", 0xC086C5);
            checkColor("println", 0xAADCDC);
            checkColor("42", 0xA8CEB5);
            checkColor("// note", 0x55996A);
            checkColor(file == go ? "int)" : "Option", 0xB0C94E);
            if (file == go)
            {
                auto pos = text.find("println");
                sci.SetSel(pos, pos + 7);
                g_action_group_activate_action(G_ACTION_GROUP(frame), "copy-formatted", nullptr);
                auto* clipboard = gtk_widget_get_clipboard(GTK_WIDGET(frame), GDK_SELECTION_CLIPBOARD);
                auto* copied = gtk_clipboard_wait_for_text(clipboard);
                check(copied && std::string_view(copied) == "println", "Formatted copy lost the Go built-in");
                g_free(copied);
            }
        }
        else
            check(sci.StyleGetFore(sci.StyleAt(0)) == 0x727BFF, "Incorrect C/C++ keyword color");
        const char* tool = file == c ? "clang" : file == cpp ? "cmake" : file == rust ? "cargo" : "go";
        if (ReviewPlatform::findTool(tool).empty()) continue;
        g_action_group_activate_action(G_ACTION_GROUP(frame), "build-project", nullptr);
        auto* dialog = GTK_WIDGET(g_object_get_data(G_OBJECT(frame), "project-build"));
        check(dialog, "Build action did not open its output");
        auto* view = GTK_TREE_VIEW(childOfType(dialog, GTK_TYPE_TREE_VIEW));
        auto* model = gtk_tree_view_get_model(view);
        GtkTreeIter iter;
        waitFor([&] {
            for (bool valid = gtk_tree_model_get_iter_first(model, &iter); valid; valid = gtk_tree_model_iter_next(model, &iter))
            {
                gchar* location = nullptr;
                gtk_tree_model_get(model, &iter, 2, &location, -1);
                bool match = location && file.string() + ":2" == location;
                g_free(location);
                if (match) return true;
            }
            auto* status = GTK_LABEL(childOfType(dialog, GTK_TYPE_LABEL));
            if (std::string_view(gtk_label_get_text(status)).starts_with("Build failed"))
            {
                for (bool valid = gtk_tree_model_get_iter_first(model, &iter); valid; valid = gtk_tree_model_iter_next(model, &iter))
                {
                    gchar* detail = nullptr;
                    gtk_tree_model_get(model, &iter, 1, &detail, -1);
                    std::cerr << detail << '\n';
                    g_free(detail);
                }
                throw std::runtime_error("No navigable diagnostic for " + file.string());
            }
            return false;
        }, "Build output did not link the expected compiler error", 90);
        gtk_tree_selection_select_iter(gtk_tree_view_get_selection(view), &iter);
        auto* path = gtk_tree_model_get_path(model, &iter);
        gtk_tree_view_row_activated(view, path, gtk_tree_view_get_column(view, 0));
        gtk_tree_path_free(path);
        check(sci.LineFromPosition(sci.CurrentPos()) == 1, "Build diagnostic opened the wrong source line");
        gtk_widget_destroy(dialog);
    }
    checkLanguageServers(app, frame, book, home / "navigation");
    gtk_widget_destroy(GTK_WIDGET(frame));
    g_object_unref(app);
    std::atomic_bool stop{false};
    git(root, {"init", "-q"});
    // Keep compiler-generated artifacts out of this workspace review.
    std::ofstream(root / ".gitignore") << "build/\ntarget/\n";
    std::ofstream(rust) << "fn main() {\n let unused_name = 42;\n}\n";
    std::ofstream(go) << "package main\nfunc main() { return; println(42) }\n";
    std::ofstream(c) << "int main(void) {return 0;}\n";
    std::ofstream(cpp) << "int main() {}\n";
    for (const auto& file : {c, cpp, rust, go})
    {
        const char* tool = file == c ? "clang" : file == cpp ? "cmake" : file == rust ? "cargo" : "go";
        if (ReviewPlatform::findTool(tool).empty()) continue;
        check(BuildProject(root, file, stop, [](Finding) {}, [](auto) {}) == L"Build succeeded",
              "A valid fixture project failed to build");
    }
    std::ofstream(root / "native/CMakeLists.txt", std::ios::app) <<
        "enable_testing()\nadd_test(NAME example COMMAND example)\n";
    for (const auto& file : {cpp, rust, go})
    {
        const auto tool = file == cpp ? "ctest" : file == rust ? "cargo" : "go";
        if (ReviewPlatform::findTool(tool).empty()) continue;
        bool invoked = false;
        auto success = BuildProject(root, file, stop, [&](Finding finding) {
            if (finding.kind == L"Command" && finding.detail.starts_with(Wide(tool))) invoked = true;
        }, [](auto) {}, true);
        check(invoked && success == L"Tests passed", "Project test runner did not run the expected test tool");
        auto test = file == go ? root / "go/main_test.go" : file;
        if (file == go)
            std::ofstream(test) << "package main\nimport \"testing\"\nfunc TestFail(t *testing.T) { t.Error(\"fail\") }\n";
        else if (file == rust)
            std::ofstream(test, std::ios::app) << "#[test]\nfn fail() { panic!(\"fail\"); }\n";
        else
            std::ofstream(test) << "#include <stdio.h>\nint main() { puts(\"main.cpp:2: test failed\"); return 1; }\n";
        bool jump = false;
        auto failed = BuildProject(root, file, stop, [&](Finding finding) {
            if (finding.first.file == test && finding.first.line == (file == cpp ? 2 : file == rust ? 5 : 3)) jump = true;
        }, [](auto) {}, true);
        check(jump && failed.starts_with(L"Tests failed"), "Test failure did not provide a navigable source line");
        if (file == rust || file == go)
        {
            const bool cargo = file == rust;
            const auto name = cargo ? "accept" : "TestAccept";
            std::ofstream(test, std::ios::app) << (cargo ?
                "mod units {\n#[test]\nfn accept() {}\n#[test]\nfn accept_extra() { panic!(\"wrong test\"); }\n}\n" :
                "func TestAccept(t *testing.T) {}\nfunc TestAcceptExtra(t *testing.T) { t.Error(\"wrong test\") }\n");
            auto focused = BuildProject(root, test, stop, [](Finding) {}, [](auto) {}, true, name);
            check(focused == L"Tests passed", "Run Test at Caret ran another test or could not resolve the selected test");
            std::ofstream(test, std::ios::app) << (cargo ?
                "#[test]\n#[ignore]\nfn skipped() {}\n" :
                "func TestSkipped(t *testing.T) { t.Skip() }\n");
            auto skipped = BuildProject(root, test, stop, [](Finding) {}, [](auto) {}, true, cargo ? "skipped" : "TestSkipped");
            check(skipped.starts_with(L"The selected test did not run"), "Skipped test was reported as passing");
            if (cargo)
            {
                std::ofstream(test, std::ios::app) << "#[test]\nfn accept() {}\n";
                auto ambiguous = BuildProject(root, test, stop, [](Finding) {}, [](auto) {}, true, name);
                check(ambiguous.starts_with(L"Several tests"), "Ambiguous Rust test names should require a choice");
            }
        }
        if (file == go) fs::remove(test);
        if (file == rust) std::ofstream(test) << "fn main() {\n let unused_name = 42;\n}\n";
    }
    auto cmake = ReviewPlatform::findTool("cmake");
    if (!cmake.empty())
    {
        // The child's first line must arrive while its subprocess is still running.
        std::ofstream(root / "slow.cmake") << "message(STARTED)\nexecute_process(COMMAND \"${CMAKE_COMMAND}\" -E sleep 15)\n";
        auto start = g_get_monotonic_time();
        try
        {
            ReviewPlatform::run(cmake, {"-P", "slow.cmake"}, root, home / "slow.log", stop, [&](const std::string& line) {
                if (line == "STARTED") stop = true;
            });
        }
        catch (const std::runtime_error&) { if (!stop) throw; }
        check(stop && g_get_monotonic_time() - start < 10 * G_TIME_SPAN_SECOND, "Build output or cancellation was delayed");
        stop = false;
    }
    bool inGit = false, rustFinding = false, goFinding = false;
    Scan(root, {}, stop, inGit, [&](Finding f) {
        if (!f.first.changed || f.first.line != 2) return;
        rustFinding |= f.kind == L"Clippy" && root / f.first.file == rust;
        goFinding |= f.kind == L"Go vet" && root / f.first.file == go;
    }, [](auto) {});
    if (!ReviewPlatform::findTool("cargo-clippy").empty()) check(rustFinding, "Missing changed-line Clippy finding");
    if (!ReviewPlatform::findTool("go").empty()) check(goFinding, "Missing changed-line Go vet finding");
}

void checkTrash(GtkApplication* app, GtkWindow* frame, GtkNotebook* book, const fs::path& root)
{
    auto action = [frame](const char* command) { g_action_group_activate_action(G_ACTION_GROUP(frame), command, nullptr); };
    auto trashFile = root / "trash-me.txt";
    std::ofstream(trashFile) << "trash fixture";
    open(app, trashFile);
    auto trashEditor = editor(book);
    action("auto-save");
    trashEditor.InsertText(0, "saved ");
    auto autoSavePage = gtk_notebook_get_current_page(book);
    gtk_notebook_set_current_page(book, 0);
    std::string firstWord;
    std::ifstream(trashFile) >> firstWord;
    check(!trashEditor.Modify() && firstWord == "saved", "Auto Save did not save the outgoing tab");
    gtk_notebook_set_current_page(book, autoSavePage);
    trashEditor.InsertText(0, "buffer ");
    std::ofstream(trashFile) << "external replacement";
    gtk_notebook_set_current_page(book, 0);
    std::ifstream(trashFile) >> firstWord;
    check(trashEditor.Modify() && firstWord == "external", "Auto Save overwrote an external change or cleared the edit");
    gtk_notebook_set_current_page(book, autoSavePage);
    action("auto-save");
    trashEditor.Undo();
    auto trashTab = gtk_notebook_get_current_page(book);
    auto replyToTrash = [](int response) {
        g_idle_add(+[](gpointer data) -> gboolean {
            auto* windows = gtk_window_list_toplevels();
            for (auto* item = windows; item; item = item->next)
                if (GTK_IS_MESSAGE_DIALOG(item->data) && gtk_widget_get_visible(GTK_WIDGET(item->data)))
                    gtk_dialog_response(GTK_DIALOG(item->data), GPOINTER_TO_INT(data));
            g_list_free(windows);
            return G_SOURCE_REMOVE;
        }, GINT_TO_POINTER(response));
    };
    replyToTrash(GTK_RESPONSE_CANCEL);
    action("delete-file");
    check(fs::exists(trashFile) && gtk_notebook_get_current_page(book) == trashTab,
          "Cancelling Move File to Trash changed the tab or file");
    auto pagesBeforeTrash = gtk_notebook_get_n_pages(book);
    replyToTrash(GTK_RESPONSE_ACCEPT);
    action("delete-file");
    check(!fs::exists(trashFile) && gtk_notebook_get_n_pages(book) == pagesBeforeTrash - 1,
          "Moving a file to Trash did not close its tab and remove its directory entry");
}

std::vector<GtkButton*> workspaceButtons(GtkWidget* pane, const char* name = nullptr)
{
    auto* headers = childOfType(pane, GTK_TYPE_BOX, "workspace-folders");
    check(headers, "Missing workspace headers");
    std::vector<GtkButton*> buttons;
    auto* children = gtk_container_get_children(GTK_CONTAINER(headers));
    for (auto* child = children; child; child = child->next)
    {
        auto* button = childOfType(GTK_WIDGET(child->data), name ? GTK_TYPE_BUTTON : GTK_TYPE_TOGGLE_BUTTON, name);
        check(button, "Missing workspace row button");
        buttons.push_back(GTK_BUTTON(button));
    }
    g_list_free(children);
    return buttons;
}

void checkClosingWorkspaces(GtkWidget* pane)
{
    auto& prefs = Preferences::get();
    auto folders = prefs.workspaceFolders();
    auto recents = prefs.recentItems(true);
    auto* active = workspaceFolder(pane);
    auto* contents = gtk_widget_get_parent(childOfType(pane, GTK_TYPE_STACK));
    gtk_button_clicked(workspaceButtons(pane).back());
    gtk_button_clicked(workspaceButtons(pane, "workspace-close").front());
    check(workspaceFolder(pane) == active && !gtk_widget_get_visible(contents) &&
          prefs.workspaceFolders() == std::vector<std::string>{folders.back()} && prefs.lastFolder() == folders.back(),
          "Closing an inactive workspace changed the active folder or unfolded it");

    auto* older = g_file_new_for_uri(folders.front().c_str());
    setWorkspaceFolder(pane, older);
    g_object_unref(older);
    gtk_button_clicked(workspaceButtons(pane).back());
    gtk_button_clicked(workspaceButtons(pane, "workspace-close").back());
    auto* expected = g_file_new_for_uri(folders.back().c_str());
    check(workspaceFolder(pane) && g_file_equal(workspaceFolder(pane), expected) && gtk_widget_get_visible(contents) &&
          prefs.lastFolder() == folders.back() && workspaceButtons(pane).size() == 1,
          "Closing the folded active workspace did not expand the previous folder");
    g_object_unref(expected);
    gtk_button_clicked(workspaceButtons(pane, "workspace-close").front());
    check(!workspaceFolder(pane) && workspaceReview(pane).root.empty() && !gtk_widget_get_visible(pane) &&
          workspaceButtons(pane).empty() && prefs.workspaceFolders().empty() && prefs.lastFolder().empty(),
          "Closing the last workspace left the pane or review session active");
    check(prefs.recentItems(true).size() == recents.size() && prefs.pinned("folders", folders.front()),
          "Closing a workspace removed a recent folder or pin");
}

void checkSession(bool restart)
{
    auto* app = createRevPadApplication();
    g_application_set_flags(G_APPLICATION(app), static_cast<GApplicationFlags>(G_APPLICATION_HANDLES_OPEN | G_APPLICATION_NON_UNIQUE));
    check(g_application_register(G_APPLICATION(app), nullptr, nullptr), "Could not register session application");
    if (restart)
    {
        g_application_activate(G_APPLICATION(app));
        auto* frame = gtk_application_get_active_window(app);
        auto* book = GTK_NOTEBOOK(childOfType(GTK_WIDGET(frame), GTK_TYPE_NOTEBOOK));
        check(gtk_notebook_get_n_pages(book) == 3 && gtk_notebook_get_current_page(book) == 0,
              "Session lost tab order or active document");
        auto* workspace = GTK_WIDGET(g_object_get_data(G_OBJECT(frame), "workspace-pane"));
        gint width, height;
        gtk_window_get_default_size(frame, &width, &height);
        check(width == 900 && height == 600 && gtk_paned_get_position(GTK_PANED(gtk_widget_get_parent(workspace))) == 280,
              "Window dimensions or workspace divider were not restored");
        auto* folder = workspaceFolder(workspace);
        auto* expected = g_file_new_for_path(fs::path(g_get_user_config_dir()).parent_path().c_str());
        check(folder && g_file_equal(folder, expected) && gtk_widget_get_visible(workspace),
              "Session lost the workspace folder");
        g_object_unref(expected);
        check(workspaceButtons(workspace).size() == 2, "Startup lost a folded workspace");
        check(!gtk_widget_get_mapped(childOfType(workspace, GTK_TYPE_STACK)), "Startup unfolded the active workspace");
        gtk_button_clicked(workspaceButtons(workspace).back());
        check(gtk_widget_get_visible(gtk_widget_get_parent(childOfType(workspace, GTK_TYPE_STACK))),
              "Clicking the active workspace failed to expand it");
        check(!editor(book).FoldExpanded(1) && editor(book).ScrollWidth() == 6200, "Session lost fold state or horizontal scroll width");
        check(editor(book).Anchor() == 6 && editor(book).CurrentPos() == 2, "Session lost the selected range");
        auto action = [&](const char* command) { g_action_group_activate_action(G_ACTION_GROUP(frame), command, nullptr); };
        gtk_notebook_set_current_page(book, 2);
        auto changed = editor(book);
        check(!changed.CanUndo() && !changed.CanRedo() && changed.StringOfRange({0, changed.Length()}) == "edited outside",
              "An externally replaced document inherited stale undo history");
        action("close");
        gtk_notebook_set_current_page(book, 0);
        auto savedEditor = editor(book);
        check(!savedEditor.Modify() && savedEditor.CanUndo() && savedEditor.CanRedo(), "Saved file lost undo or redo at its save point");
        action("redo");
        check(savedEditor.StringOfRange({0, 7}) == "// redo", "Restored redo inserted the wrong bytes");
        action("undo");
        check(!savedEditor.Modify(), "Restored undo did not return to the saved state");
        gtk_notebook_set_current_page(book, 1);
        auto restored = editor(book);
        check(restored.Modify() && restored.StringOfRange({0, restored.Length()}) == "second edited document\n",
              "Session did not restore the modified buffer");
        restored.Undo();
        check(!restored.Modify() && restored.StringOfRange({0, restored.Length()}) == "second document\n",
              "Restored draft could not undo to its on-disk contents");
        restored.Redo();
        check(restored.Modify(), "Restored draft redo failed");
        checkClosingWorkspaces(workspace);
        check(gtk_notebook_get_n_pages(book) == 2 && restored.Modify() &&
              restored.StringOfRange({0, restored.Length()}) == "second edited document\n",
              "Closing a workspace changed an open document");
        std::string diskText;
        std::getline(std::ifstream(fs::path(g_get_user_config_dir()).parent_path() / "two.txt"), diskText);
        check(diskText == "second document", "Exit draft overwrote the source file");
        action("save");
        gtk_notebook_set_current_page(book, 0);
        action("close-all");
        check(gtk_application_get_active_window(app) == frame && gtk_notebook_get_n_pages(book) == 1 &&
              editor(book).Length() == 0, "Close All did not leave an empty editor");
        action("reopen");
        check(editor(book).StringOfRange({0, 6}) == "second", "Last document from Close All could not be reopened");
        action("close-others");
        action("close");
        check(gtk_notebook_get_n_pages(book) == 1 && editor(book).Length() == 0,
              "Closing the last document did not leave an empty editor");
        auto title = [&] { return std::string(gtk_window_get_title(frame)); };
        check(title().find("Untitled 1") != std::string::npos, "Closing the last file did not reset untitled numbering");
        auto* blank = gtk_notebook_get_nth_page(book, 0);
        g_object_ref(blank);
        action("close");
        action("close");
        check(gtk_notebook_get_n_pages(book) == 1 && gtk_notebook_get_nth_page(book, 0) == blank,
              "Close replaced the only pristine untitled tab");
        action("new");
        check(gtk_notebook_get_n_pages(book) == 2 && title().find("Untitled 2") != std::string::npos,
              "New did not create the next numbered tab");
        g_object_unref(blank);
        action("restore-on-start");
        gtk_widget_destroy(GTK_WIDGET(frame));
    }
    else
    {
        fs::path root = fs::path(g_get_user_config_dir()).parent_path();
        auto first = root / "one.cpp", second = root / "two.txt";
        std::ofstream(first) << "void first() {\n    int value;\n}\n";
        std::ofstream(second) << "second document\n";
        open(app, first);
        open(app, second);
        auto* openFrame = gtk_application_get_active_window(app);
        auto* initialPane = GTK_WIDGET(g_object_get_data(G_OBJECT(openFrame), "workspace-pane"));
        check(!workspaceFolder(initialPane), "Opening a file on first launch inferred a workspace folder");
        editor(GTK_NOTEBOOK(childOfType(GTK_WIDGET(openFrame), GTK_TYPE_NOTEBOOK))).InsertText(6, " edited");
        auto external = root / "changed.txt";
        std::ofstream(external) << "before";
        open(app, external);
        auto changed = editor(GTK_NOTEBOOK(childOfType(GTK_WIDGET(openFrame), GTK_TYPE_NOTEBOOK)));
        changed.InsertText(0, "edit to ");
        g_action_group_activate_action(G_ACTION_GROUP(openFrame), "save", nullptr);
        auto older = root / "pinned workspace";
        fs::create_directory(older);
        open(app, older);
        auto& prefs = Preferences::get();
        prefs.setPinned("folders", prefs.lastFolder(), true);
        open(app, root);
        open(app, older);
        check(workspaceButtons(initialPane).size() == 2, "Reopening a workspace added a duplicate");
        gtk_button_clicked(workspaceButtons(initialPane).front());
        auto* expectedRoot = g_file_new_for_path(root.c_str());
        check(g_file_equal(workspaceFolder(initialPane), expectedRoot), "Header activation did not switch roots");
        g_object_unref(expectedRoot);
        gtk_button_clicked(workspaceButtons(initialPane).back());
        check(!gtk_widget_get_visible(gtk_widget_get_parent(childOfType(initialPane, GTK_TYPE_STACK))),
              "Folding the active header left the file views visible");
        open(app, first);
        auto* frame = gtk_application_get_active_window(app);
        auto* book = GTK_NOTEBOOK(childOfType(GTK_WIDGET(frame), GTK_TYPE_NOTEBOOK));
        auto view = editor(book);
        view.InsertText(0, "// saved\n");
        g_action_group_activate_action(G_ACTION_GROUP(frame), "save", nullptr);
        view.BeginUndoAction();
        view.InsertText(0, "redo\n");
        view.InsertText(0, "// ");
        view.EndUndoAction();
        view.Undo();
        view.Colourise(0, -1);
        view.FoldLine(1, Scintilla::FoldAction::Contract);
        view.SetScrollWidth(6200);
        view.SetSel(6, 2);
        auto* workspace = GTK_WIDGET(g_object_get_data(G_OBJECT(frame), "workspace-pane"));
        gtk_paned_set_position(GTK_PANED(gtk_widget_get_parent(workspace)), 280);
        gtk_window_resize(frame, 900, 600);
        // Allocations include client-side decorations on Wayland; compare the content size.
        waitFor([&] {
            gint width = 0, height = 0;
            gtk_window_get_size(frame, &width, &height);
            return width == 900 && height == 600;
        }, "Session window did not resize");
        gtk_window_close(frame);
        waitFor([&] { return gtk_application_get_active_window(app) == nullptr; }, "Session window did not close");
        std::ofstream(external) << "edited outside";
        std::error_code executableError;
        auto exe = executablePath(executableError).string();
        check(!executableError, "Could not locate the regression executable");
        gchar* args[] = {exe.data(), const_cast<gchar*>("--session-restart"), nullptr};
        int status = 0;
        check(g_spawn_sync(nullptr, args, nullptr, G_SPAWN_DEFAULT, nullptr, nullptr, nullptr, nullptr, &status, nullptr) &&
              status == 0, "Session restoration in a fresh process failed");
        args[1] = const_cast<gchar*>("--closed-workspaces");
        check(g_spawn_sync(nullptr, args, nullptr, G_SPAWN_DEFAULT, nullptr, nullptr, nullptr, nullptr, &status, nullptr) &&
              status == 0, "A closed workspace was restored on startup");

        auto removed = root / "removed workspace";
        fs::create_directory(removed);
        auto* directory = g_file_new_for_path(removed.c_str());
        auto folders = prefs.workspaceFolders();
        auto* uri = g_file_get_uri(directory);
        folders.push_back(uri);
        prefs.setWorkspaceFolders(folders, uri);
        g_free(uri);
        prefs.remember("folders", directory);
        g_object_unref(directory);
        fs::remove(removed);
        args[1] = const_cast<gchar*>("--missing-workspace");
        check(g_spawn_sync(nullptr, args, nullptr, G_SPAWN_DEFAULT, nullptr, nullptr, nullptr, nullptr, &status, nullptr) &&
              status == 0, "Startup chose a substitute for the missing workspace");
    }
    g_object_unref(app);
}

void checkCommandLine(const fs::path& home)
{
    auto* app = createRevPadApplication();
    check(g_application_register(G_APPLICATION(app), nullptr, nullptr) && !g_application_get_is_remote(G_APPLICATION(app)),
          "Could not register the test editor on the private session bus");
    std::error_code executableError;
#ifdef __APPLE__
    auto exe = executablePath(executableError).parent_path() / "RevPad.app/Contents/MacOS/RevPad";
#else
    auto exe = executablePath(executableError).parent_path() / "revpad";
#endif
    check(!executableError, "Could not locate the regression executable");
    auto* launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_NONE);
    g_subprocess_launcher_set_cwd(launcher, home.c_str());
    std::ofstream(home / "with spaces.cpp") << "first\nsecond\nthird";
    std::ofstream(home / "-dash.txt") << "a\nb";
    auto invoke = [&](const char* first, const char* second, const char* third, int expected) {
        auto* child = g_subprocess_launcher_spawn(launcher, nullptr, exe.c_str(), first, second, third, nullptr);
        check(child, "Could not launch the RevPad binary");
        int status = -1;
        g_subprocess_wait_async(child, nullptr, +[](GObject* object, GAsyncResult* result, gpointer data) {
            auto* process = G_SUBPROCESS(object);
            g_subprocess_wait_finish(process, result, nullptr);
            *static_cast<int*>(data) = g_subprocess_get_if_exited(process) ? g_subprocess_get_exit_status(process) : 255;
        }, &status);
        waitFor([&] { return status >= 0; }, "Secondary RevPad invocation did not exit");
        if (status != expected) std::cerr << first << " returned " << status << ", expected " << expected << "\n";
        check(status == expected, "Unexpected RevPad command-line exit status");
        g_object_unref(child);
    };
    invoke("/path:with spaces.cpp", "/line:2", nullptr, 0);
    auto* frame = gtk_application_get_active_window(app);
    check(frame, "Secondary invocation did not open a file");
    auto* book = GTK_NOTEBOOK(childOfType(GTK_WIDGET(frame), GTK_TYPE_NOTEBOOK));
    auto source = editor(book);
    check(source.StringOfRange({0, 5}) == "first" && source.CurrentPos() == source.PositionFromLine(1),
          "Windows command-line arguments lost the caller's directory or line");
    invoke("--line=99", "with spaces.cpp", nullptr, 0);
    check(gtk_notebook_get_n_pages(book) == 1 && source.CurrentPos() == source.PositionFromLine(2),
          "Repeated invocation did not reuse the tab and clamp the requested line");
    invoke("--line=2", "--", "-dash.txt", 0);
    check(gtk_notebook_get_n_pages(book) == 2 && editor(book).CurrentPos() == 2,
          "End-of-options marker did not preserve the dash-prefixed path");
    auto respondToCreate = [](int response) {
        g_timeout_add(10, +[](gpointer data) -> gboolean {
            auto* windows = gtk_window_list_toplevels();
            bool found = false;
            for (auto* item = windows; item; item = item->next)
                if (GTK_IS_MESSAGE_DIALOG(item->data) && gtk_widget_get_visible(GTK_WIDGET(item->data)))
                {
                    gtk_dialog_response(GTK_DIALOG(item->data), GPOINTER_TO_INT(data));
                    found = true;
                    break;
                }
            g_list_free(windows);
            return found ? G_SOURCE_REMOVE : G_SOURCE_CONTINUE;
        }, GINT_TO_POINTER(response));
    };
    respondToCreate(GTK_RESPONSE_CANCEL);
    invoke("new.txt", nullptr, nullptr, 0);
    check(!fs::exists(home / "new.txt") && gtk_notebook_get_n_pages(book) == 2, "Cancelling file creation changed the workspace");
    respondToCreate(GTK_RESPONSE_ACCEPT);
    invoke("new.txt", nullptr, nullptr, 0);
    check(fs::is_regular_file(home / "new.txt") && gtk_notebook_get_n_pages(book) == 3, "Confirmed file creation failed");
    invoke("/NewIfMissing", "pending.cpp", nullptr, 0);
    check(!fs::exists(home / "pending.cpp") && gtk_notebook_get_n_pages(book) == 4 &&
          editor(book).Lexer() == 3 && std::string_view(gtk_window_get_title(frame)).find("pending.cpp") != std::string_view::npos,
          "Opening a missing file as a new document did not create a named unsaved C++ tab");
    invoke("--newifmissing", "pending.cpp", nullptr, 0);
    check(gtk_notebook_get_n_pages(book) == 4 && !fs::exists(home / "pending.cpp"), "Repeated invocation duplicated a pending tab");
    check(!g_action_group_get_action_enabled(G_ACTION_GROUP(frame), "delete-file"),
          "A pending file must not offer Move to Trash");
    bool offeredName = false;
    g_idle_add(+[](gpointer data) -> gboolean {
        auto* windows = gtk_window_list_toplevels();
        for (auto* item = windows; item; item = item->next)
        {
            if (!GTK_IS_FILE_CHOOSER_DIALOG(item->data)) continue;
            auto* name = gtk_file_chooser_get_current_name(GTK_FILE_CHOOSER(item->data));
            *static_cast<bool*>(data) = g_strcmp0(name, "pending.cpp") == 0;
            g_free(name);
            gtk_dialog_response(GTK_DIALOG(item->data), GTK_RESPONSE_CANCEL);
        }
        g_list_free(windows);
        return G_SOURCE_REMOVE;
    }, &offeredName);
    g_action_group_activate_action(G_ACTION_GROUP(frame), "save", nullptr);
    check(offeredName && !fs::exists(home / "pending.cpp"), "First save did not offer the pending filename");
    std::ofstream(home / "wait-a.txt") << "first waiter";
    std::ofstream(home / "wait-b.txt") << "second waiter";
    auto* waiting = g_subprocess_launcher_spawn(launcher, nullptr, exe.c_str(), "/Wait", "wait-a.txt", "wait-b.txt", nullptr);
    check(waiting, "Could not launch the waiting editor client");
    bool released = false;
    g_subprocess_wait_check_async(waiting, nullptr, +[](GObject* object, GAsyncResult* result, gpointer data) {
        *static_cast<bool*>(data) = g_subprocess_wait_check_finish(G_SUBPROCESS(object), result, nullptr);
    }, &released);
    waitFor([&] { return gtk_notebook_get_n_pages(book) == 6; }, "Waiting invocation did not open both files");
    g_action_group_activate_action(G_ACTION_GROUP(frame), "close", nullptr);
    invoke("--line=1", "wait-a.txt", nullptr, 0);
    check(!released, "Launcher returned before the last requested tab closed");
    g_action_group_activate_action(G_ACTION_GROUP(frame), "close", nullptr);
    waitFor([&] { return released; }, "Closing the last requested tab did not release its caller");
    g_object_unref(waiting);
    invoke("--line=0", "with spaces.cpp", nullptr, 2);
    gtk_widget_destroy(GTK_WIDGET(frame));
    g_object_unref(launcher);
    g_object_unref(app);
}

void checkRecovery()
{
    auto* restored = createRevPadApplication();
    g_application_set_flags(G_APPLICATION(restored), static_cast<GApplicationFlags>(G_APPLICATION_HANDLES_OPEN | G_APPLICATION_NON_UNIQUE));
    check(g_application_register(G_APPLICATION(restored), nullptr, nullptr), "Could not register recovery application");
    g_application_activate(G_APPLICATION(restored));
    auto* frame = gtk_application_get_active_window(restored);
    auto* book = GTK_NOTEBOOK(childOfType(GTK_WIDGET(frame), GTK_TYPE_NOTEBOOK));
    auto recovered = editor(book);
    check(recovered.IndentationGuides() == Scintilla::IndentView::None, "Indentation guide visibility did not persist");
    check(recovered.WrapIndentMode() == Scintilla::WrapIndentMode::Indent, "Wrap indentation did not persist");
    check(recovered.EdgeColumn() == 88 && recovered.EdgeMode() == Scintilla::EdgeVisualStyle::Line,
          "Right margin did not survive restart");
    check(recovered.FontQuality() == Scintilla::FontQuality::QualityLcdOptimized, "Font smoothing did not persist across restart");
    check(recovered.StyleGetFont(0) == "DejaVu Sans Mono" && recovered.StyleGetSizeFractional(0) == 1200,
          "Editor font did not persist across restart");
    check(recovered.Modify() && recovered.Length() == 21 && std::string(gtk_window_get_title(frame)).find("Recovered") != std::string::npos,
        "Recovery did not detach from an externally changed file");
    gtk_widget_destroy(GTK_WIDGET(frame));
    g_object_unref(restored);
}
}

using namespace EditorTests;

void checkImages(const fs::path& home)
{
    auto root = home / "image project";
    fs::create_directory(root);
    const fs::path name = "app icon.PnG";
    check(Review::isImage(name) && Review::isImage("tab.ICO") && !Review::isImage("icon.svg") &&
          !Review::isImage("image.png.cpp"), "Image routing used the wrong extension");
    auto asset = [](const char* file) {
        const auto dir = fs::path(__FILE__).parent_path().parent_path().parent_path() / "src/res";
        std::ifstream in(dir / file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    auto icon = asset("RevPad.ico"), png = asset("RevPad256.png");
    check(!png.empty() && Review::rasterPayload(icon) == png, "Missing full-size PNG from RevPad icon");
    check(Review::rasterPayload(png) == png, "PNG payload was altered");
    icon.resize(24);
    check(Review::rasterPayload(icon) == icon, "Truncated icon directory accepted");
    auto save = [&](int width) {
        auto* img = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, width, 16);
        gdk_pixbuf_fill(img, 0x3882c0cc);
        check(gdk_pixbuf_save(img, (root / name).c_str(), "png", nullptr, nullptr), "Could not create test image");
        g_object_unref(img);
        std::ifstream in(root / name, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    git(root, {"init", "-q"});
    auto original = save(24);
    git(root, {"add", "."});
    git(root, {"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid", "commit", "-qm", "image"});
    auto staged = save(32);
    git(root, {"add", "."});
    auto working = save(48);
    Review::Session review(root, home / "review data");
    check(Review::imageBytes(review, name, false, false) == original &&
          Review::imageBytes(review, name, true, false) == working, "Working image comparison lost binary data");
    review.select(Review::Mode::Staged);
    check(Review::imageBytes(review, name, true, false) == staged, "Staged view displayed newer changes on disk");
    review.saveCheckpoint(false);
    review.select(Review::Mode::Checkpoint);
    check(Review::imageBytes(review, name, false, false) == working, "Wrong image checkpoint");
    fs::remove(root / name);
    check(!Review::imageBytes(review, name, true, false), "Deleted image still had an after version");
    std::ofstream(root / name, std::ios::binary);
    auto empty = Review::imageBytes(review, name, true, false);
    check(empty && empty->empty(), "Empty image was reported as missing");
    check(!Review::imageBytes(review, "new.png", false, false), "New image should have no before version");
    save(48);

    auto* app = createRevPadApplication();
    g_application_set_flags(G_APPLICATION(app), static_cast<GApplicationFlags>(G_APPLICATION_HANDLES_OPEN | G_APPLICATION_NON_UNIQUE));
    check(g_application_register(G_APPLICATION(app), nullptr, nullptr), "Could not register image fixture");
    open(app, root);
    auto* frame = gtk_application_get_active_window(app);
    auto* book = GTK_NOTEBOOK(childOfType(GTK_WIDGET(frame), GTK_TYPE_NOTEBOOK));
    auto pages = gtk_notebook_get_n_pages(book);
    auto* tree = GTK_TREE_VIEW(childOfType(GTK_WIDGET(frame), GTK_TYPE_TREE_VIEW, "workspace-git-changes"));
    waitFor([&] { return tree && gtk_widget_get_mapped(GTK_WIDGET(tree)) &&
                          gtk_tree_model_iter_n_children(gtk_tree_view_get_model(tree), nullptr) == 1; },
            "Image change did not appear in workspace");
    struct Probe { GtkWindow* parent; bool passed = false; int ticks = 0; } probe{frame};
    auto timer = g_timeout_add(25, +[](gpointer data) -> gboolean {
        auto& probe = *static_cast<Probe*>(data);
        auto* windows = gtk_window_list_toplevels();
        GtkWidget* dialog = nullptr;
        for (auto* item = windows; item; item = item->next)
            if (g_str_equal(gtk_widget_get_name(GTK_WIDGET(item->data)), "image-comparison")) dialog = GTK_WIDGET(item->data);
        g_list_free(windows);
        if (!dialog) return G_SOURCE_CONTINUE;
        auto dimensions = [&](const char* name) {
            auto* label = childOfType(dialog, GTK_TYPE_LABEL, name);
            return label ? std::string_view(gtk_label_get_text(GTK_LABEL(label))) : std::string_view{};
        };
        probe.passed = gtk_window_get_modal(GTK_WINDOW(dialog)) &&
                       gtk_window_get_transient_for(GTK_WINDOW(dialog)) == probe.parent &&
                       dimensions("before-details").starts_with("24 × 16 px") &&
                       dimensions("after-details").starts_with("48 × 16 px");
        if (!probe.passed && ++probe.ticks < 200) return G_SOURCE_CONTINUE;
        gtk_window_close(GTK_WINDOW(dialog));
        return G_SOURCE_REMOVE;
    }, &probe);
    auto* path = gtk_tree_path_new_first();
    gtk_tree_view_row_activated(tree, path, gtk_tree_view_get_column(tree, 0));
    gtk_tree_path_free(path);
    if (g_main_context_find_source_by_id(nullptr, timer)) g_source_remove(timer);
    check(probe.passed && gtk_notebook_get_n_pages(book) == pages, "Expected a modal image diff without an editor tab");
    gtk_widget_destroy(GTK_WIDGET(frame));
    g_object_unref(app);
}

void checkScheme(const fs::path& home, const fs::path& evaluator)
{
    using namespace Scheme;
    const auto tools = home / "data/revpad/scheme";
    check(tools == fs::path(g_get_user_data_dir()) / "revpad/scheme", "Expected an isolated Scheme tools directory");
    Runtime runtime(tools);
    if (!evaluator.empty() && evaluator != "install") runtime.choose(evaluator);
    auto root = home / "scheme project";
    fs::create_directories(root / "geometry");
    const auto library = root / "geometry" / "points.sld";
    std::string source = R"SCM((define-library (geometry points)
  (export scale (rename factor multiplier))
  (import (scheme base))
  (begin
    #| (define bogus #t) #| ( |# |#
    #;(define ignored 8)
    (define factor 2)
    (define (scale x)
      (* x factor))
    (define-syntax twice (syntax-rules () ((_ x) (+ x x))))))
)SCM";
    std::ofstream(library) << source;
    Source doc(source);
    check(doc.issues.empty() && doc.declarations.size() == 6, "Library exports, macros, comments or declarations parsed incorrectly");
    check(doc.declarations[4].signature == "(define (scale x))" && doc.declarations[4].range.last == 9,
          "Procedure signature lost its source lines");
    check(doc.references("factor").size() == 3 && doc.references("ignored").empty(), "Bad Scheme reference list");
    check(Source("(display \"(quoted)\") #\\( #\\) '((define ignored #f))").declarations.empty(),
          "Quoted Scheme data appeared as code");
    check(!Source(std::string(2000, '(')).issues.empty() && !Source("(x]").issues.empty(),
          "Unbounded nesting or mismatched parentheses accepted");
    check(Source("(define (f n)\n").indentation(14, 4) == 2, "Incorrect procedure indentation");
    auto file = root / "run.scm";
    std::string code = "(import (scheme base) (scheme write) (geometry points))\n(display (scale 21))\n";
    std::ofstream(file) << code;
    Source script(code);
    auto pos = code.find("scale");
    auto span = script.expression(pos, pos);
    check(span && code.substr(span->start, span->end - span->start) == "(scale 21)", "Wrong enclosing expression");
    check(script.topLevel(pos)->start == code.find("(display"), "Run at caret did not select the outer form");
    auto outer = script.expression(span->start, span->end, true);
    check(outer && outer->start == code.find("(display"), "Wrong parent expression");
    check(Source("#;#; (define x 1) (define y 2) (define z 3)").declarations.size() == 1, "Nested datum comment leaked code");
    auto module = script.symbol(code.find("geometry"), true);
    check(module == "(geometry points)" && search(root, file, script, module, Query::Definitions).size() == 1,
          "Import did not resolve to the library");
    check(search(root, file, script, "points", Query::Definitions).empty(), "Library was matched by suffix");
    CompletionIndex index;
    waitFor([&] { return index.get(root).contains("scale"); }, "Workspace completion missed a Scheme library");
    check(Source("(scale ").hint(7, &index.get(root)) == "(define (scale x))", "No project signature help");
    check(index.get({}).empty(), "Completion names leaked across workspaces");
    auto hits = search(root, file, script, "scale", Query::Definitions);
    check(hits.size() == 1 && hits.front().file == library && hits.front().line == 8, "Cross-file definition lookup failed");
    check(search(root, file, script, "scale", Query::Callers).size() == 1, "Definition counted as a caller");

    const auto records = root / "lib/bracken/combat.sld", caller = root / "check.scm";
    fs::create_directories(records.parent_path());
    constexpr int padding = 42; // Put the accessor on line 50, below the visible part of a short window.
    std::ofstream(records) << std::string(padding, '\n') << R"SCM((define-library (bracken combat)
  (export guards bombs-left)
  (begin
    (define-record-type <combat>
      (battle bombs guards)
      battle?
      (bombs bombs-left)
      (guards guards set-guards!))))
)SCM" << std::string(padding, '\n');
    const std::string use = "(import (bracken combat))\n(length (guards state))\n";
    std::ofstream(caller) << use;
    Source calls(use);
    auto definition = [&](std::string_view name, int line, int column) {
        const auto matches = search(root, caller, calls, name, Query::Definitions);
        check(matches.size() == 1 && matches.front().file == records &&
              matches.front().line == padding + line && matches.front().column == column,
              "Scheme record procedure did not point to its binding");
    };
    definition("battle", 5, 8);
    definition("battle?", 6, 7);
    definition("bombs-left", 7, 14);
    definition("guards", 8, 15);
    definition("set-guards!", 8, 22);
    check(search(root, caller, calls, "bombs", Query::Definitions).empty(), "Field tag became a procedure");
    check(search(root, caller, calls, "guards", Query::Callers).size() == 1 &&
          search(root, caller, calls, "battle", Query::Callers).empty(), "Record declaration counted as a call");
    check(Source("'(define-record-type t (make) ok? (a read-a))").declarations.empty(), "Indexed a quoted record");
    check(Source("(define-record-type t (make)").declarations.size() == 1, "Incomplete record produced a binding");
    const auto other = home / "other";
    fs::create_directory(other);
    std::ofstream(other / "unrelated.scm") << "(define (guards x) x)";
    auto external = search(other, caller, calls, "guards", Query::Definitions);
    check(external.size() == 1 && external.front().file == records, "Lookup used an unrelated workspace");
    waitFor([&] { return index.get(other, caller).contains("guards"); }, "No completion for a record accessor");
    check(Source("(guards ").hint(8, &index.get(other, caller)) == "(define (guards <combat>))", "Wrong record hint");

    auto* app = createRevPadApplication();
    g_application_set_flags(G_APPLICATION(app), static_cast<GApplicationFlags>(G_APPLICATION_NON_UNIQUE | G_APPLICATION_HANDLES_OPEN));
    check(g_application_register(G_APPLICATION(app), nullptr, nullptr), "Could not register Scheme fixture");
    open(app, file);
    auto* frame = gtk_application_get_active_window(app);
    auto* book = GTK_NOTEBOOK(childOfType(GTK_WIDGET(frame), GTK_TYPE_NOTEBOOK));
    auto sci = editor(book);
    auto action = [frame](const char* command) {
        check(g_action_group_get_action_enabled(G_ACTION_GROUP(frame), command), "Scheme command is disabled");
        g_action_group_activate_action(G_ACTION_GROUP(frame), command, nullptr);
    };
    sci.GotoPos(pos);
    action("scheme-expand");
    check(sci.SelectionStart() == static_cast<Scintilla::Position>(span->start), "Scheme expansion did not select a form");
    auto job = submission(sci, root, file, Operation::Evaluate, false);
    check(job.line == 2 && job.source.ends_with("(scale 21)"), "Selection source positions lost");
    waitFor([&] { return sci.IndicatorValueAt(delimiterIndicator, 0) != 0; }, "Scheme delimiters were not colored");
    action("scheme-console");
    auto* view = GTK_TEXT_VIEW(childOfType(GTK_WIDGET(frame), GTK_TYPE_TEXT_VIEW, "scheme-output"));
    check(view != nullptr, "Missing Scheme console");
    waitFor([&] { return gtk_widget_get_mapped(GTK_WIDGET(view)); }, "Scheme console was not displayed");
    action("scheme-console");
    check(!gtk_widget_get_mapped(GTK_WIDGET(view)), "Scheme console would not collapse");

    auto* widget = scintilla_object_new();
    g_object_ref_sink(widget);
    Scintilla::ScintillaCall scratch;
    auto* object = SCINTILLA_OBJECT(widget);
    scratch.SetFnPtr(reinterpret_cast<Scintilla::FunctionDirect>(
        scintilla_object_send_message(object, SCI_GETDIRECTSTATUSFUNCTION, 0, 0)),
        scintilla_object_send_message(object, SCI_GETDIRECTPOINTER, 0, 0));
    auto lookup = [](const fs::path&) { return std::pair<std::string,std::vector<std::string>>{}; };
    auto changed = Review::changedSignatures({{"api.sld", "(export old (rename internal old-name)) (define (f x) x)",
        "(export (rename internal new-name)) (define (f x y) (+ x y))"}}, scratch, lookup);
    check(changed.size() == 3, "Missing Scheme export removal, rename or arity change");
    auto callers = findCallers(root, {"scale"}, std::atomic_bool(false));
    auto removed = Review::changedSignatures({{"api.sld", "(export (rename private-name scale))", ""}}, scratch, lookup, callers);
    check(removed.size() == 2 && removed.back().label == "Caller of scale" && removed.back().line == 2 &&
          removed.back().file == "run.scm", "Signature changes lost an affected call site");
    Review::Session session;
    session.root = root;
    auto forms = Review::changedFunctions(session, {{"geometry/points.sld", {{9,9}}}}, scratch, lookup);
    check(forms.size() == 2 && forms.back().line == 8, "Changed Scheme function and library were not reported");
    g_object_unref(widget);
    if (!evaluator.empty())
    {
        auto send = [&](Request r) {
            runtime.submit(std::move(r));
            std::optional<Response> response;
            waitFor([&] { if (!response) response = runtime.poll(); return response.has_value(); }, "Scheme child did not respond", 95);
            return *response;
        };
        if (evaluator == "install")
        {
            auto result = send({Operation::Install, root, {}, {}, 1, true});
            if (!result.error.empty()) throw std::runtime_error(result.error);
            check(runtime.available(), "Managed installation could not be found");
        }
        auto eval = [&](std::string value) { return send({Operation::Evaluate, root, file, std::move(value)}); };
        auto result = eval("(define (add x) (+ x 1))");
        if (!result.error.empty()) throw std::runtime_error(result.error);
        check(eval("(add 41)").output == "42\n", "Scheme definitions did not persist");
        check(send({Operation::Program, root, file, code}).output == "42", "Scheme import or result capture failed");
        check(send({Operation::Evaluate, root, {}, "(bogus)"}).line == 0, "Console error linked to an unrelated tab");
        auto problem = send({Operation::Evaluate, root, file, "\n  (bogus)", 8});
        check(problem.line == 9 && problem.column == 4 && problem.file == file, "Incorrect diagnostic mapping");
        check(eval("(add 1)").output == "2\n", "Diagnostic lost the session");
        check(!send({Operation::Evaluate, home, file, "(add 1)"}).error.empty(), "Definitions crossed workspace boundaries");
        auto simple = root / "small.scm";
        std::ofstream(simple) << "(display 123)";
        auto built = send({Operation::Compile, root, simple});
        if (!built.error.empty()) throw std::runtime_error(built.error);
        check(fs::file_size(built.generated) > 0, "F7 did not generate C");
        std::ofstream(root / "test.scm") << "(display 42)";
        check(send({Operation::Tests, root, simple}).output.find("1 test scripts passed") != std::string::npos, "Scheme tests failed");
        runtime.reset(root);
        check(!eval("(add 1)").error.empty(), "Reset left stale definitions");
        runtime.submit({Operation::Evaluate, root, file, "(let loop () (loop))"});
        runtime.cancel();
        waitFor([&] { return !runtime.busy() || runtime.poll().has_value(); }, "Scheme stop hung");
        check(eval("(+ 4 5)").output == "9\n", "Scheme restart after cancellation failed");
        action("scheme-run");
        waitFor([&] {
            auto* log = gtk_text_view_get_buffer(view);
            GtkTextIter a,b;
            gtk_text_buffer_get_bounds(log, &a, &b);
            auto* text = gtk_text_buffer_get_text(log, &a, &b, false);
            bool printed = std::string_view(text).find("42") != std::string_view::npos;
            g_free(text);
            return printed;
        }, "Scheme program did not print in the console");
    }
    gtk_window_resize(frame, 960, 600);
    open(app, caller);
    editor(book).GotoPos(use.find("guards") + 2);
    action("definition");
    auto* page = gtk_notebook_get_nth_page(book, gtk_notebook_get_current_page(book));
    auto* targetWidget = childOfType(page, SCINTILLA_TYPE_OBJECT);
    waitFor([&] {
        if (gtk_widget_get_allocated_height(targetWidget) <= 1) return false;
        auto target = editor(book);
        const auto line = padding + 7;
        const auto visible = target.VisibleFromDocLine(line);
        return Scheme::buffer(target).find("define-record-type") != std::string::npos &&
               target.CurrentPos() == target.PositionFromLine(line) + 14 &&
               visible >= target.FirstVisibleLine() && visible < target.FirstVisibleLine() + target.LinesOnScreen();
    }, "F12 did not bring the record accessor in the imported library into view");
    gtk_widget_destroy(GTK_WIDGET(frame));
    g_object_unref(app);
}

int main(int argc, char** argv)
{
    try
    {
        if (argc == 2 && std::string_view(argv[1]) == "--images")
        {
            Fixture fixture;
            if (!gtk_init_check(nullptr, nullptr)) return 77;
            checkImages(fixture.home);
            return 0;
        }
        if (argc >= 2 && std::string_view(argv[1]) == "--scheme")
        {
            Fixture fixture;
            if (!gtk_init_check(nullptr, nullptr)) return 77;
            checkScheme(fixture.home, argc > 2 ? argv[2] : "");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--core")
        {
            checkCore();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--recover")
        {
            gtk_init(nullptr, nullptr);
            checkRecovery();
            return 0;
        }
        if (argc == 2 && (std::string_view(argv[1]) == "--missing-workspace" || std::string_view(argv[1]) == "--closed-workspaces"))
        {
            gtk_init(nullptr, nullptr);
            auto* app = createRevPadApplication();
            g_application_set_flags(G_APPLICATION(app), G_APPLICATION_NON_UNIQUE);
            check(g_application_register(G_APPLICATION(app), nullptr, nullptr), "Could not register startup test");
            g_application_activate(G_APPLICATION(app));
            auto* frame = gtk_application_get_active_window(app);
            auto* pane = GTK_WIDGET(g_object_get_data(G_OBJECT(frame), "workspace-pane"));
            if (std::string_view(argv[1]) == "--closed-workspaces")
            {
                check(workspaceButtons(pane).empty() && !gtk_widget_get_visible(pane) && Preferences::get().lastFolder().empty(),
                      "Startup restored a workspace from Recents after closing the last one");
                auto* book = GTK_NOTEBOOK(childOfType(GTK_WIDGET(frame), GTK_TYPE_NOTEBOOK));
                check(!Preferences::get().flag("restore-on-start", true) && !Preferences::get().session().files.empty() &&
                      gtk_notebook_get_n_pages(book) == 1 && editor(book).Length() == 0,
                      "Disabling tab restoration lost the saved session or reopened its tabs");
            }
            else
                check(workspaceButtons(pane).size() == 2 && Preferences::get().workspaceFolders().size() == 2,
                      "Missing workspace was not pruned while retaining the two existing folders");
            check(!workspaceFolder(pane), "Missing last folder fell back to the session, pinned folder, or current directory");
            gtk_widget_destroy(GTK_WIDGET(frame));
            g_object_unref(app);
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--session-restart")
        {
            gtk_init(nullptr, nullptr);
            checkSession(true);
            return 0;
        }
        Fixture fixture;
        if (!gtk_init_check(nullptr, nullptr))
        {
            std::cerr << "A GTK display is required (Xvfb or a headless Wayland compositor such as Mutter).\n";
            return 77;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--review")
            checkReview(fixture.home);
        else if (argc == 2 && std::string_view(argv[1]) == "--projects")
            checkProjectTools(fixture.home);
        else if (argc == 2 && std::string_view(argv[1]) == "--command-line")
            checkCommandLine(fixture.home);
        else if (argc == 2 && std::string_view(argv[1]) == "--session")
            checkSession(false);
        else
            run(fixture.home);
        std::cout << "GTK editor regression checks passed\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
