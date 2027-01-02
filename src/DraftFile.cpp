#include "stdafx.h"
#include "DraftFile.h"
#include "AppUtils.h"
#include "SysInfo.h"
#include <fstream>
#include <array>
#include <cstdint>

namespace fs = std::filesystem;

fs::path DraftFile::Directory()
{
    auto root = fs::path(CAppUtils::GetDataPath()) / L"drafts";
    if (SysInfo::Instance().IsUACEnabled() && SysInfo::Instance().IsElevated())
        root /= L"elevated";
    return root;
}

DraftFile::DraftFile(fs::path path, HANDLE lock)
    : m_path(std::move(path)), m_lock(lock)
{
}

DraftFile::~DraftFile()
{
    CloseHandle(m_lock);
}

std::unique_ptr<DraftFile> DraftFile::Claim(const fs::path& path)
{
    // Only claim snapshots created by RevPad, even if other text files are stored here.
    const auto name = path.stem().wstring();
    GUID guid{};
    if (name.size() != 38 || name.front() != L'{' || name.back() != L'}' ||
        FAILED(CLSIDFromString(name.c_str(), &guid)))
        return {};
    auto attributes = GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        return {};
    auto lock = CreateFileW((path.wstring() + L".lock").c_str(), GENERIC_WRITE | DELETE, 0, nullptr,
                            OPEN_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (lock == INVALID_HANDLE_VALUE)
        return {};
    return std::unique_ptr<DraftFile>(new DraftFile(path, lock));
}

std::unique_ptr<DraftFile> DraftFile::Create(bool named)
{
    const auto dir = Directory();
    std::error_code ec;
    fs::create_directories(dir, ec);
    GUID guid{};
    wchar_t id[40]{};
    if (ec || FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid, id, _countof(id)))
        return {};
    return Claim(dir / (std::wstring(id) + (named ? L".named" : L".txt")));
}

bool DraftFile::Write(std::string_view bytes, const DraftOrigin& origin) const
{
    const auto temp = m_path.wstring() + L".tmp";
    // A previous interrupted write may have left its staging file behind.
    DeleteFileW(temp.c_str());
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    auto write = [&](const char* data, size_t size) {
        while (size)
        {
            DWORD written = 0;
            const auto count = static_cast<DWORD>((std::min)(size, size_t{1024 * 1024}));
            if (!WriteFile(file, data, count, &written, nullptr) || !written)
                return false;
            data += written;
            size -= written;
        }
        return true;
    };
    bool ok = true;
    if (m_path.extension() == L".named")
    {
        // Fixed-width Windows fields, followed by the UTF-16 path and exact editor bytes.
        const std::array<uint32_t, 8> header = {2, static_cast<uint32_t>(origin.path.size()),
            origin.writeTime.dwLowDateTime, origin.writeTime.dwHighDateTime,
            static_cast<uint32_t>(origin.encoding), static_cast<uint32_t>(origin.encodingSaving),
            static_cast<uint32_t>(origin.eol), (origin.bom ? 1u : 0u) | (origin.bomSaving ? 2u : 0u) | (origin.detached ? 4u : 0u)};
        const auto digestLength = static_cast<uint32_t>(origin.digest.size());
        ok = !origin.path.empty() && origin.path.size() <= 32767 &&
             (origin.digest.empty() || origin.digest.size() == 64) && write(reinterpret_cast<const char*>(header.data()), sizeof(header)) &&
             write(reinterpret_cast<const char*>(origin.path.data()), origin.path.size() * sizeof(wchar_t)) &&
             write(reinterpret_cast<const char*>(&digestLength), sizeof(digestLength)) &&
             write(origin.digest.data(), digestLength);
    }
    const bool flushed = ok && write(bytes.data(), bytes.size()) && FlushFileBuffers(file);
    const bool closed = CloseHandle(file) != FALSE;
    if (flushed && closed && MoveFileExW(temp.c_str(), m_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(temp.c_str());
    return false;
}

bool DraftFile::Read(std::string& bytes, DraftOrigin& origin) const
{
    std::ifstream input(m_path, std::ios::binary | std::ios::ate);
    const auto size = input.tellg();
    if (size <= 0 || !input.seekg(0))
        return false;
    if (m_path.extension() == L".named")
    {
        std::array<uint32_t, 8> header{};
        if (!input.read(reinterpret_cast<char*>(header.data()), sizeof(header)) || (header[0] != 1 && header[0] != 2) ||
            !header[1] || header[1] > 32767 || header[6] > 3 || header[7] > 7)
            return false;
        origin.path.resize(header[1]);
        if (!input.read(reinterpret_cast<char*>(origin.path.data()), header[1] * sizeof(wchar_t)) ||
            origin.path.find(L'\0') != std::wstring::npos || !fs::path(origin.path).is_absolute())
            return false;
        origin.digest.clear();
        if (header[0] == 2)
        {
            uint32_t length = 0;
            if (!input.read(reinterpret_cast<char*>(&length), sizeof(length)) || (length != 0 && length != 64))
                return false;
            origin.digest.resize(length);
            if (!input.read(origin.digest.data(), length) ||
                origin.digest.find_first_not_of("0123456789abcdef") != std::string::npos) return false;
        }
        origin.writeTime = {header[2], header[3]};
        origin.encoding = static_cast<int>(header[4]);
        origin.encodingSaving = static_cast<int>(header[5]);
        origin.eol = static_cast<int>(header[6]);
        origin.bom = (header[7] & 1) != 0;
        origin.bomSaving = (header[7] & 2) != 0;
        origin.detached = (header[7] & 4) != 0;
    }
    const auto remaining = size - input.tellg();
    if (remaining < 0 || static_cast<unsigned long long>(remaining) > bytes.max_size())
        return false;
    bytes.resize(static_cast<size_t>(remaining));
    return static_cast<bool>(input.read(bytes.data(), remaining));
}

bool DraftFile::Remove() const
{
    return DeleteFileW(m_path.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
}
