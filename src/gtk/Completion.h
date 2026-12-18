#pragma once

#include <gtk/gtk.h>
#include "../EditorHistory.h"
#include "../SnippetFields.h"
#include <vector>
#include "Language.h"
#include "../SchemeSource.h"
#include <map>

class Completion
{
public:
    explicit Completion(Scintilla::ScintillaCall& editor) : editor(editor) {}
    void refreshSnippets();
    void setLanguage(std::string_view name);
    void suggest(bool manual, const Scheme::Names* project = nullptr);
    void suggestCalculation();
    void suggestClosingTag();
    bool suggestPath();
    void accept(std::string_view item, Scintilla::Position start);
    void insertSnippet(GtkWindow* parent);
    void modified(Scintilla::Position position, Scintilla::Position length, bool insertion);
    bool key(guint key, GdkModifierType modifiers);

private:
    Scintilla::ScintillaCall& editor;
    std::string_view language;
    std::vector<std::string> words;
    std::vector<Snippet> snippets;
    std::map<std::string, std::string, std::less<>> offeredSnippets;
    std::vector<SnippetField> fields;
    std::vector<int> order;
    int current = 0;
    void selectField();
    void expand(std::string_view source);
};
