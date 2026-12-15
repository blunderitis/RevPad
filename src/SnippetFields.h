#pragma once

#include <algorithm>
#include <cstdint>
#include <set>
#include <vector>

// A placeholder is added only once both ends are known. Repeated IDs are
// simultaneous selections. Zero is the final caret, after all numbered fields.
struct SnippetField
{
    int id;
    intptr_t start, end;

    bool contains(intptr_t point) const { return start <= point && point <= end; }

    void adjust(intptr_t position, intptr_t length, bool insertion, bool active)
    {
        if (insertion)
        {
            if (start > position || (start == position && !active))
                start += length;
            if (end > position || (end == position && active) || end < start)
                end += length;
        }
        else
        {
            auto shift = [&](intptr_t point) { return point < position ? point : (std::max)(position, point - length); };
            start = shift(start);
            end = shift(end);
        }
    }
};

inline std::vector<int> snippetOrder(std::vector<SnippetField>& fields, intptr_t finalPosition)
{
    std::set<int> ids;
    for (const auto& field : fields)
        ids.insert(field.id);
    if (!ids.erase(0))
        fields.push_back({0, finalPosition, finalPosition});
    std::vector<int> order(ids.begin(), ids.end());
    order.push_back(0);
    return order;
}
