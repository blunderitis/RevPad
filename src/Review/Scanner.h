#pragma once
#include <atomic>
#include <filesystem>
#include <functional>
#include <string>

namespace Review { struct Session; }
struct Spot
{
    std::filesystem::path file;
    int                   line = 1, end = 1;
    std::wstring          name;
    bool                  changed = false;
};
struct Finding
{
    std::wstring kind, detail;
    Spot         first, other;
};
using Report = std::function<void(Finding)>;
using Status = std::function<void(std::wstring)>;
std::wstring Wide(const std::string& utf8);
std::wstring Scan(const std::filesystem::path& root, const std::filesystem::path& engine,
                  const std::atomic_bool& stop, bool& inGit, const Report& report, const Status& status,
                  const Review::Session* session = nullptr);
