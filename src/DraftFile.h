#pragma once
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

struct DraftOrigin
{
    std::wstring path;
    FILETIME writeTime{};
    std::string digest;
    int encoding = -1;
    int encodingSaving = -1;
    int eol = 0;
    bool bom = false;
    bool bomSaving = false;
    bool detached = false;
};

// A window holds the lock for the lifetime of the recovered tab.
class DraftFile
{
public:
    static std::filesystem::path Directory();
    static std::unique_ptr<DraftFile> Create(bool named);
    static std::unique_ptr<DraftFile> Claim(const std::filesystem::path& path);
    ~DraftFile();
    DraftFile(const DraftFile&) = delete;
    DraftFile& operator=(const DraftFile&) = delete;
    bool Write(std::string_view bytes, const DraftOrigin& origin) const;
    bool Read(std::string& bytes, DraftOrigin& origin) const;
    std::wstring detachedPath;
    bool Remove() const;

private:
    DraftFile(std::filesystem::path path, HANDLE lock);
    std::filesystem::path m_path;
    HANDLE m_lock;
};
