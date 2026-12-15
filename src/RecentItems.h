#pragma once

#include <algorithm>
#include <string>
#include <vector>

template<class String>
struct RecentItem
{
    String path;
    bool pinned = false;
    bool folder = false;
};

// Input is newest first. Keep recency order within each group and pin rank.
template<class String>
void groupRecentItems(std::vector<RecentItem<String>>& items)
{
    std::stable_sort(items.begin(), items.end(), [](const auto& left, const auto& right) {
        if (left.folder != right.folder)
            return left.folder;
        return left.pinned > right.pinned;
    });
}
