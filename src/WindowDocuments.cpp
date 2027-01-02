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
#include "MainWindow.h"
#include "Whitespace.h"
#include "SaveEdits.h"
#include "WindowsEncoding.h"
#include "FormatMessageWrapper.h"
#include "SchemeEditor.h"
#include "Review/Editor.h"
#include "Review/Scanner.h"
#include "RevPad.h"
#include "RevPadUI.h"
#include "AboutDlg.h"
#include "SettingsDlg.h"
#include "StringUtils.h"
#include "UnicodeUtils.h"
#include "TempFile.h"
#include "CommandHandler.h"
#include "MRU.h"
#include "KeyboardShortcutHandler.h"
#include "AppUtils.h"
#include "OnlineHelp.h"
#include "PathUtils.h"
#include "Theme.h"
#include "PreserveChdir.h"
#include "CmdLineParser.h"
#include "SysInfo.h"
#include "ClipboardHelper.h"
#include "EditorConfigHandler.h"
#include "DirFileEnum.h"
#include "LexStyles.h"
#include "OnOutOfScope.h"
#include "CustomTooltip.h"
#include "GDIHelpers.h"
#include "Windows10Colors.h"
#include "DarkModeHelper.h"
#include "DPIAware.h"
#include "Monitor.h"
#include "ResString.h"
#include "AutoCloakWindow.h"
#include "BoundedExpression.h"

#include <memory>
#include <cassert>
#include <type_traits>
#include <future>
#include <regex>
#include <Shobjidl.h>
#include <propkey.h>
#include <propvarutil.h>
#include <wrl/client.h>
#include <dwmapi.h>
#include <richedit.h>
#include <oleacc.h>
#pragma comment(lib, "oleacc.lib")
#include <fstream>
#include <format>
#include <set>

#include "MainWindowConstants.h"

namespace
{
ResponseToOutsideModifiedFile responseToOutsideModifiedFile      = ResponseToOutsideModifiedFile::Reload;
BOOL                          responseToOutsideModifiedFileDoAll = FALSE;
bool                          doModifiedAll                      = FALSE;

bool                          doCloseAll                         = false;
BOOL                          closeAllDoAll                      = FALSE;
ResponseToCloseTab            responseToCloseTab                 = ResponseToCloseTab::CloseWithoutSaving;
} // namespace

static bool ShowFileSaveDialog(HWND hParentWnd, const std::wstring& title, const std::wstring& fileExt, UINT extIndex, std::wstring& path)
{
    PreserveChdir      keepCwd;
    IFileSaveDialogPtr pfd;

    HRESULT            hr = pfd.CreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER);
    if (CAppUtils::FailedShowMessage(hr))
        return false;

    // Set the dialog options
    DWORD dwOptions;
    hr = pfd->GetOptions(&dwOptions);
    if (CAppUtils::FailedShowMessage(hr))
        return false;
    hr = pfd->SetOptions(dwOptions | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT);
    if (CAppUtils::FailedShowMessage(hr))
        return false;

    hr = pfd->SetTitle(title.c_str());
    if (CAppUtils::FailedShowMessage(hr))
        return false;

    hr = pfd->SetFileTypes(static_cast<UINT>(CLexStyles::Instance().GetFilterSpecCount()), CLexStyles::Instance().GetFilterSpecData());
    if (CAppUtils::FailedShowMessage(hr))
        return false;

    if (extIndex > 0)
    {
        hr = pfd->SetFileTypeIndex(extIndex + 1);
        if (CAppUtils::FailedShowMessage(hr))
            return false;
    }
    if (!fileExt.empty())
    {
        hr = pfd->SetDefaultExtension(fileExt.c_str());
        if (CAppUtils::FailedShowMessage(hr))
            return false;
    }

    // set the default folder to the folder of the current tab
    if (!path.empty())
    {
        std::wstring folder = CPathUtils::GetParentDirectory(path);
        if (folder.empty())
            folder = CPathUtils::GetCWD();
        auto modDir = CPathUtils::GetLongPathname(CPathUtils::GetModuleDir());
        if (_wcsicmp(folder.c_str(), modDir.c_str()) != 0)
        {
            std::wstring  filename     = CPathUtils::GetFileName(path);
            IShellItemPtr psiDefFolder = nullptr;
            hr                         = SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_PPV_ARGS(&psiDefFolder));
            if (!CAppUtils::FailedShowMessage(hr))
            {
                hr = pfd->SetFolder(psiDefFolder);
                if (CAppUtils::FailedShowMessage(hr))
                    return false;
                if (!filename.empty())
                {
                    hr = pfd->SetFileName(filename.c_str());
                    if (CAppUtils::FailedShowMessage(hr))
                        return false;
                }
            }
        }
    }

    // Show the save file dialog
    hr = pfd->Show(hParentWnd);
    if (CAppUtils::FailedShowMessage(hr))
        return false;
    IShellItemPtr psiResult = nullptr;
    hr                      = pfd->GetResult(&psiResult);
    if (CAppUtils::FailedShowMessage(hr))
        return false;
    PWSTR pszPath = nullptr;
    hr            = psiResult->GetDisplayName(SIGDN_FILESYSPATH, &pszPath);
    if (CAppUtils::FailedShowMessage(hr))
        return false;
    path = (pszPath ? pszPath : L"");
    CoTaskMemFree(pszPath);
    return true;
}

bool CMainWindow::SaveCurrentTab(bool bSaveAs /* = false */)
{
    auto docID = m_tabBar.GetCurrentTabId();
    return SaveDoc(docID, bSaveAs);
}

