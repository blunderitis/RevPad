#pragma once
#include "RevealPosition.h"
#include <algorithm>
#include <gtk/gtk.h>
#include "Scintilla.h"
#include "ScintillaWidget.h"
#include "../EditorHistory.h"
#include "Language.h"
#include "GitChanges.h"
#include "TextFormat.h"
#include "FindBar.h"
#include "Drafts.h"
#include "TextMarks.h"
#include "FileWatch.h"
#include "Completion.h"
#include "NavigationTrail.h"

namespace RevPadGtk
{
using EditorHistory::Command;

struct EditorTab
{
    GtkWidget* frame;
    GtkWidget* widget;
    Scintilla::ScintillaCall editor;
    GFile* file;
    gchar* etag;
    Encoding encoding = Encoding::Utf8;
    TextMarks marks;
    std::unique_ptr<FindBar> findBar;
    std::unique_ptr<FileWatch> watch;
    std::unique_ptr<Completion> completion;
    GtkWidget* positionLabel{};
    GtkWidget* zoomButton{};
    GtkWidget* modeButton{};
    GtkWidget* formatButton{};
    GtkWidget* languageButton{};
    GtkWidget* page{};
    GtkWidget* tabLabel{};
    std::unique_ptr<GitChanges> git;
    std::string draftPath, recoveredName, draftError;
    std::shared_ptr<DraftLease> draftLease;
    guint draftTimer = 0, schemeTimer = 0;
    gulong pendingScroll = 0;
    bool keepDraft = false, saving = false, closing = false;
    std::string autoSaveError;
    bool following = false, protectedBeforeFollow = false;
    CommentStyle comment;
    std::string_view language;
    std::optional<std::string_view> languageOverride;
    std::string digest;
    bool encodingExplicit = false;
    bool indentExplicit = false;
    bool eolExplicit = false;
    std::optional<Encoding> reloadEncoding;
    Encoding savedEncoding = Encoding::Utf8;
    bool spellingDirty = true;
    bool unsavedCopy = false;
    bool needsSaveAs = false;
    std::vector<std::shared_ptr<GApplicationCommandLine>> waiters;
    bool modified() { return unsavedCopy || editor.Modify() || encoding != savedEncoding; }

    void jumpTo(Scintilla::Position position)
    {
        revealPosition(editor, position);
        // Before GTK lays out a new tab, Scintilla reports a provisional viewport.
        // Scroll once with the real dimensions, leaving later resizes alone.
        if (gtk_widget_get_allocated_height(widget) > 1 || pendingScroll) return;
        pendingScroll = g_signal_connect_after(widget, "size-allocate", G_CALLBACK(+[](GtkWidget* widget, GtkAllocation* size, gpointer data) {
            if (size->height <= 1) return;
            auto& tab = *static_cast<EditorTab*>(data);
            g_signal_handler_disconnect(widget, tab.pendingScroll);
            tab.pendingScroll = 0;
            tab.editor.VerticalCentreCaret();
            tab.editor.ScrollCaret();
        }), this);
    }

    ~EditorTab()
    {
        if (schemeTimer) g_source_remove(schemeTimer);
        if (draftTimer)
            g_source_remove(draftTimer);
        g_clear_object(&file);
        g_free(etag);
    }
};

// Saved ETags begin with the nonempty disk ETag, followed by a newline and digest.
constexpr char pendingDocumentTag[] = "\nnew-document";

struct ClosedTab
{
    bool operator==(const ClosedTab&) const = default;
    std::string uri, draftPath;
    Scintilla::Position anchor, caret;
    Scintilla::Line firstVisible;
};

using ClosedTabs = std::vector<ClosedTab>;

enum class MissingFile { Report, Ask, NewTab };
void openDocument(GtkApplication* app, GFile* file, const Draft* draft, MissingFile missing = MissingFile::Report);


GtkNotebook* notebook(GtkWidget* frame);
EditorTab* tabAt(GtkNotebook* book, int index);
EditorTab* currentTab(gpointer frame);
JumpLocation location(EditorTab& tab);
NavigationTrail& trail(GtkWidget* frame);
void syncViewActions(EditorTab& tab);
void syncHistory(EditorTab& window);
void history(GSimpleAction* action, GVariant*, gpointer data);
void updateLineNumbers(Scintilla::ScintillaCall& editor);
void loadSyntaxOverride(EditorTab& tab);
void setFileLanguage(EditorTab& window);
void updateTitle(EditorTab& window);
void updateZoom(EditorTab& tab);
void updatePosition(EditorTab& window);
bool snapshot(EditorTab& tab);
void scheduleDraft(EditorTab& tab);
GtkWidget* workspacePane(GtkWidget* frame);
void showWindow(GtkApplication* app, GFile* file);
void workspaceAction(GSimpleAction* action, GVariant*, gpointer data);
void openPathAtCaret(GSimpleAction*, GVariant*, gpointer data);
void searchFolder(GSimpleAction* action, GVariant*, gpointer data);
void historyJump(GSimpleAction* action, GVariant*, gpointer data);
void lookupSymbol(GSimpleAction* action, GVariant*, gpointer data);
void reviewAction(GSimpleAction* action, GVariant*, gpointer data);
void codeReview(GSimpleAction* action, GVariant*, gpointer data);
void dependencies(GSimpleAction*, GVariant*, gpointer data);
void navigateChangedFile(GSimpleAction* action, GVariant*, gpointer data);
void navigateChange(GSimpleAction* action, GVariant*, gpointer data);
void printTab(GSimpleAction* action, GVariant*, gpointer data);
void newDocument(GSimpleAction* action, GVariant*, gpointer data);
void goToLine(GSimpleAction*, GVariant*, gpointer data);
void chooseFile(GSimpleAction*, GVariant*, gpointer data);
void autoSave(EditorTab& tab);
void save(GSimpleAction* action, GVariant*, gpointer data);
void syncLaunchActions(GtkWidget* frame);
void launchAction(GSimpleAction* action, GVariant*, gpointer data);
void saveAll(GSimpleAction*, GVariant*, gpointer data);
bool reloadBuffer(EditorTab& tab, std::optional<Encoding> hint, bool following);
void reload(GSimpleAction* action, GVariant*, gpointer data);
void recent(GSimpleAction* action, GVariant*, gpointer data);
void syncReopen(GtkWidget* frame);
void reopen(GSimpleAction*, GVariant*, gpointer data);
bool closeTab(EditorTab& tab);
void deleteFile(GSimpleAction*, GVariant*, gpointer data);
void tabCommand(GSimpleAction* action, GVariant* parameter, gpointer data);
void loadSession(GtkApplication* app, bool restoreFolder = true);
void sessionCommand(GSimpleAction* action, GVariant*, gpointer data);
bool saveSession(GtkWidget* frame, EditorTab* selected, bool quitting = false);
void queueSessionSave(GtkNotebook*, GtkWidget*, guint, gpointer);
void cancelSessionSave(GtkWidget*, gpointer);
gboolean closeWindow(GtkWidget* frame, GdkEvent*, gpointer);
Encoding defaultEncoding();
Scintilla::EndOfLine defaultEol();
void documentFormat(EditorTab& tab, bool defaults);
void refreshAppearance(GtkApplication* app);
void configureShortcuts(GSimpleAction*, GVariant*, gpointer data);
}
