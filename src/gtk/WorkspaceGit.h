#pragma once

#include <gio/gio.h>
#include "../Review/Session.h"
#include <map>
#include <optional>
#include <string>

struct PathStatus
{
    char index = ' ', worktree = ' ';
    bool listed = false;
    Review::Change review;
    bool operator==(const PathStatus&) const = default;
    char summary() const;
    void merge(PathStatus other);
};
using WorkspaceStatus = std::map<std::string, PathStatus>;

bool hasTrackedWorkspaceChanges(GFile* folder, GCancellable* cancel);
std::optional<WorkspaceStatus> readWorkspaceStatus(GFile* folder, GCancellable* cancel, const Review::Session* session = nullptr);
