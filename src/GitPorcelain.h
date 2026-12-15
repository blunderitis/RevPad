#pragma once

#include <optional>
#include <string_view>

struct GitStatusEntry
{
    char index, worktree;
    std::string_view path, original;

    bool renamed() const { return index == 'R' || worktree == 'R'; }
};

// In porcelain v1 -z the destination comes first, even when a path contains
// whitespace or newlines. Never publish a rename with a missing source.
inline std::optional<GitStatusEntry> nextGitStatus(std::string_view& records)
{
    const auto end = records.find('\0');
    if (end == records.npos || end < 4 || records[2] != ' ')
        return {};
    GitStatusEntry entry{records[0], records[1], records.substr(3, end - 3), {}};
    auto next = end + 1;
    if (entry.renamed() || entry.index == 'C' || entry.worktree == 'C')
    {
        const auto oldEnd = records.find('\0', next);
        if (oldEnd == records.npos || oldEnd == next)
            return {};
        entry.original = records.substr(next, oldEnd - next);
        next = oldEnd + 1;
    }
    records.remove_prefix(next);
    return entry;
}
