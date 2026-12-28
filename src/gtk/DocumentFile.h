#pragma once
#include <gio/gio.h>
#include <string>
#include <string_view>

bool readDocumentBytes(GFile* file, std::string& data, gchar** etag, GError** error);
bool writeDocumentBytes(GFile* file, std::string_view data, const char* expectedTag,
                        std::string_view expectedDigest, bool automatic, gchar** tag, GError** error);
GFile* creationTarget(GFile* file, GError** error);
