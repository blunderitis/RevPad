#pragma once
#include "Preferences.h"
#include <gtk/gtk.h>
#include <filesystem>

namespace Scintilla { class ScintillaCall; }

void openOnlineHelp(GtkWindow* parent);
void configureLaunchers(GtkWindow* parent);
void populateLaunchMenu(GMenu* menu);
void launchTool(GtkWindow* parent, const std::string& action, const std::string& command,
                const std::filesystem::path& file, const std::filesystem::path& directory, Scintilla::ScintillaCall& editor);
