#include "Scanner.h"
#include "ScannerPlatform.h"
#include <fstream>
#include <iostream>
#include <vector>

namespace fs = std::filesystem;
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
