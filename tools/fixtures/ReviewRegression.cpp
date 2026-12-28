#include "Scanner.h"
#include "ScannerPlatform.h"
#include "Session.h"
#include <chrono>
#include <fstream>
#include <iostream>
#include <vector>

namespace fs = std::filesystem;
static void checkSession()
{
    ReviewPlatform::TempDirectory temp;
    // Checkpoints use nested hashes. Start from a folder that takes them past the
    // traditional Windows path limit, whatever the length of the temporary path.
    struct DataDirectory
    {
        fs::path path;
        ~DataDirectory()
        {
            std::error_code ec;
            fs::remove_all(ReviewPlatform::longPath(path), ec);
        }
    } data{temp.path / std::string(120, 'd')};
    const auto repo = temp.path / "repo";
    auto folder = repo / "some source";
    fs::create_directories(folder);
    const auto path = folder / "first file.cpp";
    const auto second = folder / "other.cpp";
    std::atomic_bool stop{false};
    auto git = [&](std::vector<fs::path> args) {
        auto result = ReviewPlatform::run(ReviewPlatform::gitExecutable(), args, repo, temp.path / "log", stop);
        if (result.code) throw std::runtime_error("Review Git setup failed");
        return result.output;
    };
    auto save = [&](const fs::path& file, const char* text) { std::ofstream(file, std::ios::binary) << text; };
    git({"init", "-q", "-b", "main"});
    git({"config", "core.autocrlf", "false"});
    git({"config", "user.name", "Reviewer"});
    git({"config", "user.email", "test@example.invalid"});
    save(path, "a\nb\nc\n");
    save(second, "unchanged\n");
    save(repo / ".gitignore", "*.ignored\n");
    git({"add", "."});
    git({"commit", "-qm", "original"});
    if (Review::blame(path, 2, stop).find("Reviewer") == std::string::npos)
        throw std::runtime_error("Blame missed the original author");
    git({"checkout", "-qb", "feature"});
    save(path, "a\nstaged\nc\n");
    git({"add", "."});
    save(path, "extra\na\nstaged\nc\n");
    save(folder / "new.rs", "fn main() {}\n");
    save(folder / "extra.ignored", "ignored");
    fs::remove(second);
    Review::Session review(folder, data.path);
    auto files = review.changes(stop);
    auto name = path.filename();
    if (files.size() != 3 || files.at(name).added != 2 || files.at(name).removed != 1 ||
        files.at(second.filename()).kind != 'D' || files.at("new.rs").kind != '?')
        throw std::runtime_error("Working tree counts or subfolder paths are wrong");
    if (files.at(name).label('M') != "Modified" || files.at(second.filename()).label('D') != "Deleted" ||
        files.at("new.rs").label('?') != "New" || !files.at("new.rs").details('?', false, false).starts_with("New (untracked)") ||
        files.at(name).details('M', true, true) != "Modified (staged and unstaged changes)\n2 lines added, 1 line removed")
        throw std::runtime_error("Expected short Git status words and detailed counts on hover");
    if (files.at(name).details('R', true, false) != "Renamed (staged)" ||
        Review::statusStyle('M').dark == Review::statusStyle('?').dark ||
        Review::statusStyle('D').light == Review::statusStyle('A').light)
        throw std::runtime_error("Expected distinct status colors and accurate rename details");
    review.select(Review::Mode::Staged);
    auto staged = review.changes(stop);
    auto input = review.signatureSources(stop);
    if (input.size() != 1 || input[0].before != "a\nb\nc\n" || input[0].after != "a\nstaged\nc\n")
        throw std::runtime_error("Signature comparison used unstaged edits for the staged comparison");
    auto diff = review.overlay(name, stop);
    if (staged.size() != 1 || staged.at(name).added != 1 || diff.hunks.size() != 1 ||
        diff.hunks.front().line != 2 || diff.hunks.front().start >= 0)
        throw std::runtime_error("Staged changes mixed with later edits");
    review.select(Review::Mode::Working);
    review.mark(name, files.at(name), true);
    Review::Session reopened(folder, data.path);
    if (!reopened.changes(stop).at(name).reviewed)
        throw std::runtime_error("Review progress did not survive reopening");
    review.note(name, 2, "A \"local\" comment");
    if (reopened.markdown().find("first file.cpp:2") == std::string::npos ||
        reopened.notes().at({name, 2}) != "A \"local\" comment") throw std::runtime_error("Lost a review note");
    reopened.note(name, 2, "");
    if (!review.markdown().empty()) throw std::runtime_error("Did not clear the note");
    const auto status = git({"status", "--porcelain=v1"});
    review.saveCheckpoint(stop);
    if (!review.changes(stop).empty() || git({"status", "--porcelain=v1"}) != status)
        throw std::runtime_error("Snapshot modified the worktree or index");
    stop = true;
    bool cancelled = false;
    try { review.saveCheckpoint(stop); }
    catch (const std::exception&) { cancelled = true; }
    stop = false;
    if (!cancelled) throw std::runtime_error("Checkpoint ignored cancellation");
    git({"add", "-A"});
    git({"commit", "-qm", "agent changes"});
    reopened.select(Review::Mode::Checkpoint);
    if (!reopened.changes(stop).empty()) throw std::runtime_error("A commit invalidated the checkpoint");
    save(path, "a\nb\nc\n");
    save(second, "unchanged\n");
    fs::remove(folder / "new.rs");
    auto delta = reopened.changes(stop);
    auto compared = reopened.signatureSources(stop);
    if (compared.size() != 3 || compared[0].before != "extra\na\nstaged\nc\n" ||
        compared[0].after != "a\nb\nc\n" || compared[1].file != "new.rs" || !compared[1].after.empty())
        throw std::runtime_error("Signature comparison missed checkpoint contents or a deleted file");
    if (delta.size() != 3 || delta.at(name).added != 1 || delta.at(second.filename()).kind != 'A' ||
        delta.at("new.rs").kind != 'D' || reopened.overlay(name, stop).hunks.empty())
        throw std::runtime_error("Checkpoint missed edits restored to an earlier commit");
    reopened.select(Review::Mode::Working);
    if (!reopened.changes(stop).at(name).outdated) throw std::runtime_error("Stale reviewed status was not reset");
    for (auto mode : {Review::Mode::Previous, Review::Mode::Main, Review::Mode::Commit})
    {
        reopened.select(mode, "main");
        if (!reopened.changes(stop).empty()) throw std::runtime_error("A commit comparison missed the restored baseline");
    }
    bool rejected = false;
    try { reopened.select(Review::Mode::Commit, "--all"); }
    catch (const std::exception&) { rejected = true; }
    if (!rejected || !reopened.changes(stop).empty()) throw std::runtime_error("Bad revision changed comparison");
    reopened.select(Review::Mode::Checkpoint);
    save(folder / "followup.go", "package followup\n");
    reopened.mark("followup.go", reopened.changes(stop).at("followup.go"), true);
    git({"add", "-A"});
    if (!reopened.changes(stop).at("followup.go").reviewed)
        throw std::runtime_error("Staging unchanged content invalidated review progress");
    git({"commit", "-qm", "follow-up changes"});
    if (!reopened.changes(stop).at("followup.go").reviewed)
        throw std::runtime_error("Committing unchanged content invalidated review progress");
    save(folder / "followup.go", "package edited\n");
    if (!reopened.changes(stop).at("followup.go").outdated)
        throw std::runtime_error("A new edit did not reopen a reviewed file");

    const auto large = folder / "large.dat";
    save(large, "");
    fs::resize_file(large, GitOverlayMaxBytes + 1);
    reopened.mark(large.filename(), reopened.changes(stop).at(large.filename()), true);
    if (!reopened.changes(stop).at(large.filename()).reviewed)
        throw std::runtime_error("Unchanged large file lost review progress");
    fs::last_write_time(large, fs::last_write_time(large) + std::chrono::seconds(5));
    if (!reopened.changes(stop).at(large.filename()).outdated)
        throw std::runtime_error("A changed timestamp did not reopen a large file");
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    if (argc != 2)
        return 2;
    auto engine = fs::absolute(argv[1]);
    auto root = ReviewPlatform::temporaryDirectory();
    auto previous = fs::current_path();
    int  result   = 1;
    try
    {
        checkSession();
        fs::current_path(root);
        std::atomic_bool stop{false};
        auto git = [&](std::vector<fs::path> args) {
            if (ReviewPlatform::run(ReviewPlatform::gitExecutable(), args, root, root / "git.log", stop).code)
                throw std::runtime_error("Git fixture setup failed");
        };
        git({"init", "-q"});
        git({"config", "diff.noprefix", "true"});
        std::ofstream("original.cpp") << "int area(int width,int height) {\n if(width>37) return width*height;\n return width+1;\n}\n";
        git({"add", "original.cpp"});
        git({"-c", "user.name=Test", "-c", "user.email=test@example.invalid", "commit", "-qm", "baseline"});
        std::ofstream("original.cpp", std::ios::app) << "int tracked(int n) { if (n > 79) return n; return 0; }\n";
        fs::permissions("original.cpp", fs::perms::owner_write, fs::perm_options::remove);
        std::ofstream("new copy.cpp") << "int copied(int w,int h) { /* deliberate clone */\n if(w>37)return w*h; return w+1; }\n"
                                         "int different(int w,int h) { if(w>37)return w*w; return w+1; }\n"
                                         "int bug(){int *p=0;return *p;}\n"
                                         "int named(int w){constexpr int limit=99;if(w>limit)return w;return 0;}\n";
        bool             inGit = false, nullPointer = false;
        int              clones = 0, numbers = 0, changed = 0;
        auto             summary = Scan(
            root, engine, stop, inGit, [&](Finding f) {
            if(f.kind==L"Possible duplicate") {
                if(f.first.name!=L"copied" || !f.first.changed || f.other.name!=L"area" || f.other.changed)
                    throw std::runtime_error("Incorrect duplicate pair");
                ++clones;
            }
            if(f.kind==L"Magic number"){++numbers;if(f.first.changed)++changed;}
            if(f.detail.starts_with(L"nullPointer")) nullPointer=true; }, [](auto) {});
        if (!inGit || summary != L"2 saved files reviewed" || clones != 1 || numbers != 4 || changed != 3 || !nullPointer)
            throw std::runtime_error("Unexpected workspace findings");
        ReviewPlatform::TempDirectory data;
        Review::Session baseline(root, data.path);
        baseline.saveCheckpoint(stop);
        changed = 0;
        Scan(root, engine, stop, inGit, [&](Finding finding) {
            if (finding.first.changed || finding.other.changed) ++changed;
        }, [](auto) {}, &baseline);
        if (changed) throw std::runtime_error("Analysis ignored the selected checkpoint");
        std::cout << "Passed review checkpoints, progress, notes, staged and branch comparisons, blame\n";
        std::cout << "Passed duplicate, near-match, magic-number, Cppcheck and Git filtering checks\n";
        result = 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
    }
    fs::current_path(previous);
    for (const auto& item : fs::recursive_directory_iterator(root))
        if (item.is_regular_file())
            ReviewPlatform::makeWritable(item.path());
    fs::remove_all(root);
    return result;
}
