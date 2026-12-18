#pragma once
#include "../SchemeSource.h"

#include "ScannerPlatform.h"
#include "../GitOverlay.h"
#include <map>
#include <optional>

namespace Review
{
namespace fs = std::filesystem;
enum class Mode { Working, Staged, Previous, Main, Commit, Checkpoint };
inline constexpr int comparisonCount = static_cast<int>(Mode::Checkpoint) + 1;
struct StatusStyle
{
    const char* name;
    unsigned dark, light; // RGB
};
StatusStyle statusStyle(char status);
struct Change
{
    char kind = 'M';
    int added = 0, removed = 0;
    bool reviewed = false, outdated = false;
    std::string version;
    bool operator==(const Change&) const = default;
    std::string label(char status) const;
    std::string details(char status, bool staged, bool unstaged) const;
};
inline bool supportsSignatures(const fs::path& file)
{
    const auto ext = file.extension();
    return ext == ".c" || ext == ".C" || ext == ".cpp" || ext == ".cc" || ext == ".cxx" ||
           ext == ".h" || ext == ".hh" || ext == ".hpp" || ext == ".hxx" || ext == ".ipp" ||
           ext == ".rs" || ext == ".go" || Scheme::isFile(file);
}
struct SignatureSource
{
    fs::path file;
    std::string before, after;
};
using Changes = std::map<fs::path, Change>;
using Ranges = std::map<fs::path, std::vector<std::pair<int, int>>>;
using Notes = std::map<std::pair<fs::path, int>, std::string>;

// Pass a value copy to background workers. All paths in Changes and Notes
// are relative to the workspace (which may itself be a Git subdirectory).
struct Session
{
    fs::path root, store;
    Mode mode = Mode::Working;
    std::string ref = "HEAD";
    bool hideReviewed = false;
    std::map<fs::path, std::string> snapshot;
    std::string checkpoint;

    Session() = default;
    Session(const fs::path& directory, const fs::path& data);
    bool contains(const fs::path& file) const;
    std::string label() const;
    void select(Mode comparison, const std::string& revision = {});
    void saveCheckpoint(const std::atomic_bool& stop);
    std::vector<SignatureSource> signatureSources(const std::atomic_bool& stop) const;
    Ranges ranges(const std::atomic_bool& stop) const;
    Changes changes(const std::atomic_bool& stop, bool progress = true) const;
    // Return the base and optional staged blob. A missing file on either
    // side of an addition/deletion is represented by empty text.
    std::pair<std::string, std::optional<std::string>> texts(const fs::path& file, const std::atomic_bool& stop) const;
    GitOverlay overlay(const fs::path& file, const std::atomic_bool& stop) const;
    void mark(const fs::path& file, const Change& change, bool reviewed) const;
    Notes notes() const;
    void moveNotes(const fs::path& file, const std::map<int, std::string>& positions) const;
    void note(const fs::path& file, int line, const std::string& text) const;
    std::string markdown() const;
};
std::string utf8(const fs::path& p);
std::string blame(const fs::path& file, int line, const std::atomic_bool& stop);
}
