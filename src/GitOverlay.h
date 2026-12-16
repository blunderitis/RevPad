#pragma once
#include <memory>
#include <optional>
namespace Review { struct Session; }
#include <string>
#include <vector>
#include <atomic>
#include <cstdint>

inline constexpr size_t GitOverlayMaxBytes = 8 * 1024 * 1024;
inline constexpr int GitOverlayMaxLines = 150'000;

inline bool fitsGitOverlay(intptr_t bytes, intptr_t lines)
{
    return bytes <= static_cast<intptr_t>(GitOverlayMaxBytes) && lines <= GitOverlayMaxLines;
}

struct GitSpan
{
    int  offset = 0;
    int  length = 0;
    bool operator==(const GitSpan&) const = default;
};

struct GitHunk
{
    int                  line = 0;
    int                  modified = 0;
    int                  added = 0;
    std::vector<GitSpan> spans; // UTF-8 byte offsets in the original editor buffer.
    int                  deletionLine = -1;
    std::string          deleted;
    int                  start = 0, end = 0;
    std::string          original;
    bool                 operator==(const GitHunk&) const = default;
};

struct GitOverlay
{
    // A null baseline means the path has no comparable text in Git.
    std::shared_ptr<const std::string> baseline;
    std::vector<GitHunk>               hunks;

    const GitHunk* at(int line) const;
    int adjacentLine(intptr_t current, bool forward) const;
};

GitOverlay CompareGitBuffer(const std::wstring& path, int encoding, const std::string& buffer,
                            const std::shared_ptr<const std::string>& cached, bool refresh,
                            const std::atomic_bool& stopping, const Review::Session& session);

std::string NormalizeGitText(const std::string& text, std::vector<int>* offsets = nullptr);
GitOverlay CompareReviewText(const std::string& baseline, const std::optional<std::string>& staged,
                             const std::string& buffer, const std::atomic_bool& stop);
GitOverlay CompareGitText(const std::shared_ptr<const std::string>& baseline, const std::string& buffer,
                          const std::atomic_bool& stopping);
