// Part of RevPad. Distributed under GPL-2.0-or-later.
#pragma once

#include <windows.h>
#include <objbase.h>
#include "WindowsRevision.h"
#include <string>
#include <string_view>

namespace WindowsFile
{
inline DWORD Write(HANDLE file, const void* data, DWORD size)
{
    DWORD written = 0;
    if (!WriteFile(file, data, size, &written, nullptr))
        return GetLastError();
    return written == size ? ERROR_SUCCESS : ERROR_WRITE_FAULT;
}

// Keep the staging file on the same volume. Never truncate the destination,
// including when the privileged helper is the process doing the replacement.
template<class Encode>
DWORD Replace(const std::wstring& path, Encode encode, const FILETIME* expected = nullptr,
              std::string_view baseline = {}, std::string* writtenDigest = nullptr)
{
    WIN32_FILE_ATTRIBUTE_DATA original{};
    const bool exists = GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &original) != FALSE;
    if (!exists && GetLastError() != ERROR_FILE_NOT_FOUND)
        return GetLastError();
    if (expected)
    {
        // A zero stamp records a missing destination. An unrelated file that
        // appeared during elevation or after confirmation must survive.
        const bool expectedExisting = expected->dwLowDateTime || expected->dwHighDateTime;
        if (exists != expectedExisting || (exists && CompareFileTime(expected, &original.ftLastWriteTime)))
            return ERROR_REVISION_MISMATCH;
    }
    if (original.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
        return ERROR_NOT_SUPPORTED;

    GUID guid{};
    wchar_t id[40]{};
    if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid, id, _countof(id)))
        return ERROR_CANNOT_MAKE;
    const auto temp = path.substr(0, path.find_last_of(L"\\/") + 1) + id + L".tmp";
    HANDLE handle = CreateFileW(temp.c_str(), GENERIC_WRITE | GENERIC_READ, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return GetLastError();
    DWORD error;
    try
    {
        error = encode(handle);
    }
    catch (...)
    {
        error = ERROR_NOT_ENOUGH_MEMORY;
    }
    if (!error && !FlushFileBuffers(handle))
        error = GetLastError();
    std::string stagedDigest;
    if (!error && writtenDigest)
    {
        if (!SetFilePointerEx(handle, {}, nullptr, FILE_BEGIN)) error = GetLastError();
        else error = digest(handle, stagedDigest);
    }
    if (!CloseHandle(handle) && !error)
        error = GetLastError();

    if (!error && exists) error = checkRevision(path, baseline);
    if (!error && exists)
    {
        WIN32_FILE_ATTRIBUTE_DATA current{};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &current))
            error = GetLastError();
        else if (CompareFileTime(&current.ftLastWriteTime, &original.ftLastWriteTime) ||
                 current.nFileSizeHigh != original.nFileSizeHigh || current.nFileSizeLow != original.nFileSizeLow ||
                 current.dwFileAttributes != original.dwFileAttributes)
            error = ERROR_REVISION_MISMATCH;
        else if (!ReplaceFileW(path.c_str(), temp.c_str(), nullptr, 0, nullptr, nullptr))
            error = GetLastError();
    }
    else if (!error && !MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH))
        error = GetLastError();
    if (error)
        DeleteFileW(temp.c_str());
    else if (writtenDigest)
        writtenDigest->swap(stagedDigest);
    return error;
}

inline DWORD Install(const wchar_t* source, const wchar_t* destination, const FILETIME* expected, std::string_view baseline = {})
{
    HANDLE input = CreateFileW(source, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (input == INVALID_HANDLE_VALUE)
        return GetLastError();
    const auto result = Replace(destination, [input](HANDLE output) -> DWORD {
        BYTE bytes[16384];
        for (;;)
        {
            DWORD count = 0;
            if (!ReadFile(input, bytes, sizeof(bytes), &count, nullptr))
                return GetLastError();
            if (!count)
                return ERROR_SUCCESS;
            if (const auto error = Write(output, bytes, count))
                return error;
        }
    }, expected, baseline);
    CloseHandle(input);
    return result;
}
}
