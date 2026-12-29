// Part of RevPad, derived from BowPad.
//
// Copyright (C) 2013-2025 - Stefan Kueng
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
#include "CmdFindReplace.h"
#include "../ReplaceAll.h"
#include "../RegexPattern.h"
#include "../FunctionSignature.h"
#include <sstream>
#include "RevPad.h"
#include "ScintillaWnd.h"
#include "UnicodeUtils.h"
#include "StringUtils.h"
#include "PathUtils.h"
#include "DocumentManager.h"
#include "DirFileEnum.h"
#include "BrowseFolder.h"
#include "LexStyles.h"
#include "OnOutOfScope.h"
#include "ResString.h"
#include "Theme.h"

#include <regex>
#include <thread>
#include <array>
#include <algorithm>
#include <utility>
#include <memory>
#include <strsafe.h>
#include <vssym32.h>

#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")

#include "SearchOptions.h"

bool CFindReplaceDlg::IsMatchingFile(const std::wstring& path, const std::vector<std::wstring>& filesToFind)
{
    bool matched = false;
    if (filesToFind.size() > 0)
    {
        auto targetName = CPathUtils::GetFileName(path);
        auto whereAt    = std::ranges::find_if(filesToFind,
                                               [&](const std::wstring& fileToFind) {
                                                bool match = !!PathMatchSpec(targetName.c_str(), fileToFind.c_str());
                                                return match;
                                            });
        matched         = (whereAt != filesToFind.end());
    }
    return matched;
}

bool CFindReplaceDlg::IsExcludedFile(const std::wstring& path) const
{
    auto ext = CPathUtils::GetFileExtension(path);
    for (const auto& e : m_excludedExtensions)
    {
        if (_wcsicmp(ext.c_str(), e.c_str()) == 0)
            return true;
    }
    return false;
}

bool CFindReplaceDlg::IsExcludedFolder(const std::wstring& path) const
{
    auto targetName = CPathUtils::GetFileName(path);
    for (const auto& e : m_excludedFolders)
    {
        if (_wcsicmp(targetName.c_str(), e.c_str()) == 0)
            return true;
    }
    return false;
}

void CFindReplaceDlg::SearchThread(int id, const std::wstring& searchPath, const std::string& searchFor,
                                   Scintilla::FindOption flags, unsigned int exSearchFlags,
                                   const std::vector<std::wstring>& filesToFind, const LoadSettings& loadSettings)
{
    const auto initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    OnOutOfScope(if (SUCCEEDED(initialized)) CoUninitialize(););
    // NOTE: all parameter validation should be done before getting here.
    auto timeOfLastProgressUpdate = std::chrono::steady_clock::now();
    assert(id == IDC_FINDFILES || id == IDC_FINDALLINDIR);

    bool searchSubFolders = (exSearchFlags & SF_SEARCHSUBFOLDERS) != 0;

    m_pendingSearchResults.clear();
    m_pendingFoundPaths.clear();

    // We need a Scintilla object created on the same thread as it will be used,
    // that's why we can't use the m_searchWnd object.
    auto searchWnd = std::make_unique<CScintillaWnd>(g_hRes);
    if (!searchWnd->InitScratch(g_hRes))
        throw std::runtime_error("Cannot initialize the search editor.");

    CDirFileEnum enumerator(searchPath);
    bool         bIsDir = false;
    std::wstring path;
    auto         manager              = std::make_unique<CDocumentManager>();
    bool         searchSubFoldersFlag = searchSubFolders;

    // Note that on some versions of Windows, e.g. Window 7, paths like "*.cpp" will
    // actually match "*.cpp*" which is strange but it's seems a quirk of the OS not CDirFileEnum.
    while (!m_bStop && enumerator.NextFile(path, &bIsDir, searchSubFoldersFlag))
    {
        if (bIsDir)
        {
            searchSubFoldersFlag = IsExcludedFolder(path) ? false : searchSubFolders;
            continue;
        }
        searchSubFoldersFlag = searchSubFolders;

        // We must continue to the top of the loop and onto the next file
        // if we don't want the current file.

        bool match           = false;
        if (filesToFind.size() == 0) // If we using implicit matching....
        {
            if (!IsExcludedFile(path))
                match = true; // If we implicitly don't want this, reject it.
        }
        else // Using explicit matching.
        {
            match = IsMatchingFile(path, filesToFind);
        }
        if (!match)
            continue; // Not a match.

        // If we reach here, the file is of interest to the user.
        if (id == IDC_FINDFILES)
        {
            // If finding OF files, only the name is of interest so our job is done.
            CSearchResult result;
            result.pathIndex = m_pendingFoundPaths.size();
            m_pendingFoundPaths.push_back(path);
            m_pendingSearchResults.push_back(std::move(result));
            NewData(timeOfLastProgressUpdate, false);
            if (++m_foundSize >= m_maxSearchResults)
                break;

            continue;
        }
        // Else if finding IN files... search for matches in the file of interest.
        assert(id == IDC_FINDALLINDIR);

        // TODO! Ideally we need a means to check for cancellation during load so that
        // BowPad doesn't appear hung while loading large files.
        CDocument doc = manager->LoadFile(nullptr, path, -1, false, loadSettings);
        // Don't crash if the document cannot be loaded. .e.g. if it is locked.
        if (doc.m_document != static_cast<Document>(nullptr))
        {
            DocID did(1);
            manager->AddDocumentAtEnd(doc, did);
            OnOutOfScope(manager->RemoveDocument(did););
            if (!m_bStop)
            {
                size_t resultSizeBefore = m_pendingSearchResults.size();
                SearchDocument(*searchWnd.get(), DocID(), doc, searchFor, flags, exSearchFlags,
                               m_pendingSearchResults, m_pendingFoundPaths);
                if (m_pendingSearchResults.size() - resultSizeBefore != 0)
                    m_pendingFoundPaths.push_back(std::move(path));
                NewData(timeOfLastProgressUpdate, false);
                if (m_foundSize >= m_maxSearchResults)
                    break;
            }
        }
    }
}

