#pragma once

#include <gtk/gtk.h>
#include <string_view>
#include <cstddef>

namespace Scintilla { class ScintillaCall; }

class FindBar
{
public:
    FindBar(Scintilla::ScintillaCall& editor, GtkWidget* editorWidget);
    GtkWidget* widget() const { return layout; }
    void command(std::string_view action);

private:
    Scintilla::ScintillaCall& editor;
    GtkWidget *editorWidget, *layout, *query, *replacement, *replaceRow, *status, *matchCase, *wholeWord, *regex;
    std::ptrdiff_t emptyMatch = -1;
    bool regexEnabled() const;
    void show(bool replace);
    void close();
    void setFlags();
    bool search(bool backwards);
    void replace(bool all);
};
