#include "GitOverlay.h"
#include <cstdint>
#include <cstdlib>
#include <algorithm>
#include <cctype>
#include <string_view>
#include <span>
#include <unordered_map>

namespace
{
// Limit the quadratic trace to about 8 MiB per search. Fall back to
// splitting around unchanged tokens, then a single replacement.
constexpr int maxEditDistance = 1024;
constexpr int maxSplitDepth = 16;
constexpr size_t maxTokensPerLine = 65536;
using Tokens = std::vector<std::string_view>;
struct Edit
{
    int oldStart, oldEnd, newStart, newEnd;
};

// Myers shortest edit path. Trim unchanged ends before allocating the trace.
// Bound trace memory for wholesale rewrites; the remaining block is one replacement.
std::vector<Edit> Changes(std::span<const std::string_view> a, std::span<const std::string_view> b,
                          const std::atomic_bool& stopping, int splits = 0)
{
    if (stopping)
        return {};
    int start = 0, endA = static_cast<int>(a.size()), endB = static_cast<int>(b.size());
    while (start < endA && start < endB && a[start] == b[start])
        ++start;
    while (endA > start && endB > start && a[endA - 1] == b[endB - 1])
    {
        --endA;
        --endB;
    }
    const int n = endA - start, m = endB - start;
    if (!n && !m)
        return {};
    if (!n || !m)
        return {{start, endA, start, endB}};

    const int                     limit = (std::min)(n + m, maxEditDistance);
    std::vector<int>              frontier(2 * limit + 3);
    const int                     zero = limit + 1;
    std::vector<std::vector<int>> trace;
    for (int d = 0; d <= limit; ++d)
    {
        if (stopping)
            return {};
        for (int k = -d; k <= d; k += 2)
        {
            int x = (k == -d || (k != d && frontier[zero + k - 1] < frontier[zero + k + 1]))
                        ? frontier[zero + k + 1]
                        : frontier[zero + k - 1] + 1;
            int y = x - k;
            while (x < n && y < m && a[start + x] == b[start + y])
            {
                ++x;
                ++y;
            }
            frontier[zero + k] = x;
            if (x < n || y < m)
                continue;

            std::vector<Edit> edits;
            for (int depth = d; depth > 0; --depth)
            {
                const auto& prev     = trace[depth - 1];
                const int   diag     = x - y;
                const bool  insert   = diag == -depth || (diag != depth && prev[zero + diag - 1] < prev[zero + diag + 1]);
                const int   prevDiag = diag + (insert ? 1 : -1);
                const int   px = prev[zero + prevDiag], py = px - prevDiag;
                Edit        edit{start + px, start + px + !insert, start + py, start + py + insert};
                if (!edits.empty() && edit.oldEnd == edits.back().oldStart && edit.newEnd == edits.back().newStart)
                {
                    edits.back().oldStart = edit.oldStart;
                    edits.back().newStart = edit.newStart;
                }
                else
                    edits.push_back(edit);
                x = px;
                y = py;
            }
            std::reverse(edits.begin(), edits.end());
            return edits;
        }
        trace.push_back(frontier);
    }
    // Split a large diff at a shared token near both midpoints. This keeps
    // unchanged islands visible even in a file with thousands of edits.
    trace.clear();
    if (splits < maxSplitDepth && !stopping)
    {
        std::unordered_map<std::string_view, int> nearMiddle;
        const int                                 midA = start + n / 2, midB = start + m / 2;
        for (int i = start; i < endB; ++i)
        {
            auto [it, fresh] = nearMiddle.emplace(b[i], i);
            if (!fresh && std::abs(i - midB) < std::abs(it->second - midB))
                it->second = i;
        }
        int     anchorA = -1, anchorB = -1;
        int64_t best = INT64_MAX;
        for (int i = start; i < endA; ++i)
        {
            auto it = nearMiddle.find(a[i]);
            if (it == nearMiddle.end())
                continue;
            const int64_t cost = int64_t(std::abs(i - midA)) * m + int64_t(std::abs(it->second - midB)) * n;
            if (cost < best)
            {
                best    = cost;
                anchorA = i;
                anchorB = it->second;
            }
        }
        if (anchorA >= 0)
        {
            auto result = Changes(a.first(anchorA), b.first(anchorB), stopping, splits + 1);
            auto tail   = Changes(a.subspan(anchorA + 1), b.subspan(anchorB + 1), stopping, splits + 1);
            for (auto edit : tail)
            {
                edit.oldStart += anchorA + 1;
                edit.oldEnd += anchorA + 1;
                edit.newStart += anchorB + 1;
                edit.newEnd += anchorB + 1;
                result.push_back(edit);
            }
            return result;
        }
    }
    return {{start, endA, start, endB}};
}

Tokens Lines(const std::string& text)
{
    Tokens                 lines;
    const std::string_view view(text);
    for (size_t pos = 0; pos < view.size();)
    {
        auto end = view.find('\n', pos);
        end      = end == view.npos ? view.size() : end + 1;
        lines.push_back(view.substr(pos, end - pos));
        pos = end;
    }
    return lines;
}

Tokens Words(std::string_view line)
{
    if (line.ends_with('\n'))
        line.remove_suffix(1);
    Tokens tokens;
    auto   group = [](unsigned char c) {
        if (c >= 128 || std::isalnum(c) || c == '_')
            return 1;
        if (std::isspace(c))
            return 2;
        return 0;
    };
    for (size_t pos = 0; pos < line.size();)
    {
        auto       end  = pos + 1;
        const auto kind = group(line[pos]);
        while (kind && end < line.size() && group(line[end]) == kind)
            ++end;
        // Minified or generated files may consist of millions of punctuation
        // tokens. Highlight such a line as one change.
        if (tokens.size() >= maxTokensPerLine)
            return {line};
        tokens.push_back(line.substr(pos, end - pos));
        pos = end;
    }
    return tokens;
}

} // namespace

