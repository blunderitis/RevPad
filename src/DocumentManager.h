// Part of RevPad, derived from BowPad.
//
// Copyright (C) 2013-2014, 2016-2017, 2020-2021, 2024 - Stefan Kueng
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// See <http://www.gnu.org/licenses/> for a copy of the full license text
//
#pragma once
#include "ScintillaWnd.h"

#include "Document.h"
#include <map>
#include <memory>
#include <string_view>

enum class DocModifiedState
{
    Unmodified,
    Modified,
    Removed,
    Unknown
};

class DocID
{
public:
    explicit DocID(int i)
        : id(i)
    {
    }
    DocID()
        : id(-1)
    {
    }
    bool IsValid() const { return id >= 0; }
    int  GetValue() const { return id; }

    bool operator==(const DocID& other) const
    {
        return (this->id == other.id);
    }
    bool operator!=(const DocID& other) const
    {
        return (this->id != other.id);
    }
    bool operator<(const DocID& rhs) const
    {
        return id < rhs.id;
    }

private:
    int id;
    friend struct std::hash<DocID>;
};

namespace std
{
template <>
struct hash<DocID>
{
    std::size_t operator()(const DocID& cmp) const noexcept
    {
        using std::hash;
        using std::size_t;

        return hash<int>()(cmp.id); // int hash has also been implemented
    }
};
} // namespace std

constexpr int ReadBlockSize  = 128 * 1024; // 128 kB
constexpr int WriteBlockSize = 128 * 1024; // 128 kB

// The settings store is not locked. Read these on the UI thread before loading files on another one.
struct LoadSettings
{
    bool preferUtf8;
    bool detectEncoding;
    bool ignoreUnreliable;
    bool changeHistory;

    static LoadSettings Read();
};

class CDocumentManager
{
public:
    CDocumentManager();
    ~CDocumentManager();

    void              AddDocumentAtEnd(const CDocument& doc, DocID id);
    void              RemoveDocument(DocID id);
    void              RegisterWaiter(DocID id, const std::wstring& name);
    bool              HasWaiter(DocID id) const { return m_waiters.contains(id); }
    int               GetCount() const { return static_cast<int>(m_documents.size()); }
    DocID             GetIdForPath(const std::wstring& path) const;
    bool              HasDocumentID(DocID id) const;
    const CDocument&  GetDocumentFromID(DocID id) const;
    CDocument&        GetModDocumentFromID(DocID id);

    CDocument         LoadFile(HWND hWnd, const std::wstring& path, int encoding, bool createIfMissing,
                               const LoadSettings& settings = LoadSettings::Read());
    bool              SaveContents(HWND hWnd, CDocument& doc, std::string_view contents) const;
    bool              SaveFile(HWND hWnd, CDocument& doc, const std::wstring& path) const;
    static bool       UpdateFileTime(CDocument& doc, bool bIncludeReadonly);
    DocModifiedState  HasFileChanged(DocID id) const;
    std::vector<char> ReadNewData(CDocument& doc);

private:
    DWORD WriteDocument(const std::wstring& path, const CDocument& doc, const FILETIME* expected,
                        std::string_view contents, std::string* writtenDigest = nullptr) const;

private:
    // A /wait request belongs to an open tab, not a copy of its contents.
    struct ReleaseWaiter
    {
        void operator()(HANDLE mutex) const noexcept
        {
            ReleaseMutex(mutex);
            CloseHandle(mutex);
        }
    };
    using Waiter = std::unique_ptr<void, ReleaseWaiter>;
    std::multimap<DocID, Waiter> m_waiters;
    std::map<DocID, CDocument> m_documents;
    CScintillaWnd              m_scratchScintilla;

    char                       m_data[ReadBlockSize + 8];
};
