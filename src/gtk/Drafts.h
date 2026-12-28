#pragma once

#include "TextFormat.h"
#include <vector>
#include <memory>

struct DraftLease;

struct Draft
{
    std::string path, uri, etag, name, text;
    Encoding encoding = Encoding::Utf8;
    gint64 caret = 0;
    std::shared_ptr<DraftLease> lease;
};

bool writeDraft(Draft& draft, GError** error);
bool removeDraft(const std::string& path, GError** error);
std::vector<Draft> readDrafts(bool claim = false);
