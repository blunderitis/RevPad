#include "../../src/gtk/ClangLookup.h"
#include "../../src/gtk/ExecutablePath.h"
#include "../../src/Review/ScannerPlatform.h"
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;

static void check(bool result, const char* message)
{
    if (!result) throw std::runtime_error(message);
}

// FakeRustAnalyzer.cpp loads for as long as this test asks, so the result does
// not depend on the speed of the machine.
void checkLanguageServerLoading(const fs::path& home)
{
    std::error_code error;
    const auto tools = executablePath(error).parent_path() / "fixtures";
    check(!error && fs::exists(tools / "rust-analyzer"), "Build the fake rust-analyzer first");
    g_setenv("PATH", (tools.string() + ":" + g_getenv("PATH")).c_str(), TRUE);
    const auto root = home / "loading";
    fs::create_directories(root);
    static fs::path ready;
    ready = root / "ready";
    auto* uri = g_filename_to_uri((root / "main.rs").c_str(), nullptr, nullptr);
    const std::string source = uri;
    g_free(uri);
    auto* parent = GTK_WINDOW(gtk_window_new(GTK_WINDOW_TOPLEVEL));
    gtk_widget_show(GTK_WIDGET(parent));
    ClangLookup client(std::chrono::seconds(2));
    std::string message;
    SourceLocation found;
    auto lookup = [&](int line, bool finishLoading) {
        message.clear();
        found = {};
        auto timer = g_timeout_add(20, +[](gpointer data) -> gboolean {
            auto* windows = gtk_window_list_toplevels();
            for (auto* item = windows; item; item = item->next)
            {
                // The progress dialog has Cancel instead of Close.
                if (!GTK_IS_MESSAGE_DIALOG(item->data) ||
                    !gtk_dialog_get_widget_for_response(GTK_DIALOG(item->data), GTK_RESPONSE_CLOSE)) continue;
                gchar* text = nullptr;
                g_object_get(item->data, "text", &text, nullptr);
                *static_cast<std::string*>(data) = text ? text : "";
                g_free(text);
                gtk_dialog_response(GTK_DIALOG(item->data), GTK_RESPONSE_CLOSE);
            }
            g_list_free(windows);
            return G_SOURCE_CONTINUE;
        }, &message);
        if (finishLoading)
            g_timeout_add(300, +[](gpointer) -> gboolean { std::ofstream{ready}; return G_SOURCE_REMOVE; }, nullptr);
        const bool result = client.lookup(parent, root.string(), {{source, "fn main() {}\n"}}, line, 3, LookupKind::Definition, found);
        g_source_remove(timer);
        return result && found.uri == "file:///C:/loaded.rs" && found.line == 4 && found.character == 2;
    };
    check(!lookup(0, false) && message.find("still loading") != message.npos, "A slow project was not reported as still loading");
    check(lookup(0, true) && message.empty(), "A repeated lookup did not wait for the project to load");
    check(!lookup(9, false) && message == "No symbol locations found.", "An empty result from a loaded project was not final");
    fs::remove(ready);
    check(lookup(0, true) && message.empty(), "A lookup did not wait for the project to reload");
    check(fs::file_size(root / "starts") == 1, "Reporting a slow project restarted the language server");
    gtk_widget_destroy(GTK_WIDGET(parent));
}

int main()
{
    try
    {
        ReviewPlatform::TempDirectory temp;
        if (!gtk_init_check(nullptr, nullptr)) return 77;
        checkLanguageServerLoading(temp.path);
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
