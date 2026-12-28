// Part of RevPad. Distributed under GPL-2.0-or-later.
#pragma once

#include "WindowsFile.h"
#include <algorithm>
#include <cstring>
#include <cstdlib>
#include <new>

namespace WindowsEncoding
{
inline bool RequiresBom(int page)
{
    // RevPad needs a signature to recognize UTF-32 on reopen.
    return page == 12000 || page == 12001;
}

inline std::string_view Bom(int page)
{
    switch (page)
    {
        case CP_UTF8: return "\xef\xbb\xbf";
        case 1200: return "\xff\xfe";
        case 1201: return "\xfe\xff";
        case 12000: return {"\xff\xfe\0\0", 4};
        case 12001: return {"\0\0\xfe\xff", 4};
        default: return {};
    }
}

// Decode one block. Leave any incomplete character for the next block.
// An incomplete sequence at EOF is a failed load, never a successful prefix.
inline bool Decode(int page, std::string_view bytes, bool last, std::string& text, size_t& carry)
{
    carry = 0;
    text.clear();
    if (bytes.empty()) return true;
    if (page == CP_UTF8 || page == -1)
    {
        text.assign(bytes);
        return true;
    }

    std::wstring wide;
    if (page == 1200 || page == 1201)
    {
        carry = bytes.size() % 2;
        wide.resize(bytes.size() / 2);
        memcpy(wide.data(), bytes.data(), wide.size() * 2);
        if (page == 1201)
            for (auto& ch : wide) ch = _byteswap_ushort(ch);
        if (!wide.empty() && IS_HIGH_SURROGATE(wide.back()))
        {
            wide.pop_back();
            carry += 2;
        }
    }
    else if (page == 12000 || page == 12001)
    {
        carry = bytes.size() % 4;
        for (size_t i = 0; i + 4 <= bytes.size(); i += 4)
        {
            DWORD ch;
            memcpy(&ch, bytes.data() + i, sizeof(ch));
            if (page == 12001) ch = _byteswap_ulong(ch);
            if (ch > 0x10ffff || (ch >= 0xd800 && ch <= 0xdfff)) return false;
            if (ch >= 0x10000)
            {
                ch -= 0x10000;
                wide.push_back(static_cast<wchar_t>(0xd800 + (ch >> 10)));
                ch = 0xdc00 + (ch & 0x3ff);
            }
            wide.push_back(static_cast<wchar_t>(ch));
        }
    }
    else
    {
        // ISO-2022 resets at a line break. Avoid breaking a shifted line in two.
        if (!last && page >= 50220 && page <= 50229)
        {
            const auto newline = bytes.rfind('\n');
            if (newline != bytes.npos && newline >= bytes.size() / 2)
                carry = bytes.size() - newline - 1;
        }
        wide.resize(bytes.size());
        for (;;)
        {
            const int length = static_cast<int>(bytes.size() - carry);
            if (!length) break;
            int units = MultiByteToWideChar(page, MB_ERR_INVALID_CHARS, bytes.data(), length, wide.data(), length);
            if (!units && GetLastError() == ERROR_INVALID_FLAGS)
                units = MultiByteToWideChar(page, 0, bytes.data(), length, wide.data(), length);
            if (units)
            {
                wide.resize(units);
                break;
            }
            if (last || carry >= 3 || GetLastError() != ERROR_NO_UNICODE_TRANSLATION) return false;
            ++carry;
        }
        if (carry == bytes.size()) return true;
    }
    if (last && carry) return false;
    if (wide.empty()) return true;
    text.resize(wide.size() * 3);
    const int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), static_cast<int>(wide.size()),
                                         text.data(), static_cast<int>(text.size()), nullptr, nullptr);
    text.resize(count);
    return count != 0;
}

template<class Sink>
DWORD EncodeTo(std::string_view text, int page, bool bom, size_t blockSize, Sink write)
{
    if (page == -1) page = CP_UTF8;
    if (page == CP_ACP) page = static_cast<int>(GetACP());
    if (const auto mark = Bom(page); (bom || RequiresBom(page)) && !mark.empty())
    {
        if (const auto error = write(mark.data(), static_cast<DWORD>(mark.size())))
            return error;
    }
    std::wstring wide;
    std::string bytes;
    while (!text.empty())
    {
        size_t length = (std::min)(text.size(), blockSize);
        if (page != CP_UTF8 && length < text.size())
            while (length && (text[length] & 0xc0) == 0x80) --length;
        if (!length) return ERROR_NO_UNICODE_TRANSLATION;
        const auto chunk = text.substr(0, length);
        text.remove_prefix(length);
        if (page == CP_UTF8)
        {
            if (const auto error = write(chunk.data(), static_cast<DWORD>(length)))
                return error;
            continue;
        }
        wide.resize(length);
        const int units = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, chunk.data(), static_cast<int>(length),
                                              wide.data(), static_cast<int>(length));
        if (!units) return GetLastError();
        wide.resize(units);
        if (page == 1200 || page == 1201)
        {
            if (page == 1201)
                for (auto& ch : wide) ch = _byteswap_ushort(ch);
            bytes.assign(reinterpret_cast<const char*>(wide.data()), wide.size() * 2);
        }
        else if (page == 12000 || page == 12001)
        {
            bytes.clear();
            for (size_t i = 0; i < wide.size(); ++i)
            {
                DWORD ch = wide[i];
                if (IS_HIGH_SURROGATE(ch))
                    ch = 0x10000 + ((ch & 0x3ff) << 10) + (wide[++i] & 0x3ff);
                if (page == 12001) ch = _byteswap_ulong(ch);
                bytes.append(reinterpret_cast<const char*>(&ch), sizeof(ch));
            }
        }
        else
        {
            // Stateful code pages can require escape sequences even for a single unit.
            bytes.resize(wide.size() * 8 + 16);
            const int size = WideCharToMultiByte(page, 0, wide.data(), units, bytes.data(),
                                                 static_cast<int>(bytes.size()), nullptr, nullptr);
            if (!size) return GetLastError();
            bytes.resize(size);
            // Reject both substitution and best-fit mappings, including code
            // pages which don't support WC_NO_BEST_FIT_CHARS.
            std::string check;
            size_t carry;
            if (!Decode(page, bytes, true, check, carry) || check != chunk)
                return ERROR_NO_UNICODE_TRANSLATION;
        }
        if (const auto error = write(bytes.data(), static_cast<DWORD>(bytes.size())))
            return error;
    }
    return ERROR_SUCCESS;
}

inline DWORD Encode(HANDLE file, std::string_view text, int page, bool bom, size_t blockSize)
{
    return EncodeTo(text, page, bom, blockSize, [file](const char* data, DWORD size) {
        return WindowsFile::Write(file, data, size);
    });
}

// Check a legacy conversion before any trim/newline edits or disk writes.
inline DWORD CheckEncoding(std::string_view text, int page, size_t blockSize)
{
    if (page == -1 || page == CP_UTF8 || page == 1200 || page == 1201 || page == 12000 || page == 12001)
        return ERROR_SUCCESS;
    try
    {
        return EncodeTo(text, page, false, blockSize, [](const char*, DWORD) -> DWORD { return ERROR_SUCCESS; });
    }
    catch (const std::bad_alloc&)
    {
        return ERROR_NOT_ENOUGH_MEMORY;
    }
}
}