std::string NormalizeGitText(const std::string& text, std::vector<int>* offsets)
{
    std::string result;
    result.reserve(text.size());
    if (offsets)
        offsets->push_back(0);
    for (size_t i = 0; i < text.size(); ++i)
    {
        char c = text[i];
        if (c == '\r')
        {
            if (i + 1 < text.size() && text[i + 1] == '\n')
                ++i;
            c = '\n';
        }
        result += c;
        if (offsets && c == '\n')
            offsets->push_back(static_cast<int>(i + 1));
    }
    return result;
}

GitOverlay CompareGitText(const std::shared_ptr<const std::string>& baseline, const std::string& buffer,
                          const std::atomic_bool& stopping)
{
    GitOverlay result{baseline, {}};
    if (!result.baseline || stopping || buffer.size() > GitOverlayMaxBytes || baseline->size() > GitOverlayMaxBytes ||
        buffer.find('\0') != buffer.npos)
        return result;

    std::vector<int> offsets;
    const auto       current = NormalizeGitText(buffer, &offsets);
    if (stopping || current == *result.baseline || offsets.size() > GitOverlayMaxLines ||
        std::count(baseline->begin(), baseline->end(), '\n') >= GitOverlayMaxLines)
        return result;
    const auto oldLines = Lines(*result.baseline), newLines = Lines(current);
    // Inline highlighting is optional. Bound its cost independently of the
    // line diff so even dense generated files retain navigable hunks.
    constexpr size_t maxInlineBytes = 8192;
    size_t comparisons = 1024 * 1024;
    for (auto edit : Changes(oldLines, newLines, stopping))
    {
        if (stopping)
            return {baseline, {}};
        const int removed = edit.oldEnd - edit.oldStart, inserted = edit.newEnd - edit.newStart;
        const int paired = (std::min)(removed, inserted);
        GitHunk   hunk{(std::min)(edit.newStart, static_cast<int>(offsets.size()) - 1), paired, inserted - paired, {}};
        auto offset = [&](int line) {
            return line < static_cast<int>(offsets.size()) ? offsets[line] : static_cast<int>(buffer.size());
        };
        hunk.start = offset(edit.newStart);
        hunk.end = offset(edit.newEnd);
        for (int i = edit.oldStart; i < edit.oldEnd; ++i)
            hunk.original.append(oldLines[i]);
        for (int i = 0; i < paired; ++i)
        {
            if (stopping)
                return {baseline, {}};
            const auto line     = newLines[edit.newStart + i];
            if (!comparisons || line.size() + oldLines[edit.oldStart + i].size() > maxInlineBytes)
                continue;
            auto       oldWords = Words(oldLines[edit.oldStart + i]), newWords = Words(line);
            const auto cost = (oldWords.size() + 1) * (newWords.size() + 1);
            if (cost > comparisons) continue;
            comparisons -= cost;
            for (auto span : Changes(oldWords, newWords, stopping))
            {
                if (span.newStart == span.newEnd)
                    continue;
                const auto first = newWords[span.newStart], last = newWords[span.newEnd - 1];
                hunk.spans.push_back({offsets[edit.newStart + i] + static_cast<int>(first.data() - line.data()),
                                      static_cast<int>(last.data() + last.size() - first.data())});
            }
        }
        if (removed > paired)
        {
            hunk.deletionLine = (std::min)(edit.newEnd, static_cast<int>(offsets.size()) - 1);
            for (int i = edit.oldStart + paired; i < edit.oldEnd; ++i)
                hunk.deleted.append(oldLines[i]);
        }
        result.hunks.push_back(std::move(hunk));
    }
    return result;
}