void CFindReplaceDlg::SearchDocument(
    CScintillaWnd& searchWnd, DocID docID, const CDocument& doc,
    const std::string& searchFor, Scintilla::FindOption searchFlags, unsigned int exSearchFlags,
    SearchResults& searchResults, SearchPaths& foundPaths)
{
    if (!doc.m_document || !searchWnd.Scintilla().IsValid())
        return;
    bool searchForFunctions = (exSearchFlags & SF_SEARCHFORFUNCTIONS) != 0;

    auto wSearchFor         = CUnicodeUtils::StdGetUnicode(searchFor);
    if (searchForFunctions)
        searchFlags |= Scintilla::FindOption::RegExp | Scintilla::FindOption::Cxx11RegEx;
    bool wholeWord = (searchFlags & Scintilla::FindOption::WholeWord) != Scintilla::FindOption::None;
    if (searchForFunctions && !wholeWord)
        wSearchFor = L"*" + wSearchFor + L"*";

    searchWnd.Scintilla().SetStatus(Scintilla::Status::Ok); // reset error status
    searchWnd.Scintilla().ClearAll();
    searchWnd.Scintilla().SetDocPointer(doc.m_document);
    bool previousReadOnlyFlag = searchWnd.Scintilla().ReadOnly();
    if (!previousReadOnlyFlag)
        searchWnd.Scintilla().SetReadOnly(true);

    OnOutOfScope(
        if (!previousReadOnlyFlag)
            searchWnd.Scintilla()
                .SetReadOnly(false);
        searchWnd.Scintilla().SetDocPointer(nullptr););

    Scintilla::TextToFindFull ttf{{0, searchWnd.Scintilla().Length()}, searchFor.c_str(), {}};
    std::string funcRegex;
    std::vector<std::string> trimTokens;
    if (searchForFunctions)
    {
        std::lock_guard lock(CLexStyles::access);
        auto lang = doc.GetLanguage();
        if (!docID.IsValid() || lang.empty())
            lang = CLexStyles::Instance().GetLanguageForDocument(doc, searchWnd);
        if (lang.empty())
            return;
        funcRegex = CLexStyles::Instance().GetFunctionRegexForLang(lang);
        if (funcRegex.empty())
            return;
        ttf.lpstrText = funcRegex.c_str();
        trimTokens = CLexStyles::Instance().GetFunctionRegexTrimForLang(lang);
    }

    sptr_t       findRet = -1;
    do
    {
        findRet = searchWnd.Scintilla().FindTextFull(searchFlags, &ttf);
        if (findRet >= 0)
        {
            CSearchResult result;
            // Don't use the document id as a reference to this file unless we have to,
            // use the path. The document might close, or be saved to another path,
            // but by not using the document id, the result can just stick consistently
            // to wherever it originally referred to.
            if (docID.IsValid())
                result.docID = docID;
            result.posBegin = ttf.chrgText.cpMin;
            result.posEnd   = ttf.chrgText.cpMax;
            char c          = static_cast<char>(searchWnd.Scintilla().CharAt(result.posBegin));
            while (result.posBegin < result.posEnd && (c == '\n' || c == '\r'))
            {
                ++result.posBegin;
                c = static_cast<char>(searchWnd.Scintilla().CharAt(result.posBegin));
            }
            result.line  = searchWnd.Scintilla().LineFromPosition(result.posBegin);
            auto linePos = searchWnd.Scintilla().PositionFromLine(result.line);
            bool matched = true;
            if (searchForFunctions)
            {
                auto signature = searchWnd.Scintilla().StringOfRange({result.posBegin, result.posEnd});
                FunctionSignature::Normalize(signature, trimTokens);
                result.lineText = CUnicodeUtils::StdGetUnicode(signature);
                if (!searchFor.empty())
                {
                    std::string name, label;
                    matched = FunctionSignature::ParseSignature(signature, name, label) &&
                              wcswildicmp(wSearchFor.c_str(), CUnicodeUtils::StdGetUnicode(name).c_str()) != 0;
                }
            }
            else
            {
                // Scintilla positions are bytes. The preview and its highlights use UTF-16
                // code units, and a multiline match ends at the edge of this preview.
                auto& editor = searchWnd.Scintilla();
                const auto lineEnd = editor.LineEndPosition(result.line);
                const auto start = std::clamp(result.posBegin, linePos, lineEnd);
                const auto end = std::clamp(result.posEnd, start, lineEnd);
                result.lineText = CUnicodeUtils::StdGetUnicode(editor.StringOfRange({linePos, lineEnd}), false);
                const auto length = static_cast<sptr_t>(result.lineText.size());
                result.posInLineStart = (std::min)(length, editor.CountCodeUnits(linePos, start));
                result.posInLineEnd = (std::min)(length, editor.CountCodeUnits(linePos, end));

                constexpr sptr_t previewLength = 255;
                constexpr sptr_t contextAfter = 40;
                constexpr std::wstring_view prefix = L"... ";
                const auto matchLength = result.posInLineEnd - result.posInLineStart;
                if (length > (std::max)(previewLength, matchLength + contextAfter))
                {
                    const auto before = (std::max)(sptr_t{0}, previewLength - matchLength - contextAfter);
                    const auto offset = (std::max)(sptr_t{0}, result.posInLineStart - before);
                    result.lineText = result.lineText.substr(offset, previewLength);
                    result.posInLineStart -= offset;
                    result.posInLineEnd = (std::min)(result.posInLineEnd - offset, previewLength);
                    if (offset)
                    {
                        result.lineText.insert(0, prefix);
                        result.posInLineStart += prefix.size();
                        result.posInLineEnd += prefix.size();
                    }
                }
            }

            if (matched)
            {
                if (!docID.IsValid())
                    result.pathIndex = foundPaths.size();
                searchResults.push_back(std::move(result));
                if (++m_foundSize >= m_maxSearchResults)
                    break;
            }

            if (searchFor.empty() && !searchForFunctions) break;
            auto next = ttf.chrgText.cpMax;
            if (ttf.chrgText.cpMin == next)
            {
                if (next >= ttf.chrg.cpMax)
                    break;
                next = searchWnd.Scintilla().PositionAfter(next);
            }
            if (next <= ttf.chrg.cpMin)
                break;
            ttf.chrg.cpMin = next;
        }
    } while (findRet >= 0 && !m_bStop);
}

