#pragma once

#include <optional>
#include <string_view>

// A row has room for one description. Prefer a rename or addition over a
// subsequent edit and a deletion over either. The tooltip keeps both states.
constexpr char strongerGitStatus(char a, char b)
{
    constexpr std::string_view priority = "UDRCATM?";
    return priority.find(a) <= priority.find(b) ? a : b;
}

constexpr char gitStatusKind(char index, char worktree)
{
    if (index == worktree && (index == 'A' || index == 'D'))
        return 'U';
    return strongerGitStatus(index, worktree);
}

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