int GitOverlay::adjacentLine(intptr_t current, bool forward) const
{
    if (forward)
    {
        for (const auto& hunk : hunks)
            if (hunk.line > current)
                return hunk.line;
    }
    else
    {
        for (auto it = hunks.rbegin(); it != hunks.rend(); ++it)
            if (it->line < current)
                return it->line;
    }
    return -1;
}

const GitHunk* GitOverlay::at(int line) const
{
    for (const auto& hunk : hunks)
        if (line == hunk.deletionLine || (line >= hunk.line && line < hunk.line + hunk.modified + hunk.added))
            return &hunk;
    return nullptr;
}

GitOverlay CompareReviewText(const std::string& baseline, const std::optional<std::string>& staged,
                             const std::string& buffer, const std::atomic_bool& stop)
{
    if (baseline.find('\0') != baseline.npos || (staged && staged->find('\0') != staged->npos)) return {};
    auto base = std::make_shared<const std::string>(baseline);
    if (!staged || NormalizeGitText(*staged) == NormalizeGitText(buffer))
        return CompareGitText(base, buffer, stop);

    // Keep an index-only diff aligned with the editor when there are
    // additional unstaged edits. Never apply index byte ranges to the buffer.
    auto index = NormalizeGitText(*staged);
    auto result = CompareGitText(base, index, stop);
    if (result.hunks.empty() || buffer.size() > GitOverlayMaxBytes) return {};
    std::vector<int> offsets;
    const auto work = NormalizeGitText(buffer, &offsets);
    if (offsets.size() > GitOverlayMaxLines) return {};
    const auto edits = Changes(Lines(index), Lines(work), stop);
    const int last = static_cast<int>(offsets.size()) - 1;
    auto project = [&](int line) {
        int delta = 0;
        for (auto edit : edits)
        {
            if (line < edit.oldStart) break;
            if (line < edit.oldEnd) return (std::min)(edit.newStart, last);
            delta = edit.newEnd - edit.oldEnd;
        }
        return (std::min)(line + delta, last);
    };
    for (auto& hunk : result.hunks)
    {
        hunk.line = project(hunk.line);
        if (hunk.deletionLine >= 0) hunk.deletionLine = project(hunk.deletionLine);
        hunk.spans.clear();
        hunk.start = hunk.end = -1;
    }
    return result;
}
