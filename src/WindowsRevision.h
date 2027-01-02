#pragma once

#include <windows.h>
#include <bcrypt.h>
#include <array>
#include <string>
#include <string_view>

#pragma comment(lib, "bcrypt.lib")

namespace WindowsFile
{
// Hash the exact disk representation, including any BOM and original encoding.
class Revision
{
    BCRYPT_ALG_HANDLE algorithm{};
    BCRYPT_HASH_HANDLE hash{};

public:
    Revision()
    {
        if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0)
            BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0);
    }
    Revision(const Revision&) = delete;
    Revision& operator=(const Revision&) = delete;
    ~Revision()
    {
        if (hash) BCryptDestroyHash(hash);
        if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
    }

    bool append(const char* bytes, DWORD size)
    {
        return hash && (!size || BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(bytes)), size, 0) >= 0);
    }

    bool finish(std::string& result)
    {
        std::array<UCHAR, 32> bytes{};
        if (!hash || BCryptFinishHash(hash, bytes.data(), static_cast<ULONG>(bytes.size()), 0) < 0) return false;
        constexpr char hex[] = "0123456789abcdef";
        result.resize(bytes.size() * 2);
        size_t index = 0;
        for (auto value : bytes)
        {
            result[index++] = hex[value >> 4];
            result[index++] = hex[value & 15];
        }
        return true;
    }
};

inline DWORD digest(HANDLE file, std::string& result)
{
    Revision revision;
    std::array<char, 32768> buffer;
    for (;;)
    {
        DWORD count = 0;
        if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr))
            return GetLastError();
        if (!count) break;
        if (!revision.append(buffer.data(), count)) return ERROR_INVALID_DATA;
    }
    try { return revision.finish(result) ? ERROR_SUCCESS : ERROR_INVALID_DATA; }
    catch (...) { return ERROR_NOT_ENOUGH_MEMORY; }
}

inline DWORD readRevision(const std::wstring& path, std::string& actual)
{
    HANDLE input = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                               OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (input == INVALID_HANDLE_VALUE) return GetLastError();
    const auto error = digest(input, actual);
    if (!CloseHandle(input) && !error) return GetLastError();
    return error;
}

inline DWORD checkRevision(const std::wstring& path, std::string_view expected)
{
    if (expected.empty()) return ERROR_SUCCESS;
    std::string actual;
    if (auto error = readRevision(path, actual)) return error;
    return actual == expected ? ERROR_SUCCESS : ERROR_REVISION_MISMATCH;
}
}
