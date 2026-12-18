#pragma once

#include <gtk/gtk.h>
#include "../Review/Session.h"

using OpenWorkspaceFile = void (*)(GtkApplication*, GFile*);

GtkWidget* createWorkspace(GtkApplication* app, OpenWorkspaceFile open);
void setWorkspaceFolder(GtkWidget* pane, GFile* directory, bool remember = true);
GFile* workspaceFolder(GtkWidget* pane);
Review::Session& workspaceReview(GtkWidget* pane);
void applyWorkspaceReview(GtkWidget* pane);
void markWorkspaceReviewed(GtkWidget* pane, const std::filesystem::path& path);
void pollWorkspaceStatus(GtkWidget* pane);
void refreshWorkspaceStatus(GtkWidget* pane);
void clearWorkspaceImageCursor(GtkWidget* pane);
void navigateWorkspaceChange(GtkWidget* pane, GFile* current, bool previous);
void revealWorkspaceFile(GtkWidget* pane, GFile* file);
