#include "Session.h"
#include "ImageDiff.h"
#include <algorithm>
#include <charconv>
#include <ctime>
#include <climits>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace Review
{
using namespace ReviewPlatform;
std::string utf8(const fs::path& p)
{
    auto bytes = p.generic_u8string();
    return {bytes.begin(), bytes.end()};
}
namespace
{
constexpr size_t checkpointFileLimit = 256 * 1024 * 1024;

struct Git
{
    const fs::path& root;
    const std::atomic_bool& stop;
    TempDirectory temp;
    fs::path exe = gitExecutable();

    Result run(std::vector<fs::path> args) const
    {
        if (exe.empty()) throw std::runtime_error("Git is required for review.");
        args.insert(args.begin(), {"--no-optional-locks", "--literal-pathspecs"});
        return ReviewPlatform::run(exe, args, root, temp.path / "git", stop);
    }
    std::string operator()(std::vector<fs::path> args) const
    {
        auto result = run(std::move(args));
        if (result.code) throw std::runtime_error("Cannot read the selected Git comparison.");
        return std::move(result.output);
    }
};

std::string trim(std::string s)
{
    s.erase(s.find_last_not_of("\r\n") + 1);
    return s;
}
bool hash(const std::string& s)
{
    return (s.size() == 40 || s.size() == 64) && s.find_first_not_of("0123456789abcdef") == s.npos;
}
bool safe(const fs::path& path)
{
    return !path.empty() && !path.has_root_path() && *path.begin() != ".." && path.lexically_normal() == path;
}
std::string read(const fs::path& path, size_t limit = GitOverlayMaxBytes)
{
    const auto size = fs::file_size(path);
    if (size > limit) throw std::length_error("File is too large for review: " + utf8(path));
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot read review file.");
    std::string bytes(static_cast<size_t>(size), '\0');
    if (!input.read(bytes.data(), static_cast<std::streamsize>(size)) || input.peek() != std::char_traits<char>::eof()) throw std::runtime_error("Failed to read review file.");
    return bytes;
}
void write(const fs::path& path, const std::string& text)
{
    fs::create_directories(path.parent_path());
#ifndef _WIN32
    fs::permissions(path.parent_path(), fs::perms::owner_all);
#endif
    // Give each instance its own temporary file on the same filesystem.
    static const std::string suffix = "." + fingerprint(utf8(TempDirectory{}.path)).substr(0, 12) + ".tmp";
    const auto temp = fs::path(path).concat(suffix);
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    std::error_code error;
    if (out) fs::rename(temp, path, error);
    if (!out || error)
    {
        fs::remove(temp, error);
        throw std::runtime_error("Cannot save local review data.");
    }
}
int number(std::string_view s)
{
    int n = -1;
    std::from_chars(s.data(), s.data() + s.size(), n);
    return n;
}
int lines(const std::string& s)
{
    if (s.find('\0') != s.npos) return -1;
    return static_cast<int>(std::count(s.begin(), s.end(), '\n')) + (!s.empty() && s.back() != '\n');
}
void countChanges(Change& item, const std::string& base, const std::string& bytes, const std::atomic_bool& stop)
{
    item.added = item.removed = 0;
    if (base.find('\0') != base.npos || bytes.find('\0') != bytes.npos)
    {
        item.added = item.removed = -1;
        return;
    }
    auto overlay = CompareGitText(std::make_shared<const std::string>(NormalizeGitText(base)), bytes, stop);
    for (const auto& hunk : overlay.hunks)
    {
        item.added += hunk.added + hunk.modified;
        item.removed += lines(hunk.deleted) + hunk.modified;
    }
}

// Session::store stays in its ordinary form for comparison with workspace paths.
fs::path progressFile(const Session& session, const fs::path& file)
{
    return longPath(session.store) / "reviewed" / fingerprint(session.ref + "/" + session.checkpoint +
        (session.mode == Mode::Staged ? "/index/" : "/work/") + utf8(file));
}

std::string fileVersion(const fs::path& file, bool exact = false)
{
    if (fs::is_symlink(file)) return "link/" + fingerprint(utf8(fs::read_symlink(file)));
    if (!fs::is_regular_file(file)) return "-";
    const auto size = fs::file_size(file);
    if (size > (exact ? checkpointFileLimit : GitOverlayMaxBytes))
    {
        // Apple libc++ uses a wider file clock than std::to_string accepts.
        const auto ticks = fs::last_write_time(file).time_since_epoch().count();
        return std::to_string(size) + "/" + std::to_string(static_cast<long long>(ticks));
    }
    return fingerprint(read(file, checkpointFileLimit));
}
}

Session::Session(const fs::path& directory, const fs::path& data)
{
    root = directory.lexically_normal();
    if (!root.has_filename() && root.has_relative_path()) root = root.parent_path();
    store = data / "reviews" / fingerprint(utf8(root));
}

bool Session::contains(const fs::path& file) const
{
    return !root.empty() && safe(file.lexically_relative(root));
}

std::string Session::label() const
{
    switch (mode)
    {
        case Mode::Staged: return "Staged";
        case Mode::Previous: return "HEAD~1";
        case Mode::Main: return "From main";
        case Mode::Commit: return ref.substr(0, 9);
        case Mode::Checkpoint: return "Checkpoint";
        default: return "Working tree";
    }
}

void Session::select(Mode comparison, const std::string& revision)
{
    Session next = *this;
    next.mode = comparison;
    next.snapshot.clear();
    next.checkpoint.clear();
    next.ref = "HEAD";
    if (comparison == Mode::Checkpoint)
    {
        const auto data = longPath(store);
        std::ifstream saved(data / "checkpoint");
        if (!(saved >> next.checkpoint) || !hash(next.checkpoint))
            throw std::runtime_error("Save a review checkpoint first.");
        std::ifstream index(data / next.checkpoint / "files");
        if (!(index >> next.ref) || (!hash(next.ref) && next.ref != "-"))
            throw std::runtime_error("Cannot read checkpoint.");
        std::string path, id;
        while (index >> std::quoted(path) >> id)
        {
            auto file = pathFromUtf8(path);
            if (!safe(file) || (id != "-" && !hash(id))) throw std::runtime_error("Invalid checkpoint.");
            next.snapshot.emplace(file, id);
        }
    }
    else if (comparison != Mode::Working && comparison != Mode::Staged)
    {
        const std::atomic_bool stop{false};
        Git git{root, stop};
        if (comparison == Mode::Main)
        {
            auto base = git.run({"merge-base", "HEAD", "main"});
            if (base.code) base = git.run({"merge-base", "HEAD", "origin/main"});
            if (base.code) throw std::runtime_error("No common ancestor with main or origin/main.");
            next.ref = trim(base.output);
        }
        else
        {
            const auto rev = comparison == Mode::Previous ? "HEAD~1" : revision;
            if (rev.empty() || rev.find_first_of("\r\n\"") != rev.npos)
                throw std::runtime_error("Enter a Git commit or ref.");
            next.ref = trim(git({"rev-parse", "--verify", "--end-of-options", pathFromUtf8(rev + "^{commit}")}));
        }
        if (!hash(next.ref)) throw std::runtime_error("Cannot resolve that commit.");
    }
    *this = std::move(next);
}

void Session::saveCheckpoint(const std::atomic_bool& stop)
{
    Git git{root, stop};
    Session current = *this;
    current.select(Mode::Working);
    auto head = git.run({"rev-parse", "--verify", "HEAD"});
    current.ref = head.code ? "-" : trim(head.output);
    std::ostringstream index;
    index << current.ref << '\n';
    // Write each file once. A failed or cancelled capture must leave the
    // previous checkpoint usable and remove any partially copied sources.
    struct Pending
    {
        fs::path directory;
        ~Pending()
        {
            std::error_code ec;
            fs::remove_all(directory, ec);
        }
    };
    const auto files = current.changes(stop, false);
    const auto data = longPath(store);
    const auto staging = data / ("pending-" + fingerprint(utf8(TempDirectory{}.path)).substr(0, 16));
    if (!fs::create_directories(staging)) throw std::runtime_error("Cannot create review checkpoint.");
    Pending cleanup{staging};
#ifndef _WIN32
    fs::permissions(staging, fs::perms::owner_all);
#endif
    for (const auto& entry : files)
    {
        if (stop) throw std::runtime_error("Cancelled");
        const auto& file = entry.first;
        auto path = root / file;
        std::string id = "-";
        const auto status = fs::symlink_status(path);
        if (fs::is_regular_file(status))
        {
            auto bytes = read(path, checkpointFileLimit);
            id = fingerprint(bytes);
            if (!fs::exists(staging / id)) write(staging / id, bytes);
        }
        else if (fs::exists(status))
            throw std::runtime_error("Cannot checkpoint a modified submodule or symbolic link: " + utf8(file));
        index << std::quoted(utf8(file)) << ' ' << id << '\n';
    }
    const auto name = fingerprint(index.str());
    write(staging / "files", index.str());
    if (stop) throw std::runtime_error("Cancelled");
    if (!fs::exists(data / name)) fs::rename(staging, data / name);
    std::string old;
    std::ifstream(data / "checkpoint") >> old;
    write(data / "checkpoint", name);
    select(Mode::Checkpoint);
    if (hash(old) && old != name)
    {
        std::error_code ec;
        fs::remove_all(data / old, ec);
    }
}

// Code Review and Changed Functions consume the same inclusive, 1-based
// ranges. Read one patch for the whole workspace, then handle only paths
// that need a saved checkpoint blob or projection out of the index.
Ranges Session::ranges(const std::atomic_bool& stop) const
{
    Git git{root, stop};
    Ranges edits;
    const auto files = changes(stop, false);
    const bool staged = mode == Mode::Staged;
    if (!staged && ref != "-" && !files.empty() && (ref != "HEAD" || !git.run({"rev-parse", "--verify", "HEAD"}).code))
    {
        std::istringstream input(git({"-c", "core.quotepath=false", "diff", "--relative", "--no-ext-diff",
                                      "--no-textconv", "--no-color", "--no-renames", "--src-prefix=a/",
                                      "--dst-prefix=b/", "--unified=0", ref, "--", "."}));
        std::string        line;
        fs::path           f;
        while (!stop && std::getline(input, line))
        {
            if (line.starts_with("diff --git "))
                f.clear();
            else if (f.empty() && line.starts_with("+++ b/"))
            {
                line.erase(line.find_last_not_of("\r\t") + 1);
                f = pathFromUtf8(line.substr(6));
            }
            else if (!f.empty() && line.starts_with("@@ "))
            {
                const auto plus = line.find(" +");
                if (plus == line.npos)
                    continue;
                const auto end = line.data() + line.size();
                int first, count = 1;
                auto parsed = std::from_chars(line.data() + plus + 2, end, first);
                if (parsed.ec != std::errc{} || parsed.ptr == end || first < 0)
                    continue;
                if (*parsed.ptr == ',')
                    parsed = std::from_chars(parsed.ptr + 1, end, count);
                if (parsed.ec == std::errc{} && parsed.ptr != end && *parsed.ptr == ' ' &&
                    count >= 0 && (count == 0 || count - 1 <= INT_MAX - first))
                    edits[f].emplace_back(first, first + (std::max)(0, count - 1));
            }
        }
    }
    std::erase_if(edits, [&](const auto& entry) { return !files.contains(entry.first); });
    for (const auto& [file, change] : files)
    {
        if (stop) throw std::runtime_error("Cancelled");
        if (change.kind == 'D') continue;
        if (!staged && (change.kind == '?' || change.kind == 'A'))
        {
            edits[file] = {{1, INT_MAX}};
            continue;
        }
        if (!staged && !snapshot.contains(file) && edits.contains(file)) continue;
        auto& changed = edits[file];
        changed.clear();
        std::error_code ec;
        if (!fs::is_regular_file(fs::symlink_status(root / file, ec)) ||
            fs::file_size(root / file, ec) > GitOverlayMaxBytes || change.added < 0) continue;
        try
        {
            auto diff = overlay(file, stop);
            for (const auto& hunk : diff.hunks)
                changed.emplace_back(hunk.line + 1, hunk.line + (std::max)(1, hunk.added + hunk.modified));
        }
        catch (const std::length_error&) { /* Oversized baseline. Keep reviewing other files. */ }
    }
    return edits;
}

StatusStyle statusStyle(char status)
{
    switch (status)
    {
        case 'U': case '!': return {"Conflict", 0xff98c3, 0x9c1859};
        case 'D': return {"Deleted", 0xff8981, 0xa61919};
        case '?': return {"New", 0x65dccc, 0x066d63};
        case 'A': return {"Added", 0x82d291, 0x196f39};
        case 'R': return {"Renamed", 0x82bfff, 0x1b62a7};
        case 'C': return {"Copied", 0xc3acff, 0x643aab};
        case 'T': return {"Type changed", 0xc3acff, 0x643aab};
        case 'M': return {"Modified", 0xefc069, 0x855500};
        default: return {"Changed", 0xefc069, 0x855500};
    }
}

std::string Change::label(char status) const
{
    std::string text = reviewed ? "\xe2\x9c\x93 " : outdated ? "\xe2\x86\xbb " : "";
    return text + statusStyle(status).name;
}

std::string Change::details(char status, bool staged, bool unstaged) const
{
    std::string text = statusStyle(status).name;
    if (status == '?') text += " (untracked)";
    else if (status != 'U' && status != '!')
    {
        if (staged && unstaged) text += " (staged and unstaged changes)";
        else if (staged) text += " (staged)";
        else if (unstaged) text += " (unstaged)";
    }
    // The review diff treats a rename or copy as a whole new file.
    // Avoid reporting its entire length as additions in the status tooltip.
    if (!version.empty() && added >= 0 && removed >= 0 && status != 'R' && status != 'C')
    {
        text += "\n" + std::to_string(added) + (added == 1 ? " line added, " : " lines added, ");
        text += std::to_string(removed) + (removed == 1 ? " line removed" : " lines removed");
    }
    if (reviewed) text += "\nReviewed";
    else if (outdated) text += "\nChanged since review";
    return text;
}

Changes Session::changes(const std::atomic_bool& stop, bool progress) const
{
    Git git{root, stop};
    Changes result;
    const bool staged = mode == Mode::Staged;
    const bool unborn = ref == "-" || (ref == "HEAD" && git.run({"rev-parse", "--verify", "HEAD"}).code);
    if (!unborn || staged)
    {
        std::vector<fs::path> args{"diff", "--relative", "--no-ext-diff", "--no-textconv", "--no-renames",
                                   "--raw", "--numstat", "--no-abbrev", "-z"};
        if (staged) args.emplace_back("--cached");
        if (!unborn) args.emplace_back(ref);
        args.insert(args.end(), {"--", "."});
        std::istringstream input(git(std::move(args)));
        std::string record;
        while (std::getline(input, record, '\0'))
        {
            if (record.empty()) continue;
            if (record.front() == ':')
            {
                std::string file;
                if (!std::getline(input, file, '\0')) throw std::runtime_error("Incomplete Git output.");
                auto& item = result[pathFromUtf8(file)];
                item.kind = record.back();
                // The raw destination ID changes from zero to a blob ID when
                // staging. Only the staged view should use that ID. A fixed
                // comparison already identifies its base in progressFile().
                if (staged) item.version = record;
                else if (mode == Mode::Working && item.kind != 'A')
                {
                    std::istringstream fields(record);
                    std::string oldMode, newMode;
                    fields >> oldMode >> newMode >> item.version;
                }
            }
            else
            {
                const auto tab = record.find('\t'), path = record.find('\t', tab + 1);
                if (tab == record.npos || path == record.npos) continue;
                auto& item = result[pathFromUtf8(record.substr(path + 1))];
                item.added = number(record);
                item.removed = number(std::string_view(record).substr(tab + 1));
            }
        }
    }
    if (!staged)
    {
        std::vector<fs::path> args{"ls-files", "--others", "--exclude-standard", "-z"};
        if (unborn) args.emplace_back("--cached");
        args.insert(args.end(), {"--", "."});
        std::istringstream input(git(std::move(args)));
        std::string path;
        while (std::getline(input, path, '\0'))
        {
            auto file = pathFromUtf8(path);
            if (stop) throw std::runtime_error("Cancelled");
            std::error_code ec;
            const auto status = fs::symlink_status(root / file, ec);
            if (unborn && status.type() == fs::file_type::not_found) continue;
            auto& item = result[file];
            try
            {
                // A file removed from the index can be restored as untracked.
                // Compare that copy against the requested commit before counting it.
                if (item.kind == 'D' && !snapshot.contains(file) &&
                    fs::is_regular_file(status) && fs::file_size(root / file) <= GitOverlayMaxBytes)
                {
                    auto base = texts(file, stop).first;
                    auto bytes = read(root / file);
                    if (base == bytes)
                        result.erase(file);
                    else
                    {
                        item.kind = 'M';
                        countChanges(item, base, bytes, stop);
                    }
                    continue;
                }
                item.kind = unborn ? 'A' : '?';
                item.added = -1;
                if (progress && fs::is_regular_file(status) && fs::file_size(root / file) <= GitOverlayMaxBytes)
                    item.added = lines(read(root / file));
            }
            catch (const std::exception&)
            {
                if (stop) throw;
                item.added = item.removed = -1;
                item.version.clear();
            }
        }
    }
    // A checkpoint is a commit plus just the files which differed from it.
    // Revisit even paths which have since been restored to the commit.
    const auto saved = longPath(store) / checkpoint;
    for (const auto& [file, id] : snapshot)
    {
        if (stop) throw std::runtime_error("Cancelled");
        auto path = root / file;
        auto version = fileVersion(path, true);
        if (version == id)
        {
            result.erase(file);
            continue;
        }
        auto& item = result[file];
        item.version = id;
        item.kind = id == "-" ? 'A' : version == "-" ? 'D' : 'M';
        item.added = item.removed = 0;
        if (version.starts_with("link/") ||
            (id != "-" && fs::file_size(saved / id) > GitOverlayMaxBytes) ||
            (version != "-" && fs::file_size(path) > GitOverlayMaxBytes))
            item.added = item.removed = -1;
        else
        {
            auto base = id == "-" ? "" : read(saved / id);
            auto now = version == "-" ? "" : read(path);
            countChanges(item, base, now, stop);
        }
    }
    if (!store.empty() && contains(store))
        std::erase_if(result, [&](const auto& row) { return safe((root / row.first).lexically_relative(store)); });
    if (progress)
        for (auto& [file, item] : result)
        {
            if (stop) throw std::runtime_error("Cancelled");
            try
            {
                if (!staged)
                {
                    const auto path = root / file;
                    const auto status = fs::symlink_status(path);
                    if (fs::is_directory(status))
                    {
                        const Git nested{path, stop};
                        item.version += "gitlink/" + nested({"rev-parse", "--verify", "HEAD"});
                        item.version += nested({"status", "--porcelain", "--untracked-files=no"});
                    }
                    else
                    {
                        item.version += fileVersion(path);
                        if (fs::is_regular_file(status) && (status.permissions() & fs::perms::owner_exec) != fs::perms::none)
                            item.version += "/executable";
                    }
                }
                item.version = fingerprint(item.version);
            }
            catch (const std::exception&)
            {
                if (stop) throw;
                // Keep the row visible, but never mark unreadable content as reviewed.
                item.version.clear();
                continue;
            }
            std::string version;
            if (std::ifstream(progressFile(*this, file)) >> version)
            {
                item.reviewed = version == item.version;
                item.outdated = !item.reviewed;
            }
        }
    return result;
}

// Keep the raw blob intact for binary comparisons, including embedded NULs.
// A missing revision is different from an existing file containing zero bytes.
static std::optional<std::string> revisionBytes(const Session& session, const fs::path& file,
                                                 const Git& git, bool staged, size_t limit)
{
    if (!staged)
    {
        if (auto saved = session.snapshot.find(file); saved != session.snapshot.end())
        {
            if (saved->second == "-") return {};
            return read(longPath(session.store) / session.checkpoint / saved->second, limit);
        }
        if (session.ref == "-") return {};
    }
    const auto spec = pathFromUtf8((staged ? "" : session.ref) + ":./" + utf8(file));
    auto size = git.run({"cat-file", "-s", spec});
    if (size.code)
    {
        if (staged && !git({"ls-files", "--unmerged", "--", file}).empty())
            throw std::runtime_error("Resolve the merge conflict before comparing the staged file.");
        return {};
    }
    const auto n = number(size.output);
    if (n < 0 || static_cast<size_t>(n) > limit) throw std::length_error("Git blob too large.");
    return git({"cat-file", "blob", spec});
}

std::pair<std::string, std::optional<std::string>> Session::texts(const fs::path& file, const std::atomic_bool& stop) const
{
    if (!safe(file)) throw std::runtime_error("Choose a file in the active workspace.");
    Git git{root, stop};
    std::pair<std::string, std::optional<std::string>> result;
    result.first = revisionBytes(*this, file, git, false, GitOverlayMaxBytes).value_or("");
    if (mode == Mode::Staged) result.second = revisionBytes(*this, file, git, true, GitOverlayMaxBytes).value_or("");
    return result;
}

std::optional<std::string> imageBytes(const Session& session, const fs::path& file, bool after,
                                      const std::atomic_bool& stop)
{
    if (!safe(file) || !isImage(file)) throw std::runtime_error("Choose a workspace image.");
    constexpr size_t limit = 32 * 1024 * 1024;
    if (!after || session.mode == Mode::Staged)
        return revisionBytes(session, file, Git{session.root, stop}, after, limit);
    const auto path = session.root / file;
    const auto status = fs::symlink_status(path);
    if (!fs::exists(status)) return {};
    if (!fs::is_regular_file(status)) throw std::runtime_error("Not an image file.");
    return read(path, limit);
}

std::vector<SignatureSource> Session::signatureSources(const std::atomic_bool& stop) const
{
    std::vector<SignatureSource> sources;
    // The UI's Scintilla matcher needs both versions. Bound the text held
    // while the worker is preparing the workspace for the UI thread.
    constexpr size_t maxSourceBytes = 64 * 1024 * 1024;
    size_t bytes = 0;
    for (const auto& [file, change] : changes(stop, false))
    {
        if (stop) throw std::runtime_error("Cancelled");
        if (!supportsSignatures(file)) continue;
        const auto path = root / file;
        if (mode != Mode::Staged && change.kind != 'D' &&
            (!fs::is_regular_file(fs::symlink_status(path)) || fs::file_size(path) > GitOverlayMaxBytes)) continue;
        std::string before, after;
        try
        {
            auto versions = texts(file, stop);
            before = std::move(versions.first);
            if (versions.second) after = std::move(*versions.second);
            else if (change.kind != 'D') after = read(path);
        }
        catch (const std::length_error&) { continue; } // Same size limit on either side of the diff.
        if (before == after || before.find('\0') != before.npos || after.find('\0') != after.npos) continue;
        bytes += before.size() + after.size();
        if (bytes > maxSourceBytes)
            throw std::runtime_error("More than 64 MiB of changed source. Open a smaller workspace folder.");
        sources.push_back({file, std::move(before), std::move(after)});
    }
    return sources;
}

GitOverlay Session::overlay(const fs::path& file, const std::atomic_bool& stop) const
{
    auto [base, staged] = texts(file, stop);
    auto current = fs::is_regular_file(fs::symlink_status(root / file)) ? read(root / file) : std::string();
    return CompareReviewText(NormalizeGitText(base), staged, current, stop);
}

void Session::mark(const fs::path& file, const Change& change, bool reviewed) const
{
    if (!safe(file) || change.version.empty()) throw std::runtime_error("Select a changed file first.");
    const auto path = progressFile(*this, file);
    if (reviewed) write(path, change.version);
    else fs::remove(path);
}

Notes Session::notes() const
{
    Notes result;
    std::ifstream input(longPath(store) / "notes", std::ios::binary);
    std::string name, text;
    int line;
    while (input >> std::quoted(name) >> line >> std::quoted(text))
    {
        auto path = pathFromUtf8(name);
        if (line > 0 && safe(path)) result[{path, line}] = text;
    }
    return result;
}

static void saveNotes(const fs::path& store, const Notes& all)
{
    std::ostringstream data;
    for (const auto& [key, body] : all)
        data << std::quoted(utf8(key.first)) << ' ' << key.second << ' ' << std::quoted(body) << '\n';
    write(longPath(store) / "notes", data.str());
}

void Session::moveNotes(const fs::path& file, const std::map<int, std::string>& positions) const
{
    auto all = notes();
    std::map<int, std::string> saved;
    std::erase_if(all, [&](const auto& row) {
        if (row.first.first != file) return false;
        saved[row.first.second] = row.second;
        return true;
    });
    if (saved == positions || saved.size() != positions.size()) return;
    // Do not discard notes on deleted lines or overwrite an edit from another instance.
    auto old = saved.begin();
    for (const auto& [line, text] : positions)
    {
        if (old++->second != text) return;
        all[{file, line}] = text;
    }
    saveNotes(store, all);
}

void Session::note(const fs::path& file, int line, const std::string& text) const
{
    if (!safe(file) || line < 1) throw std::runtime_error("Select a line in the active workspace.");
    auto all = notes();
    if (text.empty()) all.erase({file, line});
    else all[{file, line}] = text;
    saveNotes(store, all);
}

std::string Session::markdown() const
{
    std::string result;
    for (const auto& [key, text] : notes())
    {
        if (result.empty()) result = "## Review notes\n\n";
        result += "- `" + utf8(key.first) + ":" + std::to_string(key.second) + "` \xe2\x80\x94 " + text + "\n";
    }
    return result;
}

std::string blame(const fs::path& file, int line, const std::atomic_bool& stop)
{
    if (line < 1 || file.empty()) return {};
    auto dir = file.parent_path();
    Git git{dir, stop};
    auto range = std::to_string(line) + ",+1";
    auto result = git.run({"blame", "--line-porcelain", "-L", range, "--", file.filename()});
    if (result.code || result.output.empty()) return {};
    std::istringstream input(result.output);
    std::string s, id, author, date, summary;
    input >> id;
    if (!hash(id)) return {};
    if (id.find_first_not_of('0') == id.npos) return "Uncommitted change";
    while (std::getline(input, s))
    {
        if (s.starts_with("author ")) author = s.substr(7);
        if (s.starts_with("author-time "))
        {
            std::time_t timestamp = 0;
            auto parsed = std::from_chars(s.data() + 12, s.data() + s.size(), timestamp);
            std::tm local{};
#ifdef _WIN32
            bool valid = localtime_s(&local, &timestamp) == 0;
#else
            bool valid = localtime_r(&timestamp, &local) != nullptr;
#endif
            char day[16]{};
            if (parsed.ec == std::errc{} && valid && std::strftime(day, sizeof(day), "%Y-%m-%d", &local))
                date = std::string(day) + "  ";
        }
        if (s.starts_with("summary ")) summary = s.substr(8);
    }
    return author + "  " + date + id.substr(0, 9) + "\n" + summary;
}
}
