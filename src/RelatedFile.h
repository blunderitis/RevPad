#pragma once

#include <algorithm>
#include <string>
#include <vector>

enum class RelatedType
{
    Unknown,
    Corresponding,
    UserInclude,
    SystemInclude,
    CreateCorrespondingFile,
    CreateCorrespondingFiles
};

class RelatedFileItem
{
public:
    RelatedFileItem()
        : type(RelatedType::Unknown){};
    RelatedFileItem(const std::wstring& path, RelatedType type)
        : path(path)
        , type(type)
    {
    }
    ~RelatedFileItem(){};

    std::wstring path;
    RelatedType  type;
};

// Menu ordering uses natural filename order, while duplicates use path equality.
template<class Compare, class Equal>
void sortIncludes(std::vector<RelatedFileItem>& items, Compare less, Equal same)
{
    std::sort(items.begin(), items.end(), [&](const auto& a, const auto& b) {
        if (a.type != b.type)
            return a.type == RelatedType::UserInclude;
        return less(a.path, b.path);
    });
    const auto end = std::unique(items.begin(), items.end(), [&](const auto& a, const auto& b) {
        return a.type == b.type && same(a.path, b.path);
    });
    items.erase(end, items.end());
}
