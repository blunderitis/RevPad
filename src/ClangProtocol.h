#pragma once

#include <charconv>
#include <chrono>
#include <cctype>
#include <climits>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace ClangProtocol
{
constexpr auto requestTimeout = std::chrono::seconds(30);
}

namespace LanguageServer
{
enum class Tool { Clangd, RustAnalyzer, Gopls };

inline Tool tool(const std::filesystem::path& file)
{
    if (file.extension() == ".rs") return Tool::RustAnalyzer;
    if (file.extension() == ".go") return Tool::Gopls;
    return Tool::Clangd;
}

// The server is healthy but has not finished loading the project. Keep it
// running: restarting it would discard the progress made so far.
struct StillLoading : std::runtime_error
{
    StillLoading() : std::runtime_error("rust-analyzer is still loading this project. Try again shortly.") {}
};

// rust-analyzer returns empty results until the project is loaded, and again
// while it reloads a changed project. Use its status notifications to tell
// these from a symbol that has no results.
struct Startup
{
    // The connection's mutex guards these fields.
    bool notified = false;
    bool quiescent = false;
    bool silent = false;

    void status(bool idle)
    {
        notified = true;
        quiescent = idle;
    }

    // Call without holding the mutex. The limit applies to loading, not to the requests.
    template<class Request, class Empty>
    auto lookup(std::mutex& mutex, std::condition_variable& ready, const bool& closed,
                std::chrono::milliseconds limit, Request request, Empty empty)
    {
        std::optional<std::chrono::steady_clock::time_point> deadline;
        for (;;)
        {
            bool loaded;
            {
                std::lock_guard lock(mutex);
                loaded = quiescent;
            }
            auto result = request();
            if (!empty(result))
                return result;
            std::unique_lock lock(mutex);
            if (!notified && !silent)
            {
                // Older servers can ignore the optional status capability.
                ready.wait_for(lock, std::chrono::seconds(1), [&] { return closed || notified; });
                silent = !notified;
            }
            // Loading can finish between the reply and this check, so trust an
            // empty result only if the server was also ready when asked.
            if (!notified || (loaded && quiescent))
                return result;
            if (!deadline)
                deadline = std::chrono::steady_clock::now() + limit;
            ready.wait_until(lock, *deadline, [&] { return closed || quiescent; });
            if (closed)
                throw std::runtime_error("rust-analyzer disconnected.");
            if (!quiescent)
                throw StillLoading();
        }
    }
};

constexpr const char* executable(Tool server)
{
    if (server == Tool::RustAnalyzer) return "rust-analyzer";
    if (server == Tool::Gopls) return "gopls";
    return "clangd";
}

constexpr const char* languageId(Tool server, bool c)
{
    if (server == Tool::RustAnalyzer) return "rust";
    if (server == Tool::Gopls) return "go";
    return c ? "c" : "cpp";
}

inline bool contains(const std::filesystem::path& root, const std::filesystem::path& file)
{
    const auto relative = file.lexically_relative(root);
    return !relative.empty() && *relative.begin() != "..";
}

// A monorepo can have a Cargo project and several Go modules. Start the
// server in the selected file's project and keep unrelated tabs out of it.
inline std::filesystem::path projectRoot(const std::filesystem::path& workspace, const std::filesystem::path& file)
{
    const auto server = tool(file);
    if (server == Tool::Clangd) return workspace;
    const bool inside = contains(workspace, file);
    for (auto dir = file.parent_path(); !dir.empty(); dir = dir.parent_path())
    {
        std::error_code error;
        if (server == Tool::RustAnalyzer ? std::filesystem::is_regular_file(dir / "Cargo.toml", error) :
            (std::filesystem::is_regular_file(dir / "go.mod", error) || std::filesystem::is_regular_file(dir / "go.work", error)))
            return dir;
        if (dir == dir.root_path() || dir == workspace || std::filesystem::exists(dir / ".git", error)) break;
    }
    return inside ? workspace : file.parent_path();
}
}

namespace ClangProtocol
{
constexpr size_t maxMessageBytes = 64 * 1024 * 1024;

inline std::optional<int> integer(double value)
{
    if (value >= 0 && value <= INT_MAX && value == static_cast<int>(value))
        return static_cast<int>(value);
    return {};
}

// Servers can return c:\ for a file opened as C:\. RevPad compares paths
// exactly, so keep the drive letter used by the workspace.
inline std::wstring matchDrive(std::wstring path, const std::wstring& workspace)
{
    auto drive = [](const std::wstring& name) {
        if (name.size() < 2 || name[1] != L':') return L'\0';
        return name[0] >= L'a' && name[0] <= L'z' ? static_cast<wchar_t>(name[0] - L'a' + L'A') : name[0];
    };
    if (drive(path) && drive(path) == drive(workspace))
        path[0] = workspace[0];
    return path;
}

constexpr size_t maxHeaderBytes = 16 * 1024;

template<class NextByte>
bool readHeaderLine(std::string& line, NextByte next)
{
    line.clear();
    while (line.size() < maxHeaderBytes)
    {
        const int byte = next();
        if (byte < 0 || !byte || byte == '\n') return false;
        if (byte == '\r') return next() == '\n';
        line.push_back(static_cast<char>(byte));
    }
    return false;
}

// The caller reads complete CRLF-delimited lines. A blank line ends the
// header. EOF, duplicate lengths and partially parsed numbers fail closed.
template<class ReadLine>
std::optional<size_t> contentLength(ReadLine readLine)
{
    std::optional<size_t> length;
    std::string line;
    size_t remaining = maxHeaderBytes;
    while (readLine(line))
    {
        if (remaining < 2 || line.size() > remaining - 2) return {};
        remaining -= line.size() + 2;
        if (line.empty())
            return length;
        auto colon = line.find(':');
        if (colon == line.npos || !colon)
            return {};
        for (size_t i = 0; i < colon; ++i)
            line[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(line[i])));
        if (line.compare(0, colon, "content-length") != 0)
            continue;
        const auto first = line.find_first_not_of(" \t", colon + 1);
        if (length || first == line.npos)
            return {};
        size_t bytes;
        const char* end = line.data() + line.find_last_not_of(" \t") + 1;
        const auto parsed = std::from_chars(line.data() + first, end, bytes);
        if (parsed.ec != std::errc{} || parsed.ptr != end || !bytes || bytes > maxMessageBytes)
            return {};
        length = bytes;
    }
    return {};
}
}
