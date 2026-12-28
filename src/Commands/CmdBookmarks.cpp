// Part of RevPad, derived from BowPad.
//
// Copyright (C) 2014-2016, 2020-2023, 2025 - Stefan Kueng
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
#include "stdafx.h"
#include "RevPad.h"
#include "AppUtils.h"
#include "CmdBookmarks.h"
#include "ScintillaWnd.h"
#include "StringUtils.h"

namespace
{
constexpr auto g_bmColor = RGB(255, 0, 0);

int bookmarkFileLimit()
{
    constexpr int defaultLimit = 30;
    auto limit = CIniSettings::Instance().GetInt64(L"bookmarks", L"maxfiles", defaultLimit);
    return limit >= 0 && limit <= INT_MAX ? static_cast<int>(limit) : defaultLimit;
}
}

CCmdBookmarks::CCmdBookmarks(void* obj)
    : ICommand(obj)
{
    auto& settings = CIniSettings::Instance();
    const auto maxFiles = bookmarkFileLimit();
    for (int fileIndex = 0; fileIndex < maxFiles; ++fileIndex)
    {
        const auto key = CStringUtils::Format(L"file%d", fileIndex);
        std::wstring data = settings.GetString(L"bookmarks", key.c_str(), L"");
        if (data.empty())
            break; // The writer terminates the list with an empty entry.
        std::vector<std::wstring> tokens;
        stringtok(tokens, data, true, L"*");
        if (tokens.size() < 2)
            continue;
        auto& [time, lines] = m_bookmarks[tokens.front()];
        for (size_t i = 1; i < tokens.size(); ++i)
        {
            int line;
            if (CAppUtils::TryParse(tokens[i].c_str(), line) && line >= 0)
                lines.push_back(line);
        }
        time = settings.GetInt64(L"bookmarks", (key + L"LastOpened").c_str(), 0);
    }
}

void CCmdBookmarks::OnDocumentClose(DocID id)
{
    const auto maxFiles = bookmarkFileLimit();
    if (!maxFiles)
        return;
    auto&       settings = CIniSettings::Instance();
    const auto& doc      = GetDocumentFromID(id);
    auto        docPath  = doc.m_path;
    if (doc.m_path.empty())
    {
        docPath = doc.m_tmpSavePath;
        if (docPath.empty())
            return;
    }

    CScintillaWnd scratch(g_hRes);
    if (!scratch.InitScratch(g_hRes)) return;
    scratch.Scintilla().SetDocPointer(doc.m_document);
    // look if the path is already in our list
    bool                bModified = (m_bookmarks.erase(docPath) > 0);

    // find all bookmarks
    std::vector<sptr_t> bookmarkLines;
    for (sptr_t line = -1;;)
    {
        line = scratch.Scintilla().MarkerNext(line + 1, (1 << MARK_BOOKMARK));
        if (line < 0)
            break;
        bookmarkLines.push_back(line);
    }

    if (!bookmarkLines.empty())
    {
        m_bookmarks[docPath] = std::make_tuple(std::time(nullptr), std::move(bookmarkLines));
        bModified               = true;
    }

    if (bModified)
    {
        // Save the bookmarks to the ini file
        int fileNum = 0;
        while (m_bookmarks.size() > static_cast<size_t>(maxFiles))
        {
            // find the oldest one and remove it
            auto lowest = std::ranges::min_element(m_bookmarks, [&](const auto& a, const auto& b) {
                return std::get<0>(a.second) < std::get<0>(b.second);
            });
            m_bookmarks.erase(lowest);
        }

        std::wstring bmValue;
        for (const auto& [path, tup] : m_bookmarks)
        {
            bmValue = path;
            assert(!bmValue.empty());
            for (const auto lineNr : std::get<1>(tup))
            {
                bmValue += L'*';
                bmValue += std::to_wstring(lineNr);
            }
            std::wstring sKey           = CStringUtils::Format(L"file%d", fileNum);
            std::wstring sKeyLastOpened = sKey + L"LastOpened";
            settings.SetString(L"bookmarks", sKey.c_str(), bmValue.c_str());
            settings.SetInt64(L"bookmarks", sKeyLastOpened.c_str(), std::get<0>(tup));
            ++fileNum;
        }
        std::wstring sKey = CStringUtils::Format(L"file%d", fileNum);
        settings.SetString(L"bookmarks", sKey.c_str(), L"");
    }
}

void CCmdBookmarks::OnDocumentOpen(DocID id)
{
    const CDocument& doc = GetDocumentFromID(id);
    auto             docPath = doc.m_path;
    if (doc.m_path.empty())
        return;

    auto it = m_bookmarks.find(docPath);
    if (it != m_bookmarks.end())
    {
        const auto& [time, lines] = it->second;
        for (const auto line : lines)
        {
            if (line < 0 || line >= Scintilla().LineCount())
                continue;
            Scintilla().MarkerAdd(line, MARK_BOOKMARK);
            DocScrollAddLineColor(DOCSCROLLTYPE_BOOKMARK, line, g_bmColor);
        }
        if (!lines.empty())
            DocScrollUpdate();
    }
}