bool CMainWindow::SaveDoc(DocID docID, bool bSaveAs, bool overwrite)
{
    if (m_saving) return false;
    m_saving = true;
    OnOutOfScope(m_saving = false;);
    if (!docID.IsValid())
        return false;
    if (!m_docManager.HasDocumentID(docID))
        return false;

    auto& doc = m_docManager.GetModDocumentFromID(docID);
    if (doc.m_path.empty())
        bSaveAs = true;
    if (!bSaveAs && !doc.m_bIsDirty && !doc.m_bNeedsSaving)
        return false;

    const auto target = doc.m_document;
    const auto stillOpen = [&] {
        return m_docManager.HasDocumentID(docID) && m_docManager.GetDocumentFromID(docID).m_document == target;
    };
    auto destination = doc.m_path;
    const auto originalPath = doc.m_path;
    auto isActiveTab    = docID == m_tabBar.GetCurrentTabId();
    bool updateFileTree = false;
    if (doc.m_path.empty() || bSaveAs || doc.m_bDoSaveAs)
    {
        bSaveAs = true;
        std::wstring filePath;

        std::wstring title    = GetAppName();
        std::wstring fileName = m_tabBar.GetTitle(m_tabBar.GetIndexFromID(docID));
        title += L" - ";
        title += fileName;
        // Do not change doc.m_path until the user determines to save
        if (doc.m_path.empty())
        {
            if (m_fileTree.GetPath().empty())
                filePath = fileName;
            else
                filePath = m_fileTree.GetPath() + L"\\" + fileName;
        }
        else
            filePath = doc.m_path;

        UINT         extIndex = 0;
        std::wstring ext;
        // if there's a lexer active, get the default extension and default filet type index in filter types
        CLexStyles::Instance().GetDefaultExtensionForLanguage(doc.GetLanguage(), ext, extIndex);

        if (!ShowFileSaveDialog(*this, title, ext, extIndex, filePath))
            return false;
        if (!stillOpen()) return false;
        const auto other = m_docManager.GetIdForPath(filePath);
        if (other.IsValid() && other != docID)
        {
            MessageBoxW(*this, L"That file is already open in another tab.", L"Save As", MB_ICONWARNING);
            return false;
        }
        destination = filePath;
        updateFileTree = true;
    }
    if (!destination.empty())
    {
        CCommandHandler::Instance().OnBeforeDocumentSave(docID);
        if (!stillOpen() || doc.m_path != originalPath) return false;
        isActiveTab = docID == m_tabBar.GetCurrentTabId();
        auto& editor = (isActiveTab ? m_editor : m_scratchEditor).Scintilla();
        if (!isActiveTab) editor.SetDocPointer(target);
        OnOutOfScope(if (!isActiveTab) editor.SetDocPointer(nullptr););
        if (editor.DocPointer() != target) return false;
        CDocument pending;
        pending.m_path = destination;
        pending.m_encoding = doc.m_encoding;
        pending.m_encodingSaving = doc.m_encodingSaving;
        pending.m_bHasBOM = doc.m_bHasBOM;
        pending.m_bHasBOMSaving = doc.m_bHasBOMSaving;
        pending.m_lastWriteTime = doc.m_lastWriteTime;
        pending.m_diskDigest = doc.m_diskDigest;
        const bool unknownRevision = doc.m_diskDigest.empty() &&
            (doc.m_lastWriteTime.dwHighDateTime || doc.m_lastWriteTime.dwLowDateTime);
        if (bSaveAs || overwrite || unknownRevision ||
            m_docManager.HasFileChanged(docID) != DocModifiedState::Unmodified)
        {
            // Pin the destination selected for overwrite through staging and elevation.
            pending.m_diskDigest.clear();
            pending.m_lastWriteTime = {};
            if (CDocumentManager::UpdateFileTime(pending, false))
            {
                if (auto error = WindowsFile::readRevision(destination, pending.m_diskDigest))
                {
                    CFormatMessageWrapper message(error);
                    MessageBoxW(*this, message, destination.c_str(), MB_ICONERROR);
                    return false;
                }
            }
            if (!bSaveAs && !overwrite)
            {
                const auto revision = m_overlayVersion;
                const auto undo = editor.UndoCurrent();
                if (MessageBoxW(*this, L"The file changed on disk. Overwrite the disk version?", destination.c_str(),
                                MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES ||
                    !stillOpen() || doc.m_path != originalPath || editor.DocPointer() != target ||
                    editor.UndoCurrent() != undo || m_overlayVersion != revision)
                    return false;
            }
        }
        editor.SetStatus(Scintilla::Status::Ok);
        if (editor.DocPointer() != target) return false;
        const auto page = pending.m_encodingSaving == -1 ? pending.m_encoding : pending.m_encodingSaving;
        const auto length = editor.Length();
        const auto* data = static_cast<const char*>(editor.CharacterPointer());
        if (!data || length < 0) return false;
        const auto error = WindowsEncoding::CheckEncoding({data, static_cast<size_t>(length)}, page, WriteBlockSize);
        if (error == ERROR_NO_UNICODE_TRANSLATION)
        {
            const auto revision = m_overlayVersion;
            const auto undo = editor.UndoCurrent();
            if (MessageBoxW(*this, L"Some characters cannot be saved in this encoding. Save as UTF-8 instead?",
                            destination.c_str(), MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES)
                return false;
            if (!stillOpen() || doc.m_path != originalPath || editor.DocPointer() != target ||
                m_overlayVersion != revision || editor.UndoCurrent() != undo || editor.Length() != length ||
                doc.m_encoding != pending.m_encoding || doc.m_encodingSaving != pending.m_encodingSaving)
                return false;
            pending.m_encodingSaving = CP_UTF8;
            pending.m_bHasBOMSaving = false;
        }
        else if (error)
        {
            CFormatMessageWrapper message(error);
            MessageBoxW(*this, message, destination.c_str(), MB_ICONERROR);
            return false;
        }
        if (editor.DocPointer() != target) return false;
        const auto undo = editor.UndoCurrent();
        const auto revision = m_overlayVersion;
        SaveEdits edits;
        std::string contents;
        try
        {
            contents = editor.StringOfRange({0, length});
            if (contents.size() != static_cast<size_t>(length)) return false;
            if (doc.m_bTrimBeforeSave || doc.m_bEnsureNewlineAtEnd)
            {
                if (editor.ReadOnly()) return false;
                edits = prepareSaveText(contents, doc.m_bTrimBeforeSave, doc.m_bEnsureNewlineAtEnd,
                                        toEolMode(doc.m_format), editor);
            }
        }
        catch (const std::exception&)
        {
            MessageBoxW(*this, L"Could not prepare the document for saving.", destination.c_str(), MB_ICONERROR);
            return false;
        }
        if (editor.Status() != Scintilla::Status::Ok || !m_docManager.SaveContents(*this, pending, contents))
            return false;
        if (!stillOpen() || doc.m_path != originalPath || editor.DocPointer() != target ||
            editor.UndoCurrent() != undo || editor.Length() != length || (isActiveTab && m_overlayVersion != revision))
            return false;
        edits.apply(editor);
        if (editor.Status() != Scintilla::Status::Ok || editor.Length() != static_cast<Scintilla::Position>(contents.size()))
            return false;
        editor.SetSavePoint();
        doc.m_diskDigest = std::move(pending.m_diskDigest);
        doc.m_path = destination;
        doc.m_bDoSaveAs = false;
        doc.m_encoding = pending.m_encoding;
        doc.m_encodingSaving = pending.m_encodingSaving;
        doc.m_bHasBOM = pending.m_bHasBOM;
        doc.m_bHasBOMSaving = pending.m_bHasBOMSaving;
        doc.m_position.m_undoData = {};
        if (bSaveAs)
        {
            CMRU::Instance().AddPath(destination);
            m_tabBar.SetTitle(m_tabBar.GetIndexFromID(docID), CPathUtils::GetFileName(destination).c_str());
        }
        if (CPathUtils::PathCompare(CIniSettings::Instance().GetIniPath(), doc.m_path) == 0)
            CIniSettings::Instance().Reload();

        doc.m_bIsDirty     = false;
        doc.m_bNeedsSaving = false;
        m_docManager.UpdateFileTime(doc, false);
        if (bSaveAs)
        {
            const auto& lang = CLexStyles::Instance().GetLanguageForDocument(doc, m_scratchEditor);
            if (isActiveTab)
            {
                m_editor.SetupLexerForLang(lang);
                RefreshAnnotations();
            }
            doc.SetLanguage(lang);
        }
        // Update tab so the various states are updated (readonly, modified, ...)
        UpdateTab(docID);
        if (isActiveTab)
        {
            std::wstring sFileName = CPathUtils::GetFileName(doc.m_path);
            m_tabBar.SetCurrentTitle(sFileName.c_str());
            UpdateCaptionBar();
            UpdateStatusBar(true);
            m_editor.EnableChangeHistory();
            try { Review::saveNotePositions(m_editor.Scintilla(), m_review, doc.m_path); }
            catch (const std::exception& e) { MessageBoxW(*this, Wide(e.what()).c_str(), L"Review Notes", MB_ICONWARNING); }
            m_gitRefreshNeeded = true;
        }
        if (updateFileTree)
        {
            m_fileTree.SetPath(CPathUtils::GetParentDirectory(doc.m_path), bSaveAs);
            ResizeChildWindows();
        }
        m_gitRefreshNeeded = true;
        ForgetDraft(docID);
        if (!stillOpen()) return true;
        if (doc.m_saveCallback) doc.m_saveCallback();
        CCommandHandler::Instance().OnDocumentSave(docID, bSaveAs);
    }
    return true;
}

bool CMainWindow::SaveDoc(DocID docID, const std::wstring& path)
{
    if (!docID.IsValid())
        return false;
    if (!m_docManager.HasDocumentID(docID))
        return false;
    if (path.empty())
        return false;

    auto& doc = m_docManager.GetModDocumentFromID(docID);

    if (!m_docManager.SaveFile(*this, doc, path))
    {
        return false;
    }
    if (doc.m_saveCallback)
        doc.m_saveCallback();
    return true;
}

void CMainWindow::SetElevatedSave(const std::wstring& path, const std::wstring& savePath, long line)
{
    m_elevatePath     = path;
    m_elevateSavePath = savePath;
    m_initLine        = line;
}

// path is the temporary file that contains the latest document.
// savePath is the file we want to save the temporary file over and then use.
void CMainWindow::ElevatedSave(const std::wstring& path, const std::wstring& savePath, long line)
{
    std::wstring filepath = CPathUtils::GetLongPathname(path);
    auto         docID    = m_docManager.GetIdForPath(filepath);
    if (docID.IsValid())
    {
        auto tab = m_tabBar.GetIndexFromID(docID);
        m_tabBar.SetTitle(tab, CPathUtils::GetFileName(savePath).c_str());
        m_tabBar.ActivateAt(tab);
        auto& doc          = m_docManager.GetModDocumentFromID(docID);
        doc.m_bNeedsSaving = true;
        doc.m_path         = CPathUtils::GetLongPathname(savePath);
        SaveCurrentTab();
        UpdateCaptionBar();
        UpdateStatusBar(true);
        GoToLine(line);
        m_fileTree.SetPath(CPathUtils::GetParentDirectory(savePath), false);
        ResizeChildWindows();
        // delete the temp file used for the elevated save
        DeleteFile(path.c_str());
    }
}

void CMainWindow::EnsureAtLeastOneTab()
{
    if (m_tabBar.GetItemCount() == 0)
        OpenNewTab();
}

void CMainWindow::GoToLine(size_t line)
{
    m_editor.GotoLine(static_cast<long>(line));
}

int CMainWindow::GetZoomPC() const
{
    int fontSize   = static_cast<int>(m_editor.Scintilla().StyleGetSize(STYLE_DEFAULT));
    int zoom       = static_cast<int>(m_editor.Scintilla().Zoom());
    int zoomFactor = (fontSize + zoom) * 100 / fontSize;
    if (zoomFactor == 0)
        zoomFactor = 100;
    return zoomFactor;
}

std::wstring CMainWindow::GetZoomPC(int zoom) const
{
    int  fontSize = static_cast<int>(m_editor.Scintilla().StyleGetSize(STYLE_DEFAULT));
    auto zoomPt   = (fontSize * zoom / 100) - fontSize;
    auto realZoom = (fontSize + zoomPt) * 100 / fontSize;
    if (realZoom == 0)
        realZoom = 100;
    return CStringUtils::Format(L"%d%%", realZoom);
}

void CMainWindow::SetZoomPC(int zoomPC) const
{
    int fontSize = static_cast<int>(m_editor.Scintilla().StyleGetSize(STYLE_DEFAULT));
    int zoom     = (fontSize * zoomPC / 100) - fontSize;
    m_editor.Scintilla().SetZoom(zoom);
}

void CMainWindow::UpdateStatusBar(bool bEverything)
{
    static ResString rsStatusTTDocSize(g_hRes, IDS_STATUSTTDOCSIZE);         // Length in bytes: %ld\r\nLines: %ld
    static ResString rsStatusTTCurPos(g_hRes, IDS_STATUSTTCURPOS);           // Line : %ld\r\nColumn : %ld\r\nSelection : %Iu | %Iu\r\nMatches: %ld
    static ResString rsStatusTTEOL(g_hRes, IDS_STATUSTTEOL);                 // Line endings: %s
    static ResString rsStatusTTTyping(g_hRes, IDS_STATUSTTTYPING);           // Typing mode: %s
    static ResString rsStatusTTTypingOvl(g_hRes, IDS_STATUSTTTYPINGOVL);     // Overtype
    static ResString rsStatusTTTypingIns(g_hRes, IDS_STATUSTTTYPINGINS);     // Insert
    static ResString rsStatusTTTabs(g_hRes, IDS_STATUSTTTABS);               // Open files: %d
    static ResString rsStatusSelection(g_hRes, IDS_STATUSSELECTION);         // Sel: %Iu chars | %Iu lines | %ld matches.
    static ResString rsStatusSelectionLong(g_hRes, IDS_STATUSSELECTIONLONG); // Selection: %Iu chars | %Iu lines | %ld matches.
    static ResString rsStatusSelectionNone(g_hRes, IDS_STATUSSELECTIONNONE); // no selection
    static ResString rsStatusMultiEdit(g_hRes, IDS_STATUSMULTIEDIT);         // Multiedit: %Iu markers
    static ResString rsStatusTTTabSpaces(g_hRes, IDS_STATUSTTTABSPACES);     // Insert Tabs or Spaces
    static ResString rsStatusTTR2L(g_hRes, IDS_STATUSTTR2L);                 // Reading order (left-to-right or right-to-left)
    static ResString rsStatusTTEncoding(g_hRes, IDS_STATUSTTENCODING);       // Encoding: %s
    static ResString rsStatusZoom(g_hRes, IDS_STATUSZOOM);                   // Zoom: %d%%
    static ResString rsStatusCurposLong(g_hRes, IDS_STATUS_CURPOSLONG);      // Line: %ld / %ld   Column: %ld
    static ResString rsStatusCurpos(g_hRes, IDS_STATUS_CURPOS);              // Ln: %ld / %ld    Col: %ld
    static ResString rsStatusTabsOpenLong(g_hRes, IDS_STATUS_TABSOPENLONG);  // Ln: %ld / %ld    Col: %ld
    static ResString rsStatusTabsOpen(g_hRes, IDS_STATUS_TABSOPEN);          // Ln: %ld / %ld    Col: %ld
    static auto      loc        = std::locale("");
    auto             formatNum  = [](auto num) { return std::format(loc, L"{:L}", num); };

    auto             sLineCount = formatNum(static_cast<long>(m_editor.Scintilla().LineCount()));

    sptr_t           selByte    = 0;
    sptr_t           selLine    = 0;
    m_editor.GetSelectedCount(selByte, selLine);
    auto    sSelByte            = formatNum(selByte);
    auto    sSelLine            = formatNum(selLine);
    auto    cp                  = m_editor.Scintilla().CurrentPos();
    auto    selTextMarkerCount  = m_editor.GetSelTextMarkerCount();
    auto    sSelTextMarkerCount = formatNum(selTextMarkerCount);
    auto    sCurPos             = formatNum(cp);
    auto    sLine               = formatNum(static_cast<long>(m_editor.Scintilla().LineFromPosition(cp)) + 1);
    auto    sColumn             = formatNum(static_cast<long>(m_editor.Scintilla().Column(cp)) + 1);
    auto    lengthInBytes       = m_editor.Scintilla().Length();
    auto    bidi                = m_editor.Scintilla().Bidirectional();
    auto    sSelections         = formatNum(m_editor.Scintilla().Selections());

    wchar_t readableLength[100] = {0};
    const auto* formattedLength = StrFormatByteSize(lengthInBytes, readableLength, _countof(readableLength));

    auto numberColor = 0x600000;
    if (CTheme::Instance().IsHighContrastModeDark())
        numberColor = CTheme::Instance().GetThemeColor(GetSysColor(COLOR_WINDOWTEXT));
    else if (CTheme::Instance().IsHighContrastMode())
        numberColor = CTheme::Instance().GetThemeColor(GetSysColor(COLOR_WINDOWTEXT));

    {
        auto text      = CStringUtils::Format(rsStatusCurposLong, numberColor, sLine.c_str(), numberColor, sLineCount.c_str(), numberColor, sColumn.c_str());
        auto shortText = CStringUtils::Format(rsStatusCurpos, numberColor, sLine.c_str(), numberColor, sLineCount.c_str(), numberColor, sColumn.c_str());
        m_statusBar.SetPart(STATUSBAR_CUR_POS,
                            text,
                            shortText,
                            CStringUtils::Format(rsStatusTTDocSize, lengthInBytes, formattedLength ? formattedLength : L"?", sLineCount.c_str()),
                            200,
                            130,
                            0,
                            true);
    }
    auto sNoSel = CStringUtils::Format(rsStatusSelectionNone, GetSysColor(COLOR_GRAYTEXT));
    if (m_editor.Scintilla().Selections() > 1)
    {
        auto text = CStringUtils::Format(rsStatusMultiEdit, numberColor, sSelections.c_str());
        m_statusBar.SetPart(STATUSBAR_SEL,
                            text,
                            text,
                            text,
                            250,
                            200,
                            0,
                            true);
    }
    else
    {
        auto text      = selByte ? CStringUtils::Format(rsStatusSelectionLong, numberColor, sSelByte.c_str(), numberColor, sSelLine.c_str(), (selTextMarkerCount ? 0x008000 : numberColor), sSelTextMarkerCount.c_str()) : sNoSel;
        auto shortText = selByte ? CStringUtils::Format(rsStatusSelection, numberColor, sSelByte.c_str(), numberColor, sSelLine.c_str(), (selTextMarkerCount ? 0x008000 : numberColor), sSelTextMarkerCount.c_str()) : sNoSel;
        m_statusBar.SetPart(STATUSBAR_SEL,
                            text,
                            shortText,
                            CStringUtils::Format(rsStatusTTCurPos, sLine.c_str(), sColumn.c_str(), sSelByte.c_str(), sSelLine.c_str(), sSelTextMarkerCount.c_str()),
                            250,
                            200,
                            0,
                            true);
    }

    auto overType = m_editor.Scintilla().Overtype();
    m_statusBar.SetPart(STATUSBAR_TYPING_MODE,
                        overType ? L"OVR" : L"INS",
                        L"",
                        CStringUtils::Format(rsStatusTTTyping, overType ? rsStatusTTTypingOvl.c_str() : rsStatusTTTypingIns.c_str()),
                        0,
                        0,
                        1, // center
                        true);

    bool bCapsLockOn = (GetKeyState(VK_CAPITAL) & 0x01) != 0;
    m_statusBar.SetPart(STATUSBAR_CAPS,
                        bCapsLockOn ? L"CAPS" : L"",
                        L"",
                        bCapsLockOn ? L"CAPS" : L"",
                        35,
                        35,
                        1, // center
                        true,
                        false,
                        nullptr,
                        bCapsLockOn ? m_hCapsLockIcon : m_hEmptyIcon);

    bool usingTabs = m_editor.Scintilla().UseTabs() ? true : false;
    int  tabSize   = static_cast<int>(m_editor.Scintilla().TabWidth());
    m_statusBar.SetPart(STATUSBAR_TABSPACE,
                        usingTabs ? CStringUtils::Format(L"Tabs: %%c%06X%d", numberColor, tabSize) : L"Spaces",
                        L"",
                        rsStatusTTTabSpaces,
                        0,
                        0,
                        1, // center
                        true);
    m_statusBar.SetPart(STATUSBAR_R2L,
                        bidi == Scintilla::Bidirectional::R2L ? L"R2L" : L"L2R",
                        L"",
                        rsStatusTTR2L,
                        0,
                        0,
                        1, // center
                        true);

    int  zoomFactor = GetZoomPC();
    auto sZoom      = CStringUtils::Format(rsStatusZoom, numberColor, zoomFactor);
    auto sZoomTT    = CRichStatusBar::GetPlainString(sZoom);
    m_statusBar.SetPart(STATUSBAR_ZOOM,
                        sZoom,
                        L"",
                        sZoomTT,
                        85,
                        85,
                        0,
                        false,
                        true,
                        nullptr,
                        CTheme::Instance().IsDarkTheme() ? m_hZoomDarkIcon : m_hZoomIcon);

    if (bEverything)
    {
        const auto& doc   = m_docManager.GetDocumentFromID(m_tabBar.GetCurrentTabId());
        auto        sLang = CUnicodeUtils::StdGetUnicode(doc.GetLanguage());
        m_statusBar.SetPart(STATUSBAR_DOC_TYPE,
                            L"%b" + sLang,
                            L"",
                            sLang,
                            0,
                            0,
                            1, // center
                            true,
                            false,
                            SysInfo::Instance().IsUACEnabled() && SysInfo::Instance().IsElevated() ? m_hShieldIcon : nullptr,
                            m_hLexerIcon);

        auto editorConfigEnabled = CEditorConfigHandler::Instance().IsEnabled(doc.m_path);
        m_statusBar.SetPart(STATUSBAR_EDITORCONFIG,
                            L"",
                            L"",
                            editorConfigEnabled ? L"Editorconfig active" : L"Editorconfig inactive",
                            0,
                            0,
                            1, // center
                            true,
                            false,
                            editorConfigEnabled ? hEditorconfigActive : hEditorconfigInactive);

        auto eolMode = m_editor.Scintilla().EOLMode();
        APPVERIFY(toEolMode(doc.m_format) == eolMode);
        auto eolDesc = getEolFormatDescription(doc.m_format);
        m_statusBar.SetPart(STATUSBAR_EOL_FORMAT,
                            eolDesc,
                            L"",
                            CStringUtils::Format(rsStatusTTEOL, eolDesc.c_str()),
                            0,
                            0,
                            1, // center
                            true,
                            true);

        m_statusBar.SetPart(STATUSBAR_UNICODE_TYPE,
                            doc.GetEncodingString(),
                            L"",
                            CStringUtils::Format(rsStatusTTEncoding, doc.GetEncodingString().c_str()),
                            0,
                            0,
                            1 // center
        );

        auto tabCount = m_tabBar.GetItemCount();
        m_statusBar.SetPart(STATUSBAR_TABS,
                            CStringUtils::Format(rsStatusTabsOpenLong, numberColor, tabCount),
                            CStringUtils::Format(rsStatusTabsOpen, numberColor, tabCount),
                            CStringUtils::Format(rsStatusTTTabs, tabCount),
                            65,
                            55);
    }
    m_statusBar.CalcWidths();
}

bool CMainWindow::CloseTab(int closingTabIndex, bool force /* = false */, bool quitting)
{
    if (m_closing || m_saving) return false;
    m_closing = true;
    OnOutOfScope(m_closing = false;);
    if (closingTabIndex < 0 || closingTabIndex >= m_tabBar.GetItemCount())
    {
        APPVERIFY(false);
        return false;
    }
    auto             closingTabId = m_tabBar.GetIDFromIndex(closingTabIndex);
    auto             currentTabId = m_tabBar.GetCurrentTabId();
    const CDocument& closingDoc   = m_docManager.GetDocumentFromID(closingTabId);
    const bool modified = closingDoc.m_bIsDirty || closingDoc.m_bNeedsSaving;
    if (!quitting && !force && m_tabBar.GetItemCount() == 1 && closingDoc.m_path.empty() && !modified &&
        m_editor.Scintilla().Length() == 0 && !m_editor.Scintilla().CanUndo() && !m_editor.Scintilla().CanRedo())
        return true;
    const auto section = SysInfo::Instance().IsUACEnabled() && SysInfo::Instance().IsElevated() ? L"TabSessionElevated" : L"TabSession";
    const bool keepOnExit = closingDoc.m_path.empty() || CIniSettings::Instance().GetInt64(section, L"handlemodified", 1) != 0;
    const bool keepDraft = quitting && modified && keepOnExit && (force || SnapshotDraft(closingTabId));
    if (!keepDraft && !force && modified)
    {
        if (closingTabId != currentTabId)
            m_tabBar.ActivateAt(closingTabIndex);
        if (!doCloseAll || !closeAllDoAll)
        {
            auto bc            = UnblockUI();
            responseToCloseTab = AskToCloseTab();
            ReBlockUI(bc);
        }

        if (responseToCloseTab == ResponseToCloseTab::SaveAndClose)
        {
            if (!SaveDoc(closingTabId))
                return false;
        }
        else if (responseToCloseTab != ResponseToCloseTab::CloseWithoutSaving)
        {
            // Cancel And Stay Open
            // activate the tab: user might have clicked another than
            // the active tab to close: user clicked on that tab so activate that tab now
            // m_TabBar.ActivateAt(closingTabIndex);
            return false;
        }
        // If the save successful or closed without saveing, the tab will be closed.
    }
    closingTabIndex = m_tabBar.GetIndexFromID(closingTabId);
    if (closingTabIndex < 0 || !m_docManager.HasDocumentID(closingTabId)) return false;
    if (keepDraft)
    {
        m_pendingDrafts.erase(closingTabId);
        m_drafts.erase(closingTabId);
    }
    else if (!ForgetDraft(closingTabId))
        return false;
    CCommandHandler::Instance().OnDocumentClose(closingTabId);
    // Prefer to remove the document after the tab has gone as it supports it
    // and deletion causes events that may expect it to be there.
    const bool closingActive = m_tabBar.GetCurrentTabId() == closingTabId;
    if (!closingActive) HandleTabChanging({});
    m_tabBar.DeleteItemAt(closingTabIndex);
    // SCI_SetDocPointer is necessary so the reference count of the document
    // is decreased and the memory can be released.
    m_editor.Scintilla().SetDocPointer(nullptr);
    std::erase_if(m_pendingTabMoves, [&](const auto& entry) { return entry.second.id == closingTabId; });
    m_docManager.RemoveDocument(closingTabId);

    int tabCount     = m_tabBar.GetItemCount();
    int nextTabIndex = (closingTabIndex < tabCount) ? closingTabIndex : tabCount - 1;
    if (closingTabId != currentTabId)
    {
        auto nxtIndex = m_tabBar.GetIndexFromID(currentTabId);
        if (nxtIndex >= 0)
            nextTabIndex = nxtIndex;
    }
    else if (tabCount == 0 && !quitting)
    {
        m_newCount = 0;
        EnsureAtLeastOneTab();
        return true;
    }
    // When quitting, the remaining tabs are about to close too, so don't load them into the editor.
    if (nextTabIndex >= 0 && !quitting)
        m_tabBar.SelectChange(nextTabIndex);
    return true;
}

bool CMainWindow::CloseAllTabs(bool quitting)
{
    BlockAllUIUpdates(true);
    OnOutOfScope(BlockAllUIUpdates(false));

    ShowProgressCtrl(static_cast<UINT>(CIniSettings::Instance().GetInt64(L"View", L"progressdelay", 1000)));
    OnOutOfScope(HideProgressCtrl());

    closeAllDoAll = FALSE;
    doCloseAll    = true;
    OnOutOfScope(
        closeAllDoAll = FALSE;
        doCloseAll    = false;);
    std::set<DocID> discard;
    if (quitting)
    {
        // Finish the cancellable phase before removing the first tab.
        m_closing = true;
        OnOutOfScope(m_closing = false;);
        const auto section = SysInfo::Instance().IsUACEnabled() && SysInfo::Instance().IsElevated() ? L"TabSessionElevated" : L"TabSession";
        for (int i = 0; i < m_tabBar.GetItemCount(); ++i)
        {
            const auto id = m_tabBar.GetIDFromIndex(i);
            const auto& doc = m_docManager.GetDocumentFromID(id);
            if (!doc.m_bIsDirty && !doc.m_bNeedsSaving) continue;
            if ((doc.m_path.empty() || CIniSettings::Instance().GetInt64(section, L"handlemodified", 1)) && SnapshotDraft(id))
                continue;
            m_tabBar.ActivateAt(i);
            if (!closeAllDoAll) responseToCloseTab = AskToCloseTab();
            if (responseToCloseTab == ResponseToCloseTab::SaveAndClose)
            {
                if (!SaveDoc(id)) return false;
            }
            else if (responseToCloseTab == ResponseToCloseTab::CloseWithoutSaving)
                discard.insert(id);
            else
                return false;
        }
        CCommandHandler::Instance().OnClose();
    }
    auto total = m_tabBar.GetItemCount();
    int  count = 0;
    for (;;)
    {
        SetProgress(count++, total);
        if (m_tabBar.GetItemCount() == 0)
            break;
        // When quitting, no tab gets activated in between, so close from the end.
        const int  closingIndex = quitting ? m_tabBar.GetItemCount() - 1 : m_tabBar.GetCurrentTabIndex();
        const auto closingId    = m_tabBar.GetIDFromIndex(closingIndex);
        if (discard.contains(closingId))
        {
            if (!ForgetDraft(closingId)) return false;
            auto& doc = m_docManager.GetModDocumentFromID(closingId);
            doc.m_bIsDirty = doc.m_bNeedsSaving = false;
        }
        if (!CloseTab(closingIndex, quitting, quitting))
            return false;
        if (!quitting && m_tabBar.GetItemCount() == 1 &&
            m_editor.Scintilla().TextLength() == 0 &&
            m_editor.Scintilla().Modify() == 0 &&
            m_docManager.GetDocumentFromID(m_tabBar.GetIDFromIndex(0)).m_path.empty())
            return false;
    }
    if (quitting)
        m_fileTree.BlockRefresh(true); // when we're quitting, don't let the file tree do a refresh

    return m_tabBar.GetItemCount() == 0;
}

void CMainWindow::SetFileToOpen(const std::wstring& path, size_t line)
{
    auto list = GetFileListFromGlobPath(path);
    for (const auto& p : list)
    {
        m_pathsToOpen[p] = line;
    }
}

void CMainWindow::CloseAllButCurrentTab()
{
    BlockAllUIUpdates(true);
    OnOutOfScope(BlockAllUIUpdates(false));
    int count   = m_tabBar.GetItemCount();
    int current = m_tabBar.GetCurrentTabIndex();

    ShowProgressCtrl(static_cast<UINT>(CIniSettings::Instance().GetInt64(L"View", L"progressdelay", 1000)));
    OnOutOfScope(HideProgressCtrl());

    closeAllDoAll = FALSE;
    doCloseAll    = true;
    OnOutOfScope(
        closeAllDoAll = FALSE;
        doCloseAll    = false;);
    for (int i = count - 1; i >= 0; --i)
    {
        if (i != current)
        {
            if (!CloseTab(i)) return;
            SetProgress(count - i, count - 1);
        }
    }
}

void CMainWindow::UpdateCaptionBar()
{
    auto         docID   = m_tabBar.GetCurrentTabId();
    std::wstring appName = GetAppName();
    std::wstring elev;
    ResString    rElev(g_hRes, IDS_ELEVATED);
    if (SysInfo::Instance().IsUACEnabled() && SysInfo::Instance().IsElevated())
        elev = static_cast<LPCWSTR>(rElev);

    if (m_docManager.HasDocumentID(docID))
    {
        const auto&  doc    = m_docManager.GetDocumentFromID(docID);

        std::wstring sTitle = elev;
        if (!elev.empty())
            sTitle += L" : ";
        sTitle += doc.m_path.empty() ? m_tabBar.GetCurrentTitle() : doc.m_path;
        if (doc.m_bNeedsSaving || doc.m_bIsDirty)
            sTitle += L" * ";
        sTitle += L" - ";
        sTitle += appName;
        SetWindowText(*this, sTitle.c_str());
    }
    else
    {
        if (!elev.empty())
            appName += L" : " + elev;
        SetWindowText(*this, appName.c_str());
    }
}

void CMainWindow::UpdateTab(DocID docID)
{
    const auto& doc = m_docManager.GetDocumentFromID(docID);
    TCITEM      tie{};
    tie.lParam = -1;
    tie.mask   = TCIF_IMAGE;
    if (doc.m_bIsReadonly || doc.m_bIsWriteProtected || (m_editor.Scintilla().ReadOnly() != 0))
        tie.iImage = REDONLY_IMG_INDEX;
    else
        tie.iImage = doc.m_bIsDirty || doc.m_bNeedsSaving ? UNSAVED_IMG_INDEX : SAVED_IMG_INDEX;
    TabCtrl_SetItem(m_tabBar, m_tabBar.GetIndexFromID(docID), &tie);
    UpdateCaptionBar();
}

ResponseToCloseTab CMainWindow::AskToCloseTab()
{
    ResString         rTitle(g_hRes, IDS_HASMODIFICATIONS);
    ResString         rQuestion(g_hRes, IDS_DOYOUWANTOSAVE);
    ResString         rSave(g_hRes, IDS_SAVE);
    ResString         rDontSave(g_hRes, IDS_DONTSAVE);
    std::wstring      sQuestion         = CStringUtils::Format(rQuestion, m_tabBar.GetCurrentTitle().c_str());

    TASKDIALOGCONFIG  tdc               = {sizeof(TASKDIALOGCONFIG)};
    TASKDIALOG_BUTTON aCustomButtons[2] = {};
    aCustomButtons[0].nButtonID         = 100;
    aCustomButtons[0].pszButtonText     = rSave;
    aCustomButtons[1].nButtonID         = 101;
    aCustomButtons[1].pszButtonText     = rDontSave;
    tdc.pButtons                        = aCustomButtons;
    tdc.cButtons                        = _countof(aCustomButtons);
    assert(tdc.cButtons <= _countof(aCustomButtons));
    tdc.nDefaultButton     = 100;

    tdc.hwndParent         = *this;
    tdc.hInstance          = g_hRes;
    tdc.dwCommonButtons    = TDCBF_CANCEL_BUTTON;
    tdc.pszWindowTitle     = MAKEINTRESOURCE(IDS_APP_TITLE);
    tdc.pszMainIcon        = TD_INFORMATION_ICON;
    tdc.pszMainInstruction = rTitle;
    tdc.pszContent         = sQuestion.c_str();
    if (doCloseAll)
        tdc.pszVerificationText = MAKEINTRESOURCE(IDS_DOITFORALLFILES);
    int     nClickedBtn = 0;
    auto    bc          = UnblockUI();
    HRESULT hr          = TaskDialogIndirect(&tdc, &nClickedBtn, nullptr, &closeAllDoAll);
    ReBlockUI(bc);
    if (CAppUtils::FailedShowMessage(hr))
        nClickedBtn = 0;
    ResponseToCloseTab response = ResponseToCloseTab::StayOpen;
    switch (nClickedBtn)
    {
        case 100:
            response = ResponseToCloseTab::SaveAndClose;
            break;
        case 101:
            response = ResponseToCloseTab::CloseWithoutSaving;
            break;
        default:
            break;
    }
    return response;
}

ResponseToOutsideModifiedFile CMainWindow::AskToReloadOutsideModifiedFile(const CDocument& doc)
{
    if (!responseToOutsideModifiedFileDoAll || !doModifiedAll)
    {
        bool changed = doc.m_bNeedsSaving || doc.m_bIsDirty;
        if (!changed && CIniSettings::Instance().GetInt64(L"View", L"autorefreshifnotmodified", 1))
            return ResponseToOutsideModifiedFile::Reload;
        ResString         rTitle(g_hRes, IDS_OUTSIDEMODIFICATIONS);
        ResString         rQuestion(g_hRes, changed ? IDS_DOYOUWANTRELOADBUTDIRTY : IDS_DOYOUWANTTORELOAD);
        ResString         rSave(g_hRes, IDS_SAVELOSTOUTSIDEMODS);
        ResString         rReload(g_hRes, changed ? IDS_RELOADLOSTMODS : IDS_RELOAD);
        ResString         rCancel(g_hRes, IDS_NORELOAD);
        // Be specific about what they are re-loading.
        std::wstring      sQuestion         = CStringUtils::Format(rQuestion, doc.m_path.c_str());

        TASKDIALOGCONFIG  tdc               = {sizeof(TASKDIALOGCONFIG)};
        TASKDIALOG_BUTTON aCustomButtons[3] = {};
        int               bi                = 0;
        aCustomButtons[bi].nButtonID        = 101;
        aCustomButtons[bi++].pszButtonText  = rReload;
        if (changed)
        {
            aCustomButtons[bi].nButtonID       = 102;
            aCustomButtons[bi++].pszButtonText = rSave;
        }
        aCustomButtons[bi].nButtonID       = 100;
        aCustomButtons[bi++].pszButtonText = rCancel;
        tdc.pButtons                       = aCustomButtons;
        tdc.cButtons                       = bi;
        assert(tdc.cButtons <= _countof(aCustomButtons));
        tdc.nDefaultButton      = 100; // default to "Cancel" in case the file is modified

        tdc.hwndParent          = *this;
        tdc.hInstance           = g_hRes;
        tdc.dwFlags             = TDF_USE_COMMAND_LINKS | TDF_POSITION_RELATIVE_TO_WINDOW | TDF_SIZE_TO_CONTENT | TDF_ALLOW_DIALOG_CANCELLATION;
        tdc.pszWindowTitle      = MAKEINTRESOURCE(IDS_APP_TITLE);
        tdc.pszMainIcon         = changed ? TD_WARNING_ICON : TD_INFORMATION_ICON;
        tdc.pszMainInstruction  = rTitle;
        tdc.pszContent          = sQuestion.c_str();
        tdc.pszVerificationText = MAKEINTRESOURCE(IDS_DOITFORALLFILES);
        int     nClickedBtn     = 0;
        auto    bc              = UnblockUI();
        HRESULT hr              = TaskDialogIndirect(&tdc, &nClickedBtn, nullptr, &responseToOutsideModifiedFileDoAll);
        ReBlockUI(bc);
        if (CAppUtils::FailedShowMessage(hr))
            nClickedBtn = 0;
        responseToOutsideModifiedFile = ResponseToOutsideModifiedFile::Cancel;
        switch (nClickedBtn)
        {
            case 101:
                responseToOutsideModifiedFile = ResponseToOutsideModifiedFile::Reload;
                break;
            case 102:
                responseToOutsideModifiedFile = ResponseToOutsideModifiedFile::KeepOurChanges;
                break;
            default:
                break;
        }
    }
    return responseToOutsideModifiedFile;
}

bool CMainWindow::AskToReload(const CDocument& doc)
{
    ResString         rTitle(g_hRes, IDS_HASMODIFICATIONS);
    ResString         rQuestion(g_hRes, IDS_RELOADREALLY);
    ResString         rReload(g_hRes, IDS_DORELOAD);
    ResString         rCancel(g_hRes, IDS_DONTRELOAD);
    // Be specific about what they are re-loading.
    std::wstring      sQuestion         = CStringUtils::Format(rQuestion, doc.m_path.c_str());

    TASKDIALOGCONFIG  tdc               = {sizeof(TASKDIALOGCONFIG)};
    TASKDIALOG_BUTTON aCustomButtons[2] = {};
    aCustomButtons[0].nButtonID         = 101;
    aCustomButtons[0].pszButtonText     = rReload;
    aCustomButtons[1].nButtonID         = 100;
    aCustomButtons[1].pszButtonText     = rCancel;
    tdc.pButtons                        = aCustomButtons;
    tdc.cButtons                        = _countof(aCustomButtons);
    assert(tdc.cButtons <= _countof(aCustomButtons));
    tdc.nDefaultButton     = 100; // Default to cancel

    tdc.hwndParent         = *this;
    tdc.hInstance          = g_hRes;
    tdc.dwFlags            = TDF_USE_COMMAND_LINKS | TDF_ENABLE_HYPERLINKS | TDF_POSITION_RELATIVE_TO_WINDOW | TDF_SIZE_TO_CONTENT | TDF_ALLOW_DIALOG_CANCELLATION;
    tdc.pszWindowTitle     = MAKEINTRESOURCE(IDS_APP_TITLE);
    tdc.pszMainIcon        = TD_WARNING_ICON; // Warn because we are going to throw away the document.
    tdc.pszMainInstruction = rTitle;
    tdc.pszContent         = sQuestion.c_str();
    int     nClickedBtn    = 0;
    auto    bc             = UnblockUI();
    HRESULT hr             = TaskDialogIndirect(&tdc, &nClickedBtn, nullptr, nullptr);
    ReBlockUI(bc);
    if (CAppUtils::FailedShowMessage(hr))
        nClickedBtn = 0;
    bool reload = (nClickedBtn == 101);
    return reload;
}

bool CMainWindow::AskAboutOutsideDeletedFile(const CDocument& doc)
{
    ResString         rTitle(g_hRes, IDS_OUTSIDEREMOVEDHEAD);
    ResString         rQuestion(g_hRes, IDS_OUTSIDEREMOVED);
    ResString         rKeep(g_hRes, IDS_OUTSIDEREMOVEDKEEP);
    ResString         rClose(g_hRes, IDS_OUTSIDEREMOVEDCLOSE);
    // Be specific about what they are removing.
    std::wstring      sQuestion         = CStringUtils::Format(rQuestion, doc.m_path.c_str());

    TASKDIALOGCONFIG  tdc               = {sizeof(TASKDIALOGCONFIG)};
    TASKDIALOG_BUTTON aCustomButtons[2] = {};
    int               bi                = 0;
    aCustomButtons[bi].nButtonID        = 100;
    aCustomButtons[bi++].pszButtonText  = rKeep;
    aCustomButtons[bi].nButtonID        = 101;
    aCustomButtons[bi].pszButtonText    = rClose;
    tdc.pButtons                        = aCustomButtons;
    tdc.cButtons                        = _countof(aCustomButtons);
    tdc.nDefaultButton                  = 100;

    tdc.hwndParent                      = *this;
    tdc.hInstance                       = g_hRes;
    tdc.dwFlags                         = TDF_USE_COMMAND_LINKS | TDF_POSITION_RELATIVE_TO_WINDOW | TDF_SIZE_TO_CONTENT | TDF_ALLOW_DIALOG_CANCELLATION;
    tdc.pszWindowTitle                  = MAKEINTRESOURCE(IDS_APP_TITLE);
    tdc.pszMainIcon                     = TD_INFORMATION_ICON;
    tdc.pszMainInstruction              = rTitle;
    tdc.pszContent                      = sQuestion.c_str();
    int     nClickedBtn                 = 0;
    auto    bc                          = UnblockUI();
    HRESULT hr                          = TaskDialogIndirect(&tdc, &nClickedBtn, nullptr, nullptr);
    ReBlockUI(bc);
    if (CAppUtils::FailedShowMessage(hr))
        nClickedBtn = 0;
    bool bKeep = true;
    if (nClickedBtn == 101)
        bKeep = false;
    return bKeep;
}

bool CMainWindow::AskToRemoveReadOnlyAttribute()
{
    ResString rTitle(g_hRes, IDS_FILEISREADONLY);
    ResString rQuestion(g_hRes, IDS_FILEMAKEWRITABLEASK);
    auto      rEditFile = LoadResourceWString(g_hRes, IDS_EDITFILE);
    auto      rCancel   = LoadResourceWString(g_hRes, IDS_CANCEL);
    // We remove the short cut accelerators from these buttons because this
    // dialog pops up automatically and it's too easy to be typing into the editor
    // when that happens and accidentally acknowledge a button.
    SearchRemoveAll(rEditFile, L"&");
    SearchRemoveAll(rCancel, L"&");

    TASKDIALOGCONFIG  tdc               = {sizeof(TASKDIALOGCONFIG)};
    TASKDIALOG_BUTTON aCustomButtons[2] = {};
    aCustomButtons[0].nButtonID         = 101;
    aCustomButtons[0].pszButtonText     = rEditFile.c_str();
    aCustomButtons[1].nButtonID         = 100;
    aCustomButtons[1].pszButtonText     = rCancel.c_str();
    tdc.pButtons                        = aCustomButtons;
    tdc.cButtons                        = _countof(aCustomButtons);
    assert(tdc.cButtons <= _countof(aCustomButtons));
    tdc.nDefaultButton     = 100; // Default to cancel

    tdc.hwndParent         = *this;
    tdc.hInstance          = g_hRes;
    tdc.dwFlags            = TDF_POSITION_RELATIVE_TO_WINDOW | TDF_SIZE_TO_CONTENT | TDF_ALLOW_DIALOG_CANCELLATION;
    tdc.pszWindowTitle     = MAKEINTRESOURCE(IDS_APP_TITLE);
    tdc.pszMainIcon        = TD_WARNING_ICON;
    tdc.pszMainInstruction = rTitle;
    tdc.pszContent         = rQuestion;
    int     nClickedBtn    = 0;
    auto    bc             = UnblockUI();
    HRESULT hr             = TaskDialogIndirect(&tdc, &nClickedBtn, nullptr, nullptr);
    ReBlockUI(bc);
    if (CAppUtils::FailedShowMessage(hr))
        nClickedBtn = 0;
    bool bRemoveReadOnlyAttribute = (nClickedBtn == 101);
    return bRemoveReadOnlyAttribute;
}

// Returns true if file exists or was created.
bool CMainWindow::AskToCreateNonExistingFile(const std::wstring& path)
{
    ResString         rTitle(g_hRes, IDS_FILE_DOESNT_EXIST);
    ResString         rQuestion(g_hRes, IDS_FILE_ASK_TO_CREATE);
    ResString         rCreate(g_hRes, IDS_FILE_CREATE);
    ResString         rCancel(g_hRes, IDS_FILE_CREATE_CANCEL);
    // Show exactly what we are creating.
    std::wstring      sQuestion         = CStringUtils::Format(rQuestion, path.c_str());

    TASKDIALOGCONFIG  tdc               = {sizeof(TASKDIALOGCONFIG)};
    TASKDIALOG_BUTTON aCustomButtons[2] = {};
    int               bi                = 0;
    aCustomButtons[bi].nButtonID        = 101;
    aCustomButtons[bi++].pszButtonText  = rCreate;
    aCustomButtons[bi].nButtonID        = 100;
    aCustomButtons[bi++].pszButtonText  = rCancel;
    tdc.pButtons                        = aCustomButtons;
    tdc.cButtons                        = bi;
    assert(tdc.cButtons <= _countof(aCustomButtons));
    tdc.nDefaultButton     = 101;

    tdc.hwndParent         = *this;
    tdc.hInstance          = g_hRes;
    tdc.dwFlags            = TDF_USE_COMMAND_LINKS | TDF_POSITION_RELATIVE_TO_WINDOW | TDF_SIZE_TO_CONTENT | TDF_ALLOW_DIALOG_CANCELLATION;
    tdc.pszWindowTitle     = MAKEINTRESOURCE(IDS_APP_TITLE);
    tdc.pszMainIcon        = TD_INFORMATION_ICON;
    tdc.pszMainInstruction = rTitle;
    tdc.pszContent         = sQuestion.c_str();
    int     nClickedBtn    = 0;
    auto    bc             = UnblockUI();
    HRESULT hr             = TaskDialogIndirect(&tdc, &nClickedBtn, nullptr, nullptr);
    ReBlockUI(bc);
    if (CAppUtils::FailedShowMessage(hr))
        nClickedBtn = 0;
    bool bCreate = (nClickedBtn == 101);
    return bCreate;
}

bool CMainWindow::ReloadTab(int tab, int encoding, bool dueToOutsideChanges)
{
    auto docID = m_tabBar.GetIDFromIndex(tab);
    if (!docID.IsValid()) // No such tab.
        return false;
    if (!m_docManager.HasDocumentID(docID)) // No such document
        return false;
    bool  bReloadCurrentTab = (tab == m_tabBar.GetCurrentTabIndex());
    auto& doc               = m_docManager.GetModDocumentFromID(docID);
    // if encoding is set to default, use the current encoding
    if (encoding == -1)
        encoding = doc.m_encoding;

    CScintillaWnd* editor = bReloadCurrentTab ? &m_editor : &m_scratchEditor;
    if (dueToOutsideChanges)
    {
        ResponseToOutsideModifiedFile response = AskToReloadOutsideModifiedFile(doc);

        // Responses: Cancel, Save and Reload, Reload

        if (response == ResponseToOutsideModifiedFile::Reload) // Reload
        {
            // Fall through to reload
        }
        // Save if asked to. Assume we won't have asked them to save if
        // the file isn't dirty or it wasn't appropriate to save.
        else if (response == ResponseToOutsideModifiedFile::KeepOurChanges) // Save
        {
            return SaveDoc(docID, false, true);
        }
        else // Cancel or failed to ask
        {
            // Cancelling does not accept a new disk revision. Otherwise the next
            // automatic save could overwrite the copy the user just declined to reload.
            doc.m_bNeedsSaving = true;
            UpdateTab(docID);
            return false;
        }
    }
    else if (doc.m_bIsDirty || doc.m_bNeedsSaving)
    {
        if (!AskToReload(doc)) // User doesn't want to reload.
            return false;
    }

    if (!bReloadCurrentTab)
        editor->Scintilla().SetDocPointer(doc.m_document);

    const auto previous = doc.m_document;
    CDocument docReload = m_docManager.LoadFile(*this, doc.m_path, encoding, false);
    if (!docReload.m_document) return false;
    if (!m_docManager.HasDocumentID(docID) || doc.m_document != previous)
    {
        editor->Scintilla().ReleaseDocument(docReload.m_document);
        return false;
    }
    if (bReloadCurrentTab)
    {
        editor->SaveCurrentPos(doc.m_position);
        ClearGitOverlay();
    }
    doc.m_position.m_undoData = {};
    editor->Scintilla().SetDocPointer(docReload.m_document);
    editor->Scintilla().ReleaseDocument(previous);

    docReload.m_position          = doc.m_position;
    docReload.m_bIsWriteProtected = doc.m_bIsWriteProtected;
    docReload.m_saveCallback      = doc.m_saveCallback;
    auto lang                     = doc.GetLanguage();
    doc                           = docReload;
    editor->SetupLexerForLang(lang);
    doc.SetLanguage(lang);
    editor->RestoreCurrentPos(docReload.m_position);
    editor->Scintilla().SetReadOnly(doc.m_bIsReadonly || doc.m_bIsWriteProtected);
    editor->EnableChangeHistory();
    CEditorConfigHandler::Instance().ApplySettingsForPath(doc.m_path, editor, doc, false);
    RefreshAnnotations();

    TBHDR tbHdr        = {};
    tbHdr.hdr.hwndFrom = *this;
    tbHdr.hdr.code     = TCN_RELOAD;
    tbHdr.hdr.idFrom   = tab;
    tbHdr.tabOrigin    = tab;
    CCommandHandler::Instance().TabNotify(&tbHdr);
    CCommandHandler::Instance().OnStylesSet();

    if (bReloadCurrentTab)
        UpdateStatusBar(true);
    UpdateTab(docID);
    if (bReloadCurrentTab)
    {
        editor->Scintilla().SetSavePoint();
        editor->EnableChangeHistory();
    }
    // refresh the file tree
    m_fileTree.SetPath(m_fileTree.GetPath(), !dueToOutsideChanges);
    ForgetDraft(docID);

    return true;
}

// Return true if requested to removed document.
bool CMainWindow::HandleOutsideDeletedFile(int tab)
{
    assert(tab == m_tabBar.GetCurrentTabIndex());
    auto  docID = m_tabBar.GetIDFromIndex(tab);
    auto& doc   = m_docManager.GetModDocumentFromID(docID);
    // file was removed. Options are:
    // * keep the file open
    // * close the tab
    if (!AskAboutOutsideDeletedFile(doc))
    {
        // User wishes to close the tab.
        CloseTab(tab);
        return true;
    }

    // Retain the old stamp until a manual save confirms re-creation.
    doc.m_bNeedsSaving = true;
    UpdateTab(docID);
    return false;
}

void CMainWindow::CheckForOutsideChanges()
{
    if (m_checkingOutsideChanges || m_closing || m_saving || !IsWindowEnabled(*this))
        return;
    m_checkingOutsideChanges = true;
    OnOutOfScope(m_checkingOutsideChanges = false;);
    bool bChangedTab = false;
    const auto activeId = m_tabBar.GetCurrentTabId();
    const int activeTab = m_tabBar.GetCurrentTabIndex();
    {
        responseToOutsideModifiedFileDoAll = FALSE;
        doModifiedAll                      = true;
        OnOutOfScope(
            responseToOutsideModifiedFileDoAll = FALSE;
            doModifiedAll                      = false;);
        for (int i = 0; i < m_tabBar.GetItemCount(); ++i)
        {
            auto docID = m_tabBar.GetIDFromIndex(i);
            OnOutOfScope(if (!m_docManager.HasDocumentID(docID)) --i;);
            auto ds    = m_docManager.HasFileChanged(docID);
            if (ds == DocModifiedState::Modified || ds == DocModifiedState::Removed)
            {
                const auto& doc = m_docManager.GetDocumentFromID(docID);
                if (!doc.m_bTailing)
                {
                    if ((ds != DocModifiedState::Removed) && !doc.m_bIsDirty && !doc.m_bNeedsSaving && CIniSettings::Instance().GetInt64(L"View", L"autorefreshifnotmodified", 1))
                    {
                        ReloadTab(i, -1, true);
                    }
                    else
                    {
                        m_tabBar.ActivateAt(i);
                        if (i != activeTab)
                            bChangedTab = true;
                    }
                }
            }
        }
    }

    if (bChangedTab && m_docManager.HasDocumentID(activeId))
        m_tabBar.ActivateAt(m_tabBar.GetIndexFromID(activeId));
}
