#pragma once
#include <atomic>
#include "Review/Session.h"
#include <map>
#include <set>
#include <string>

struct GitMark
{
    wchar_t kind = 0;
    bool staged = false;
    bool unstaged = false;
    bool folder = false;
    std::wstring originalPath;
    Review::Change review;
    bool hidden = false;
    bool operator==(const GitMark&) const = default;
    COLORREF Color(bool dark) const;
    std::wstring Tooltip() const;
};

struct GitPathLess
{
    bool operator()(const std::wstring& a, const std::wstring& b) const
    {
        return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    }
};
using GitDirectories = std::set<std::wstring, GitPathLess>;
using GitStatusMap = std::map<std::wstring, GitMark, GitPathLess>;
bool HasTrackedGitChanges(const std::wstring& directory, const std::atomic_bool& stopping);
GitStatusMap ReadGitStatus(const GitDirectories& directories, const std::atomic_bool& stopping);

bool ReadGitBlob(const std::wstring& name, std::string& bytes, const std::atomic_bool& stopping);
