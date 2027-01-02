#pragma once

#include "TextFormat.h"
#include <vector>
#include <memory>
#include <optional>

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
inline constexpr char draftLimitMessage[] = "Draft exceeds the 256 MiB recovery limit. Save the document instead.";
inline constexpr size_t recoveryBudget = 256 * 1024 * 1024;
std::vector<std::string> draftPaths();
std::optional<Draft> readDraft(const std::string& path, bool claim, size_t remaining = recoveryBudget);
std::vector<Draft> readDrafts(bool claim = false);
