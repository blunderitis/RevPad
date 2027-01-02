#pragma once
#include "../../src/gtk/Application.h"
#include "../../src/SchemeEditor.h"
#include "../../src/Review/ProjectTools.h"
#include "../../src/Review/Editor.h"
#include "../../src/Review/Functions.h"
#include "../../src/Review/ImageDiff.h"
#include "../../src/Review/ScannerPlatform.h"
#include "../../src/gtk/ExecutablePath.h"
#include "../../src/gtk/Language.h"
#include "../../src/gtk/SpellCheck.h"
#include "../../src/gtk/Drafts.h"
#include "../../src/gtk/Print.h"
#include "../../src/gtk/Preferences.h"
#include "../../src/gtk/WorkspaceGit.h"
#include "../../src/gtk/Workspace.h"
#include "../../src/EditorHistory.h"
#include "../../src/GitOverlay.h"
#include "../../src/GitPorcelain.h"
#include "../../src/ReplaceAll.h"
#include "../../src/TabState.h"
#include "../../src/SnippetFields.h"
#include "../../src/Indentation.h"
#include "../../src/Folding.h"
#include "../../src/FunctionSignature.h"
#include "../../src/gtk/TextFormat.h"
#include "../../src/ClangProtocol.h"
#include "../../src/gtk/SessionUndo.h"
#include <sstream>
#include "../../src/IncludeGraph.h"
#include "Scintilla.h"
#include "ScintillaWidget.h"
#include "SciLexer.h"
#ifdef GDK_WINDOWING_WAYLAND
#include <gdk/gdkwayland.h>
#endif
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;

namespace EditorTests
{
inline void check(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

inline void git(const fs::path& cwd, std::initializer_list<const char*> args)
{
    std::vector<char*> command{const_cast<char*>("git")};
    for (auto arg : args)
        command.push_back(const_cast<char*>(arg));
    command.push_back(nullptr);
    int status;
    check(g_spawn_sync(cwd.c_str(), command.data(), nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr,
                       nullptr, nullptr, &status, nullptr) && status == 0, "Git fixture setup failed");
}

inline GtkWidget* childOfType(GtkWidget* root, GType type, const char* name = nullptr)
{
    if (G_TYPE_CHECK_INSTANCE_TYPE(root, type) && (!name || g_str_equal(name, gtk_widget_get_name(root)) ||
        (GTK_IS_BUILDABLE(root) && g_strcmp0(name, gtk_buildable_get_name(GTK_BUILDABLE(root))) == 0)))
        return root;
    if (!GTK_IS_CONTAINER(root))
        return nullptr;
    auto* children = gtk_container_get_children(GTK_CONTAINER(root));
    GtkWidget* result = nullptr;
    for (auto* i = children; i && !result; i = i->next)
        result = childOfType(GTK_WIDGET(i->data), type, name);
    g_list_free(children);
    return result;
}

inline Scintilla::ScintillaCall editor(GtkNotebook* book)
{
    auto* page = gtk_notebook_get_nth_page(book, gtk_notebook_get_current_page(book));
    auto* widget = childOfType(page, SCINTILLA_TYPE_OBJECT);
    check(widget, "Active page has no Scintilla editor");
    auto* sci = SCINTILLA_OBJECT(widget);
    Scintilla::ScintillaCall result;
    result.SetFnPtr(reinterpret_cast<Scintilla::FunctionDirect>(
        scintilla_object_send_message(sci, SCI_GETDIRECTSTATUSFUNCTION, 0, 0)),
        scintilla_object_send_message(sci, SCI_GETDIRECTPOINTER, 0, 0));
    return result;
}

inline void open(GtkApplication* app, const fs::path& path)
{
    auto* file = g_file_new_for_path(path.c_str());
    g_application_open(G_APPLICATION(app), &file, 1, "");
    g_object_unref(file);
}

template<class Predicate>
void waitFor(Predicate predicate, const char* message, int seconds = 5)
{
    auto deadline = g_get_monotonic_time() + seconds * G_TIME_SPAN_SECOND;
    while (!predicate() && g_get_monotonic_time() < deadline)
    {
        while (g_main_context_iteration(nullptr, FALSE)) {}
        g_usleep(5000);
    }
    check(predicate(), message);
}

void checkEditing(Scintilla::ScintillaCall& editor);
void checkLanguageDetection(Scintilla::ScintillaCall& scratch);
void checkTrash(GtkApplication* app, GtkWindow* frame, GtkNotebook* book, const fs::path& root);
void run(const fs::path& home);
}