void CFindReplaceDlg::NewData(
    std::chrono::steady_clock::time_point& timeOfLastProgressUpdate,
    bool                                   finished)
{
    const auto now = std::chrono::steady_clock::now();
    if (!finished && m_pendingSearchResults.size() < MAX_DATA_BATCH_SIZE &&
        (m_pendingSearchResults.empty() || now - timeOfLastProgressUpdate < PROGRESS_UPDATE_INTERVAL))
        return;
    timeOfLastProgressUpdate = now;

    // Publish complete files together. The worker must never wait for the UI during shutdown.
    std::lock_guard lock(m_waitingDataMutex);
    auto& batch = m_batches.emplace_back();
    batch.results.swap(m_pendingSearchResults);
    batch.paths.swap(m_pendingFoundPaths);
    batch.finished = finished;
    if (m_batches.size() == 1 && !PostMessage(*this, WM_THREADRESULTREADY, 0, 0))
        SetTimer(*this, TIMER_SEARCHRESULTS, USER_TIMER_MINIMUM, nullptr);
}

int CFindReplaceDlg::ReplaceDocument(CDocument& doc, const std::string& sFindString, const std::string& sReplaceString, Scintilla::FindOption searchFlags) const
{
    if (!m_searchWnd.Scintilla().IsValid() || !doc.m_document || doc.m_bIsReadonly || doc.m_bIsWriteProtected)
        return 0;
    auto& editor = m_searchWnd.Scintilla();
    editor.SetDocPointer(doc.m_document);
    OnOutOfScope(editor.SetDocPointer(nullptr));
    editor.SetSearchFlags(searchFlags);
    const auto count = Search::replaceAll(editor, sFindString, sReplaceString, 0, editor.Length());
    if (count > 0)
        doc.m_bIsDirty = true;
    return count;
}
