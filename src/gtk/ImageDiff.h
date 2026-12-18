#pragma once
#include "../Review/Session.h"
#include <gtk/gtk.h>

void showImageDiff(GtkWindow* parent, const Review::Session& session, const std::filesystem::path& path);
