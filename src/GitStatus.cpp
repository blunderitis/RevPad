#include "stdafx.h"
#include "GitStatus.h"
#include "GitPorcelain.h"
#include "GitOverlay.h"
#include "SmartHandle.h"
#include "UnicodeUtils.h"
#include <filesystem>
#include <sstream>

namespace fs = std::filesystem;

COLORREF GitMark::Color(bool dark) const
{
    switch (kind)
    {
        case L'!': return dark ? RGB(255, 125, 125) : RGB(166, 25, 25);
        case L'A':
        case L'?': return dark ? RGB(130, 210, 145) : RGB(25, 111, 57);
        case L'R': return dark ? RGB(120, 189, 255) : RGB(27, 98, 167);
        default:   return dark ? RGB(239, 192, 105) : RGB(133, 85, 0);
    }
}

std::wstring GitMark::Tooltip() const
{
    if (!kind)
        return {};
    if (folder)
        return kind == L'!' ? L"\nGit: contains conflicts" : L"\nGit: contains changes";
    if (kind == L'?')
        return L"\nGit: untracked";
    if (kind == L'!')
        return L"\nGit: conflict";
    if (staged && unstaged)
        return L"\nGit: staged and unstaged changes";
    return staged ? L"\nGit: staged" : L"\nGit: unstaged";
}

static bool RunGit(const std::wstring& exe, const fs::path& root, std::wstring args, std::string& output,
                   const std::atomic_bool& stopping, size_t limit = SIZE_MAX)
{
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE reader, writer;
    if (!CreatePipe(&reader, &writer, &sa, 0))
        return false;
    CAutoFile input(std::move(reader)), outputPipe(std::move(writer));
    if (!SetHandleInformation(input, HANDLE_FLAG_INHERIT, 0))
        return false;
    CAutoFile nullDevice(CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                     &sa, OPEN_EXISTING, 0, nullptr));
    if (!nullDevice.IsValid())
        return false;
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = outputPipe;
    si.hStdError = si.hStdInput = nullDevice;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), args.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, root.c_str(), &si, &pi))
        return false;
    CAutoFile process(std::move(pi.hProcess)), thread(std::move(pi.hThread));
    outputPipe.CloseHandle();
    const auto started = GetTickCount64();
    for (;;)
    {
        if (stopping || GetTickCount64() - started > 30000)
        {
            TerminateProcess(process, 1);
            return false;
        }
        DWORD available = 0;
        if (!PeekNamedPipe(input, nullptr, 0, nullptr, &available, nullptr))
            break;
        if (!available)
        {
            if (WaitForSingleObject(process, 25) == WAIT_OBJECT_0)
            {
                if (!PeekNamedPipe(input, nullptr, 0, nullptr, &available, nullptr) || !available)
                    break;
            }
            continue;
        }
        char buffer[8192];
        DWORD count;
        if (!ReadFile(input, buffer, (std::min)(available, DWORD(sizeof(buffer))), &count, nullptr))
            return false;
        if (count > limit - output.size())
        {
            TerminateProcess(process, 1);
            return false;
        }
        output.append(buffer, count);
    }
    DWORD code;
    return WaitForSingleObject(process, 500) == WAIT_OBJECT_0 && GetExitCodeProcess(process, &code) && code == 0;
}

static std::wstring FindGit()
{
    // Only search absolute PATH entries, independent of the workspace.
    const DWORD size = GetEnvironmentVariableW(L"PATH", nullptr, 0);
    std::wstring searchPath(size, L'\0');
    const DWORD length = GetEnvironmentVariableW(L"PATH", searchPath.data(), size);
    if (!length || length >= size)
        return {};
    searchPath.resize(length);
    std::wistringstream entries(searchPath);
    std::wstring exe, entry;
    while (std::getline(entries, entry, L';'))
    {
        if (entry.size() >= 2 && entry.front() == L'"' && entry.back() == L'"')
            entry = entry.substr(1, entry.size() - 2);
        fs::path candidate(entry);
        if (!candidate.is_absolute())
            continue;
        candidate /= L"git.exe";
        std::error_code ec;
        if (fs::is_regular_file(candidate, ec))
        {
            exe = candidate.native();
            break;
        }
    }
    return exe;
}