// CCmdBookmarkToggle

bool CCmdBookmarkToggle::Execute()
{
    auto    line  = GetCurrentLineNumber();

    LRESULT state = Scintilla().MarkerGet(line);
    if ((state & (static_cast<long long>(1) << MARK_BOOKMARK)) != 0)
    {
        Scintilla().MarkerDelete(line, MARK_BOOKMARK);
        DocScrollRemoveLine(DOCSCROLLTYPE_BOOKMARK, line);
    }
    else
    {
        Scintilla().MarkerAdd(line, MARK_BOOKMARK);
        DocScrollAddLineColor(DOCSCROLLTYPE_BOOKMARK, line, g_bmColor);
    }
    DocScrollUpdate();
    InvalidateUICommand(cmdBookmarkNext, UI_INVALIDATIONS_STATE, nullptr);
    InvalidateUICommand(cmdBookmarkPrev, UI_INVALIDATIONS_STATE, nullptr);
    InvalidateUICommand(cmdBookmarkClearAll, UI_INVALIDATIONS_STATE, nullptr);

    return true;
}

// CCmdBookmarkClearAll

bool CCmdBookmarkClearAll::Execute()
{
    Scintilla().MarkerDeleteAll(MARK_BOOKMARK);
    DocScrollClear(DOCSCROLLTYPE_BOOKMARK);
    return true;
}

// CCmdBookmarkNext

bool CCmdBookmarkNext::Execute()
{
    auto line = GetCurrentLineNumber();
    line      = Scintilla().MarkerNext(line + 1, (1 << MARK_BOOKMARK));
    if (line >= 0)
        Scintilla().GotoLine(line);
    else
    {
        // retry from the start of the document
        line = Scintilla().MarkerNext(0, (1 << MARK_BOOKMARK));
        if (line >= 0)
            Scintilla().GotoLine(line);
    }
    return true;
}

void CCmdBookmarkNext::ScintillaNotify(SCNotification* pScn)
{
    if (pScn->nmhdr.code == SCN_MODIFIED)
        InvalidateUICommand(UI_INVALIDATIONS_STATE, nullptr);
    else if ((pScn->nmhdr.code == SCN_MARGINCLICK) && (pScn->margin == SC_MARGE_SYMBOL) && !pScn->modifiers)
        InvalidateUICommand(UI_INVALIDATIONS_STATE, nullptr);
}

HRESULT CCmdBookmarkNext::IUICommandHandlerUpdateProperty(
    REFPROPERTYKEY key, const PROPVARIANT* /*pPropVarCurrentValue*/, PROPVARIANT* pPropVarNewValue)
{
    if (UI_PKEY_Enabled == key)
    {
        auto nextPos = Scintilla().MarkerNext(0, (1 << MARK_BOOKMARK));
        return UIInitPropertyFromBoolean(UI_PKEY_Enabled, nextPos >= 0, pPropVarNewValue);
    }
    return E_NOTIMPL;
}

// CCmdBookmarkPrev

bool CCmdBookmarkPrev::Execute()
{
    auto line = GetCurrentLineNumber();
    line      = Scintilla().MarkerPrevious(line - 1, (1 << MARK_BOOKMARK));
    if (line >= 0)
        Scintilla().GotoLine(line);
    else
    {
        // retry from the start of the document
        line = Scintilla().MarkerPrevious(Scintilla().LineCount(), (1 << MARK_BOOKMARK));
        if (line >= 0)
            Scintilla().GotoLine(line);
    }
    return true;
}

void CCmdBookmarkPrev::ScintillaNotify(SCNotification* pScn)
{
    if (pScn->nmhdr.code == SCN_MODIFIED)
        InvalidateUICommand(UI_INVALIDATIONS_STATE, nullptr);
    else if ((pScn->nmhdr.code == SCN_MARGINCLICK) && (pScn->margin == SC_MARGE_SYMBOL) && !pScn->modifiers)
        InvalidateUICommand(UI_INVALIDATIONS_STATE, nullptr);
}

HRESULT CCmdBookmarkPrev::IUICommandHandlerUpdateProperty(REFPROPERTYKEY key, const PROPVARIANT* /*pPropVarCurrentValue*/, PROPVARIANT* pPropVarNewValue)
{
    if (UI_PKEY_Enabled == key)
    {
        auto nextPos = Scintilla().MarkerNext(0, (1 << MARK_BOOKMARK));
        return UIInitPropertyFromBoolean(UI_PKEY_Enabled, nextPos >= 0, pPropVarNewValue);
    }
    return E_NOTIMPL;
}
