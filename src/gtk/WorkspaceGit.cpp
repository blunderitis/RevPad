#include "WorkspaceGit.h"
#include "../GitPorcelain.h"
#include "GitCommand.h"
#include <filesystem>
#include <optional>

char PathStatus::summary() const
{
    return gitStatusKind(index, worktree);
}

void PathStatus::merge(PathStatus other)
{
    index = strongerGitStatus(index, other.index);
    worktree = strongerGitStatus(worktree, other.worktree);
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
    // Porcelain paths start at the Git root. Keep the workspace's own path
    // spelling so rows still match when a folder was opened through a symlink.
    const char* location[] = {"git", "rev-parse", "--show-prefix", nullptr};
    auto prefix = gitOutput(directory.c_str(), location, cancel);
    if (!prefix || prefix->empty() || prefix->back() != '\n')
        return {};
    prefix->pop_back();
    const char* command[] = {"git", "--no-optional-locks", "status", "--porcelain=v1", "-z", "--untracked-files=all", "--", ".", nullptr};
    auto bytes = gitOutput(directory.c_str(), command, cancel);
    WorkspaceStatus result;
    if (!bytes)
        return {};
    auto add = [&](const std::filesystem::path& relative, PathStatus mark, bool listed) {
        auto path = (directory / relative).lexically_normal();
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
        if (entry->path.starts_with(*prefix))
            add(entry->path.substr(prefix->size()), {entry->index, entry->worktree}, true);
        if (entry->renamed() && entry->original.starts_with(*prefix))
            add(entry->original.substr(prefix->size()), {'D', ' '}, false);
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
                add(relative, {change.kind, ' '}, true);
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
