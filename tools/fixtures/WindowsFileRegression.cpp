#include "../../src/WindowsEncoding.h"
#include <cassert>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
static std::string readBytes(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), {});
}

int wmain()
{
    const fs::path path = fs::temp_directory_path() / (L"RevPad-write-" + std::to_wstring(GetCurrentProcessId()));
    const auto save = [&](std::string_view text, int encoding) {
        return WindowsFile::Replace(path.wstring(), [&](HANDLE handle) {
            return WindowsEncoding::Encode(handle, text, encoding, true, 16);
        });
    };
    assert(!save("original", CP_UTF8));
    const auto original = readBytes(path);
    assert(original == "\xef\xbb\xbforiginal");
    assert(WindowsFile::Replace(path.wstring(), [](HANDLE file) -> DWORD {
        assert(!WindowsFile::Write(file, "partial", 7));
        return ERROR_DISK_FULL;
    }) == ERROR_DISK_FULL);
    assert(readBytes(path) == original);
    assert(save("0123456789abcdef\xc5\x81", 1252) != 0);
    assert(readBytes(path) == original);
    assert(save("data", 999999) != 0);
    assert(readBytes(path) == original);
    FILETIME stale{1, 0};
    assert(WindowsFile::Replace(path.wstring(), [](HANDLE) -> DWORD { return 0; }, &stale) == ERROR_REVISION_MISMATCH);
    assert(readBytes(path) == original);
    const fs::path copy = path.wstring() + L".copy";
    const FILETIME missing{};
    assert(!WindowsFile::Install(path.c_str(), copy.c_str(), &missing));
    assert(readBytes(copy) == original);
    assert(!save("replacement", CP_UTF8));
    assert(WindowsFile::Install(path.c_str(), copy.c_str(), &missing) == ERROR_REVISION_MISMATCH);
    assert(WindowsFile::Install(path.c_str(), copy.c_str(), &stale) == ERROR_REVISION_MISMATCH);
    assert(readBytes(copy) == original);
    WIN32_FILE_ATTRIBUTE_DATA disk{};
    assert(GetFileAttributesExW(copy.c_str(), GetFileExInfoStandard, &disk));
    assert(!WindowsFile::Install(path.c_str(), copy.c_str(), &disk.ftLastWriteTime));
    assert(readBytes(copy) == readBytes(path));
    fs::remove(copy);
    const std::string text = std::string(15, 'a') + "\xf0\x9f\x98\x80" + "end";
    for (const int page : {1200, 1201, 12000, 12001})
    {
        assert(!save(text, page));
        auto bytes = readBytes(path);
        assert(bytes.starts_with(WindowsEncoding::Bom(page)));
        bytes.erase(0, WindowsEncoding::Bom(page).size());
        std::string first, second;
        size_t carry = 0;
        const size_t split = page < 12000 ? 32 : 62;
        assert(WindowsEncoding::Decode(page, bytes.substr(0, split), false, first, carry));
        assert(carry == 2);
        assert(WindowsEncoding::Decode(page, bytes.substr(split - carry), true, second, carry));
        assert(first + second == text && !carry);
    }
    std::string decoded;
    size_t carry = 0;
    assert(!WindowsEncoding::Decode(932, "\x82", true, decoded, carry));
    assert(!WindowsEncoding::Decode(1200, "\x01", true, decoded, carry));
    fs::remove(path);
}