bool HasTrackedGitChanges(const std::wstring& directory, const std::atomic_bool& stopping)
{
    const auto exe = FindGit();
    std::string status;
    return !exe.empty() && RunGit(exe, directory,
        L"git --no-optional-locks -c core.fsmonitor=false status --porcelain=v1 --untracked-files=no --ignore-submodules=untracked -- .",
        status, stopping) && !status.empty();
}

GitStatusMap ReadGitStatus(const GitDirectories& directories, const std::atomic_bool& stopping)
{
    GitDirectories roots;
    for (const auto& dir : directories)
    {
        fs::path path(dir);
        while (!path.empty() && !stopping)
        {
            std::error_code ec;
            if (fs::exists(path / L".git", ec))
            {
                roots.insert(path.native());
                break;
            }
            if (path == path.root_path())
                break;
            path = path.parent_path();
        }
    }
    GitStatusMap marks;
    if (roots.empty())
        return marks;
    const auto exe = FindGit();
    if (exe.empty())
        return marks;
    for (const fs::path root : roots)
    {
        std::string records;
        if (stopping || !RunGit(exe, root, L"git --no-optional-locks -c core.fsmonitor=false status --porcelain=v1 -z --untracked-files=all --renames", records, stopping))
            continue;
        std::string_view remaining(records);
        while (auto entry = nextGitStatus(remaining))
        {
            if (stopping)
                return {};
            const auto x = entry->index, y = entry->worktree;
            auto path = root / CUnicodeUtils::StdGetUnicode(std::string(entry->path));
            path.make_preferred();
            GitMark mark;
            if (!entry->original.empty())
                mark.originalPath = (root / CUnicodeUtils::StdGetUnicode(std::string(entry->original))).native();
            mark.staged = x != ' ' && x != '?';
            mark.unstaged = y != ' ';
            if (x == 'U' || y == 'U' || (x == y && (x == 'A' || x == 'D')))
                mark.kind = L'!';
            else if (x == '?') mark.kind = L'?';
            else if (x == 'R' || y == 'R') mark.kind = L'R';
            else if (x == 'A' || y == 'A' || x == 'C') mark.kind = L'A';
            else if (x == 'D' || y == 'D') mark.kind = L'D';
            else mark.kind = L'M';
            marks[path.native()] = mark;
            mark.originalPath.clear();
            for (path = path.parent_path(); !path.empty(); path = path.parent_path())
            {
                auto& parent = marks[path.native()];
                if (mark.kind == L'!' || !parent.kind || (parent.kind != L'!' && mark.kind == L'M'))
                    parent = mark;
                parent.folder = true;
                if (path == root || path == path.root_path())
                    break;
            }
        }
    }
    return marks;
}

// Git resolves HEAD:./name relative to the working directory, including in worktrees.
bool ReadGitBlob(const std::wstring& name, std::string& bytes, const std::atomic_bool& stopping)
{
    const fs::path file(name);
    auto dir = file.parent_path();
    std::error_code ec;
    while (!dir.empty() && !fs::exists(dir / L".git", ec))
    {
        if (dir == dir.root_path())
            return false;
        dir = dir.parent_path();
    }
    const auto exe = FindGit();
    if (dir.empty() || exe.empty())
        return false;
    auto relative = file.lexically_relative(dir).generic_wstring();
    if (RunGit(exe, dir, L"git cat-file blob \"HEAD:" + relative + L"\"", bytes, stopping, GitOverlayMaxBytes))
        return true;
    if (!bytes.empty() || stopping)
        return false;
    // A staged addition (including in an unborn repository) has an empty baseline.
    std::string added;
    return RunGit(exe, dir, L"git --literal-pathspecs diff --cached --no-renames --diff-filter=A --name-only -z -- \"" + relative + L"\"", added, stopping) && !added.empty();
}
