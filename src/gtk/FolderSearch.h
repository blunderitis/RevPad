#pragma once

#include <gtk/gtk.h>
#include <string>
#include <string_view>

std::string searchPreviewMarkup(std::string_view line, size_t start, size_t end);

using OpenSearchMatch = void (*)(GtkApplication*, GFile*, int line, int byteOffset, int byteLength);

void findInFolder(GtkWindow* parent, GFile* folder, bool namesOnly, const std::string& selection, OpenSearchMatch open);
