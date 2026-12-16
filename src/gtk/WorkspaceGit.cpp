#include "WorkspaceGit.h"
#include "../GitPorcelain.h"
#include "GitCommand.h"
#include <filesystem>
#include <optional>

namespace
{
int priority(char code)
{
    switch (code)
    {
        case 'U': return 6;
        case 'D': return 5;
        case 'R': case 'C': return 4;
        case 'M': case 'T': return 3;
        case 'A': return 2;
        case '?': return 1;
        default: return 0;
    }
}

char strongest(char a, char b) { return priority(a) >= priority(b) ? a : b; }


}

char PathStatus::summary() const
{
    if (index == 'U' || worktree == 'U' || (index == 'A' && worktree == 'A') || (index == 'D' && worktree == 'D'))
        return 'U';
    return strongest(index, worktree);
}

void PathStatus::merge(PathStatus other)
{
    index = strongest(index, other.index);
    worktree = strongest(worktree, other.worktree);
}

bool hasTrackedWorkspaceChanges(GFile* folder, GCancellable* cancel)
{
    auto* directory = g_file_get_path(folder);
    if (!directory) return false;
    const char* command[] = {"git", "--no-optional-locks", "status", "--porcelain=v1", "--untracked-files=no",
                             "--ignore-submodules=untracked", "--", ".", nullptr};
    auto result = gitOutput(directory, command, cancel);
    g_free(directory);
    return result && !result->empty();
}

std::optional<WorkspaceStatus> readWorkspaceStatus(GFile* folder, GCancellable* cancel, const Review::Session* session)
{
    auto* name = g_file_get_path(folder);
    if (!name)
        return {};
    const std::filesystem::path directory(name);
    g_free(name);
    const char* top[] = {"git", "rev-parse", "--show-toplevel", nullptr};
    auto root = gitOutput(directory.c_str(), top, cancel);
    if (!root || root->empty() || root->back() != '\n')
        return {};
    root->pop_back();
    const char* command[] = {"git", "--no-optional-locks", "status", "--porcelain=v1", "-z", "--untracked-files=all", "--", ".", nullptr};
    auto bytes = gitOutput(directory.c_str(), command, cancel);
    WorkspaceStatus result;
    if (!bytes)
        return {};
    auto add = [&](std::string_view relative, PathStatus mark, bool listed) {
        auto path = (std::filesystem::path(*root) / relative).lexically_normal();
        auto inside = path.lexically_relative(directory);
        if (inside.empty() || *inside.begin() == "..")
            return;
        if (listed) result[path.string()].listed = true;
        for (;;)
        {
            result[path.string()].merge(mark);
            if (path == directory)
                break;
            path = path.parent_path();
        }
    };
    std::string_view records(*bytes);
    while (!records.empty())
    {
        auto entry = nextGitStatus(records);
        if (!entry || g_cancellable_is_cancelled(cancel))
            return {};
        add(entry->path, {entry->index, entry->worktree}, true);
        if (entry->renamed())
            add(entry->original, {'D', ' '}, false);
    }
    if (!session) return result;
    std::atomic_bool stop{false};
    auto handler = g_cancellable_connect(cancel, G_CALLBACK(+[](GCancellable*, gpointer data) {
        *static_cast<std::atomic_bool*>(data) = true;
    }), &stop, nullptr);
    try
    {
        const auto files = session->changes(stop);
        if (session->mode != Review::Mode::Working) result.clear();
        for (const auto& [relative, change] : files)
        {
            auto path = directory / relative;
            if (session->mode != Review::Mode::Working)
                add(path.lexically_relative(*root).string(), {change.kind, ' '}, true);
            auto it = result.find(path.string());
            if (it != result.end() && it->second.listed) it->second.review = change;
        }
    }
    catch (const std::exception&)
    {
        if (handler) g_cancellable_disconnect(cancel, handler);
        if (session->mode != Review::Mode::Working) return {};
        return result;
    }
    if (handler) g_cancellable_disconnect(cancel, handler);
    return result;
}
