#include "../../src/WindowsEncoding.h"
#include "../../src/ControlText.h"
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
    const std::wstring longTitle = std::wstring(1200, L'a') + L".cpp";
    std::wstring title;
    assert(readControlText(title, [&](wchar_t* buffer, int capacity) {
        return lstrcpynW(buffer, longTitle.c_str(), capacity);
    }) && title == longTitle);
    assert(!readControlText(title, [](wchar_t*, int) -> const wchar_t* { return nullptr; }));
    assert(title == longTitle);
    const fs::path path = fs::temp_directory_path() / (L"RevPad-write-" + std::to_wstring(GetCurrentProcessId()));
    const auto save = [&](std::string_view text, int encoding) {
        return WindowsFile::Replace(path.wstring(), [&](HANDLE handle) {
            return WindowsEncoding::Encode(handle, text, encoding, true, 16);
        });
    };
    assert(!save("original", CP_UTF8));
    std::string digest;
    assert(!WindowsFile::Replace(path.wstring(), [](HANDLE output) {
        return WindowsEncoding::Encode(output, "original", CP_UTF8, true, 16);
    }, nullptr, {}, &digest));
    assert(digest.size() == 64);
    const auto timestamp = fs::last_write_time(path);
    assert(!save("external", CP_UTF8));
    fs::last_write_time(path, timestamp);
    WIN32_FILE_ATTRIBUTE_DATA changed{};
    assert(GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &changed));
    const auto replacement = readBytes(path);
    std::string currentDigest;
    assert(!WindowsFile::readRevision(path.wstring(), currentDigest));
    assert(currentDigest != digest && !WindowsFile::checkRevision(path.wstring(), currentDigest));
    assert(WindowsFile::Replace(path.wstring(), [](HANDLE) -> DWORD { return ERROR_SUCCESS; },
                                &changed.ftLastWriteTime, digest) == ERROR_REVISION_MISMATCH);
    assert(readBytes(path) == replacement);
    assert(!save("original", CP_UTF8));
    const auto original = readBytes(path);
    assert(original == "\xef\xbb\xbforiginal");
    assert(WindowsFile::Replace(path.wstring(), [](HANDLE file) -> DWORD {
        assert(!WindowsFile::Write(file, "partial", 7));
        return ERROR_DISK_FULL;
    }) == ERROR_DISK_FULL);
    assert(readBytes(path) == original);
    assert(WindowsEncoding::CheckEncoding("caf\xc3\xa9", 1252, 16) == ERROR_SUCCESS);
    assert(WindowsEncoding::CheckEncoding("\xc5\x81", 1252, 16) == ERROR_NO_UNICODE_TRANSLATION);
    assert(WindowsEncoding::CheckEncoding("\xc5\x81", CP_UTF8, 16) == ERROR_SUCCESS);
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
    assert(!WindowsFile::Replace(path.wstring(), [](HANDLE file) {
        return WindowsEncoding::Encode(file, "\xf0\x9f\x8c\x99" "ab", 12000, false, 16);
    }));
    assert(readBytes(path) == std::string("\xff\xfe\0\0\x19\xf3\x01\0a\0\0\0b\0\0\0", 16));
    for (const int page : {65000, 54936, 932})
    {
        if (!IsValidCodePage(page)) continue;
        const std::string sample = std::string(15, 'a') + "\xe6\x97\xa5" + (page == 932 ? "" : "\xf0\x9f\x8c\x99");
        assert(WindowsEncoding::CheckEncoding(sample, page, 16) == ERROR_SUCCESS);
        assert(!save(sample, page));
        const auto bytes = readBytes(path);
        assert(!bytes.empty());
        assert(WindowsEncoding::Decode(page, bytes, true, decoded, carry) && !carry && decoded == sample);
        if (page == 65000) continue;
        for (size_t split = 15; split < bytes.size(); ++split)
        {
            std::string first, second;
            assert(WindowsEncoding::Decode(page, bytes.substr(0, split), false, first, carry));
            assert(WindowsEncoding::Decode(page, bytes.substr(split - carry), true, second, carry));
            assert(first + second == sample && !carry);
        }
    }
    fs::remove(path);
}
