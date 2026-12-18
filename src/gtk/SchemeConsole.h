#pragma once
#include "../SchemeEditor.h"
#include <gtk/gtk.h>

struct SchemeTab
{
    Scheme::Editor* editor = nullptr;
    GtkWidget* widget = nullptr;
    Scheme::fs::path workspace, file;
    bool modified = false, scheme = false;
};
using SchemeContext = SchemeTab (*)(GtkWidget*);
using SchemeOpen = void (*)(GtkWidget*, const Scheme::fs::path&, int, int);
GtkWidget* withSchemeConsole(GtkWidget* frame, GtkWidget* book, SchemeContext context, SchemeOpen open);
void schemeAction(GSimpleAction* action, GVariant*, gpointer frame);
const Scheme::Names* schemeNames(GtkWidget* frame);
void schemeCommand(GtkWidget* frame, std::string_view command);
