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
#include "WindowsRevision.h"
#include "Whitespace.h"
#include "SchemeEditor.h"
#include "Review/Editor.h"
#include "Review/Scanner.h"
#include "RevPad.h"
#include "RevPadUI.h"
#include "AboutDlg.h"
#include "SettingsDlg.h"
#include "StringUtils.h"
#include "UnicodeUtils.h"
#include "UndoText.h"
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

bool CMainWindow::SnapshotDraft(DocID id)
{
    if (!m_docManager.HasDocumentID(id))
        return true;
    const auto& doc = m_docManager.GetDocumentFromID(id);
    auto& sci = m_scratchEditor.Scintilla();
    auto previous = sci.DocPointer();
    if (previous)
        sci.AddRefDocument(previous);
    sci.SetDocPointer(doc.m_document);
    OnOutOfScope(
        sci.SetDocPointer(previous);
        if (previous) sci.ReleaseDocument(previous););
    const auto length = sci.Length();
    if ((!doc.m_bIsDirty && !doc.m_bNeedsSaving) || (!length && doc.m_path.empty() && !doc.m_bNeedsSaving))
    {
        auto draft = m_drafts.find(id);
        return draft == m_drafts.end() || !draft->second || draft->second->Remove();
    }
    auto& draft = m_drafts[id];
    if (!draft)
        draft = DraftFile::Create(!doc.m_path.empty());
    if (!draft)
        return false;
    DraftOrigin origin;
    origin.path = doc.m_path.empty() ? draft->detachedPath : doc.m_path;
    origin.writeTime = doc.m_lastWriteTime;
    origin.digest = doc.m_diskDigest;
    origin.encoding = doc.m_encoding;
    origin.encodingSaving = doc.m_encodingSaving;
    origin.eol = static_cast<int>(doc.m_format);
    origin.bom = doc.m_bHasBOM;
    origin.bomSaving = doc.m_bHasBOMSaving;
    origin.detached = doc.m_bDoSaveAs || !draft->detachedPath.empty();
    if (!length)
        return draft->Write({}, origin);
    auto bytes = static_cast<const char*>(sci.RangePointer(0, length));
    return bytes && draft->Write({bytes, static_cast<size_t>(length)}, origin);
}

bool CMainWindow::ForgetDraft(DocID id)
{
    auto draft = m_drafts.find(id);
    if (draft != m_drafts.end())
    {
        if (draft->second && !draft->second->Remove())
        {
            MessageBoxW(*this, L"Could not remove the recovery copy. The tab will stay open so you can retry.",
                        L"RevPad recovery", MB_ICONWARNING);
            return false;
        }
        m_drafts.erase(draft);
    }
    m_pendingDrafts.erase(id);
    return true;
}

void CMainWindow::RestoreDrafts()
{
    namespace fs = std::filesystem;
    std::error_code ec;
    for (fs::directory_iterator it(DraftFile::Directory(), ec), end; !ec && it != end; it.increment(ec))
    {
        const auto path = it->path();
        if (path.extension() != L".txt" && path.extension() != L".named")
            continue;
        auto draft = DraftFile::Claim(path);
        std::string bytes;
        DraftOrigin origin;
        if (!draft || !draft->Read(bytes, origin))
            continue;
        bool attached = false;
        WIN32_FILE_ATTRIBUTE_DATA disk{};
        if (!origin.path.empty() && !origin.detached && !origin.digest.empty() &&
            GetFileAttributesExW(origin.path.c_str(), GetFileExInfoStandard, &disk) &&
            !(disk.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_READONLY)) &&
            CompareFileTime(&origin.writeTime, &disk.ftLastWriteTime) == 0)
        {
            const bool alreadyOpen = m_docManager.GetIdForPath(origin.path).IsValid();
            const int tab = OpenFile(origin.path.c_str(), OpenFlags::IgnoreIfMissing);
            if (tab >= 0 && tab == m_tabBar.GetCurrentTabIndex())
            {
                const auto& original = m_docManager.GetDocumentFromID(m_tabBar.GetIDFromIndex(tab));
                attached = original.m_diskDigest == origin.digest && !original.m_bIsDirty &&
                           !original.m_bNeedsSaving && !original.m_bIsReadonly && !original.m_bIsWriteProtected &&
                           CompareFileTime(&original.m_lastWriteTime, &origin.writeTime) == 0 &&
                           (!alreadyOpen || WindowsFile::checkRevision(origin.path, origin.digest) == ERROR_SUCCESS);
            }
        }
        if (!attached)
        {
            const auto previous = m_tabBar.GetCurrentTabId();
            OpenNewTab();
            if (m_tabBar.GetCurrentTabId() == previous) continue;
        }
        auto id = m_tabBar.GetCurrentTabId();
        if (!m_docManager.HasDocumentID(id)) continue;
        auto& doc = m_docManager.GetModDocumentFromID(id);
        auto& sci = m_editor.Scintilla();
        if (!origin.path.empty())
        {
            doc.m_format = static_cast<EOLFormat>(origin.eol);
            doc.m_encoding = origin.encoding;
            doc.m_encodingSaving = origin.encodingSaving;
            doc.m_bHasBOM = origin.bom;
            doc.m_bHasBOMSaving = origin.bomSaving;
            m_editor.SetEOLType(toEolMode(doc.m_format));
            if (!attached)
            {
                draft->detachedPath = origin.path;
                auto title = L"Recovered - " + fs::path(origin.path).filename().wstring();
                m_tabBar.SetCurrentTitle(title.c_str());
                doc.SetLanguage(CLexStyles::Instance().GetLanguageForPath(origin.path));
                m_editor.SetupLexerForLang(doc.GetLanguage());
            }
        }
        m_drafts[id] = std::move(draft);
        sci.SetTargetStart(0);
        sci.SetTargetEnd(sci.Length());
        sci.ReplaceTarget(bytes.size(), bytes.data());
        sci.GotoPos(0);
        doc.m_bNeedsSaving = true;
        doc.m_bIsDirty = true;
        UpdateTab(id);
        m_pendingDrafts.erase(id);
    }
}

void CMainWindow::OpenNewTab()
{
    OnOutOfScope(
        m_insertionIndex = -1;);

    m_tabBar.SelectChanging(-1);

    CDocument doc;
    doc.m_document = m_editor.Scintilla().CreateDocument(0, Scintilla::DocumentOption::Default);
    doc.m_bHasBOM  = CIniSettings::Instance().GetInt64(L"Defaults", L"encodingnewbom", 0) != 0;
    doc.m_encoding = static_cast<UINT>(CIniSettings::Instance().GetInt64(L"Defaults", L"encodingnew", GetACP()));
    doc.m_format   = static_cast<EOLFormat>(CIniSettings::Instance().GetInt64(L"Defaults", L"lineendingnew", static_cast<int>(EOLFormat::Win_Format)));
    auto eolMode   = toEolMode(doc.m_format);
    m_editor.SetEOLType(eolMode);

    doc.SetLanguage("Text");
    std::wstring tabName = GetNewTabName();
    int          index   = -1;
    if (m_insertionIndex >= 0)
    {
        index            = m_tabBar.InsertAfter(m_insertionIndex, tabName.c_str());
        m_insertionIndex = -1;
    }
    else
        index = m_tabBar.InsertAtEnd(tabName.c_str());
    auto docID = m_tabBar.GetIDFromIndex(index);
    m_docManager.AddDocumentAtEnd(doc, docID);
    CCommandHandler::Instance().OnDocumentOpen(docID);

    m_tabBar.SelectChange(index);
    // m_editor.GotoLine(0);
}

void CMainWindow::AutoSaveCurrentTab()
{
    if (m_saving || m_closing || m_checkingOutsideChanges || m_bIgnoreFileChanges || !IsWindowEnabled(*this) ||
        !CIniSettings::Instance().GetInt64(L"View", L"autosave", 0))
        return;
    const auto id = m_tabBar.GetCurrentTabId();
    if (!m_docManager.HasDocumentID(id)) return;
    const auto& doc = m_docManager.GetDocumentFromID(id);
    if ((doc.m_bIsDirty || doc.m_bNeedsSaving) && doc.m_document == m_editor.Scintilla().DocPointer() &&
        !doc.m_path.empty() && !doc.m_bDoSaveAs && !doc.m_bTailing &&
        m_docManager.HasFileChanged(id) == DocModifiedState::Unmodified)
        SaveDoc(id);
}

void CMainWindow::HandleTabChanging(const NMHDR& /*nmhdr*/)
{
    // document is about to be deactivated
    AutoSaveCurrentTab();
    auto docID = m_tabBar.GetCurrentTabId();
    if (m_docManager.HasDocumentID(docID))
    {
        m_editor.MatchBraces(BraceMatch::Clear);
        auto& doc = m_docManager.GetModDocumentFromID(docID);
        if (m_editor.Scintilla().DocPointer() == doc.m_document)
            m_editor.SaveCurrentPos(doc.m_position);
    }
}

void CMainWindow::HandleTabChange(const NMHDR& /*nmhdr*/)
{
    int  curTab = m_tabBar.GetCurrentTabIndex();
    // document got activated
    auto docID  = m_tabBar.GetCurrentTabId();
    // Can't do much if no document for this tab.
    if (!m_docManager.HasDocumentID(docID))
        return;

    auto& doc = m_docManager.GetModDocumentFromID(docID);
    m_editor.Scintilla().SetDocPointer(doc.m_document);
    ClearGitOverlay();
    m_editor.SetEOLType(toEolMode(doc.m_format));
    m_editor.SetupLexerForLang(doc.GetLanguage());
    if (IsSchemeDocument()) SetTimer(*this, TIMER_SCHEME_COLOUR, 140, nullptr);
    m_editor.RestoreCurrentPos(doc.m_position);
    doc.m_position.m_undoData = {};
    m_editor.SetTabSettings(doc.m_tabSpace);
    m_editor.SetReadDirection(doc.m_readDir);
    RefreshAnnotations();
    Review::paintNotes(m_editor.Scintilla(), m_review, doc.m_path);
    CEditorConfigHandler::Instance().ApplySettingsForPath(doc.m_path, &m_editor, doc, true);
    CCommandHandler::Instance().OnStylesSet();
    g_pFramework->InvalidateUICommand(cmdUseTabs, UI_INVALIDATIONS_PROPERTY, &UI_PKEY_BooleanValue);
    m_editor.MarkSelectedWord(true, false);
    m_editor.MarkBookmarksInScrollbar();
    UpdateCaptionBar();
    SetFocus(m_editor);
    m_editor.Scintilla().GrabFocus();
    UpdateStatusBar(true);

    if (IsWindows10OrGreater() && CIniSettings::Instance().GetInt64(L"View", L"CaptionColorFollowsTabColor", 0) != 0)
    {
        auto clr = GetColorForDocument(docID);
        if (clr != 0 && !CTheme::Instance().IsHighContrastMode())
        {
            clr = CTheme::Instance().GetDarkColor(clr);
#ifdef DWMWA_COLOR_DEFAULT
#    if NTDDI_VERSION >= 0x0A00000B
            DwmSetWindowAttribute(*this, DWMWA_CAPTION_COLOR, &clr, sizeof(clr));
            DwmSetWindowAttribute(*this, DWMWA_BORDER_COLOR, &clr, sizeof(clr));
#    endif
#endif
        }
    }

    if (!m_bIgnoreFileChanges && !m_closing && !m_saving && !doc.m_bTailing)
    {
        auto ds = m_docManager.HasFileChanged(docID);
        if (ds == DocModifiedState::Modified)
        {
            ReloadTab(curTab, -1, true);
        }
        else if (ds == DocModifiedState::Removed)
        {
            HandleOutsideDeletedFile(curTab);
        }
    }
}

void CMainWindow::HandleTabDelete(const TBHDR& tbHdr)
{
    int tabToDelete = tbHdr.tabOrigin;
    // Close tab will take care of activating any next tab.
    CloseTab(tabToDelete);
}

int CMainWindow::OpenFile(const std::wstring& file, unsigned int openFlags)
{
    if (!IsWindowEnabled(*this) || m_saving || m_closing) return -1;
    int  index                 = -1;
    bool bAddToMRU             = (openFlags & OpenFlags::AddToMRU) != 0;
    bool bAskToCreateIfMissing = (openFlags & OpenFlags::AskToCreateIfMissing) != 0;
    bool bCreateIfMissing      = (openFlags & OpenFlags::CreateIfMissing) != 0;
    bool bNewIfMissing         = (openFlags & OpenFlags::NewIfMissing) != 0;
    bool bIgnoreIfMissing      = (openFlags & OpenFlags::IgnoreIfMissing) != 0;
    bool bOpenIntoActiveTab    = (openFlags & OpenFlags::OpenIntoActiveTab) != 0;
    bool bCreateTabOnly        = (openFlags & OpenFlags::CreateTabOnly) != 0;

    auto createTab             = [&]() {
        auto      fileName = CPathUtils::GetFileName(file);
        CDocument doc;
        doc.m_document     = m_editor.Scintilla().CreateDocument(0, Scintilla::DocumentOption::Default);
        doc.m_bHasBOM      = CIniSettings::Instance().GetInt64(L"Defaults", L"encodingnewbom", 0) != 0;
        doc.m_encoding     = static_cast<UINT>(CIniSettings::Instance().GetInt64(L"Defaults", L"encodingnew", GetACP()));
        doc.m_bNeedsSaving = true;
        doc.m_bDoSaveAs    = true;
        doc.m_path         = file;
        auto lang          = CLexStyles::Instance().GetLanguageForPath(fileName);
        if (lang.empty())
            lang = "Text";
        doc.SetLanguage(lang);
        index      = m_tabBar.InsertAtEnd(fileName.c_str());
        auto docID = m_tabBar.GetIDFromIndex(index);
        m_docManager.AddDocumentAtEnd(doc, docID);
        UpdateTab(docID);
        UpdateStatusBar(true);
        m_tabBar.ActivateAt(index);
        CCommandHandler::Instance().OnDocumentOpen(docID);

        return index;
    };

    if (bCreateTabOnly)
        return createTab();

    if (PathIsDirectory(file.c_str()))
    {
        OpenWorkspaceFolder(file);
        ShowFileTree(true);
        if (bAddToMRU)
            CMRU::Instance().AddPath(file);
        return -1; // Opening a workspace does not create a document tab.
    }

    int          encoding = -1;
    std::wstring filepath = CPathUtils::GetLongPathname(file);
    if (_wcsicmp(CIniSettings::Instance().GetIniPath().c_str(), filepath.c_str()) == 0)
    {
        CIniSettings::Instance().Save();
    }
    auto id = m_docManager.GetIdForPath(filepath);
    if (id.IsValid())
    {
        index = m_tabBar.GetIndexFromID(id);
        if (bAddToMRU)
            CMRU::Instance().AddPath(filepath);
        // document already open.
        if (IsWindowEnabled(*this) && m_tabBar.GetCurrentTabIndex() != index)
        {
            // only activate the new doc tab if the main window is enabled:
            // if it's disabled, a modal dialog is shown
            // (e.g., the handle-outside-modifications confirmation dialog)
            // and we then must not change the active tab.
            m_tabBar.ActivateAt(index);
        }
    }
    else
    {
        bool createIfMissing = bCreateIfMissing;

        // Note PathFileExists returns true for existing folders,
        // not just files.
        if (!PathFileExists(file.c_str()))
        {
            if (bAskToCreateIfMissing)
            {
                if (!AskToCreateNonExistingFile(file))
                    return -1;
                createIfMissing = true;
            }
            if (bIgnoreIfMissing)
                return -1;
            if (bNewIfMissing)
                return createTab();
        }

        CDocument doc = m_docManager.LoadFile(*this, filepath, encoding, createIfMissing);
        if (doc.m_document)
        {
            DocID activeTabId;
            if (bOpenIntoActiveTab)
            {
                activeTabId           = m_tabBar.GetCurrentTabId();
                const auto& activeDoc = m_docManager.GetDocumentFromID(activeTabId);
                if (!activeDoc.m_bIsDirty && !activeDoc.m_bNeedsSaving)
                    m_docManager.RemoveDocument(activeTabId);
                else
                    activeTabId = DocID();
            }
            if (!activeTabId.IsValid())
            {
                // check if the only tab is empty and if it is, remove it
                auto docID = m_tabBar.GetCurrentTabId();
                if (docID.IsValid())
                {
                    const auto& existDoc = m_docManager.GetDocumentFromID(docID);
                    if (existDoc.m_path.empty() && (m_editor.Scintilla().Length() == 0) && (m_editor.Scintilla().CanUndo() == 0))
                    {
                        auto curTabIndex = m_tabBar.GetCurrentTabIndex();
                        CCommandHandler::Instance().OnDocumentClose(docID);
                        m_insertionIndex = curTabIndex;
                        m_tabBar.DeleteItemAt(m_insertionIndex);
                        if (m_insertionIndex)
                            --m_insertionIndex;
                        // Prefer to remove the document after the tab has gone as it supports it
                        // and deletion causes events that may expect it to be there.
                        m_docManager.RemoveDocument(docID);
                    }
                }
            }
            if (bAddToMRU)
                CMRU::Instance().AddPath(filepath);
            std::wstring sFileName = CPathUtils::GetFileName(filepath);
            if (!activeTabId.IsValid())
            {
                if (m_insertionIndex >= 0)
                    index = m_tabBar.InsertAfter(m_insertionIndex, sFileName.c_str());
                else
                    index = m_tabBar.InsertAtEnd(sFileName.c_str());
                id = m_tabBar.GetIDFromIndex(index);
            }
            else
            {
                index = m_tabBar.GetCurrentTabIndex();
                m_tabBar.SetCurrentTabId(activeTabId);
                id = activeTabId;
                m_tabBar.SetCurrentTitle(sFileName.c_str());
            }
            doc.SetLanguage(CLexStyles::Instance().GetLanguageForDocument(doc, m_scratchEditor));

            // check if the file is special, i.e. if we need to do something
            // when the file is saved
            auto sExt = CStringUtils::to_lower(CPathUtils::GetFileExtension(doc.m_path));
            if (sExt == L"bpj" || sExt == L"bpv")
            {
                doc.m_saveCallback = [this]() { CCommandHandler::Instance().InsertPlugins(this); };
            }
            else if (sExt == L"ini")
            {
                if (doc.m_path == CIniSettings::Instance().GetIniPath())
                {
                    doc.m_saveCallback = []() { CIniSettings::Instance().Reload(); };
                }
            }
            else if (sExt == L"bplex")
            {
                doc.m_saveCallback = []() { CLexStyles::Instance().Reload(); };
            }

            m_docManager.AddDocumentAtEnd(doc, id);
            doc = m_docManager.GetDocumentFromID(id);

            const bool resize = m_fileTree.GetPath().empty() && !doc.m_path.empty();
            m_tabBar.ActivateAt(index);
            if (resize) ResizeChildWindows();
            if (m_tabBar.GetCurrentTabId() == id && m_editor.Scintilla().DocPointer() == doc.m_document)
                CEditorConfigHandler::Instance().ApplySettingsForPath(doc.m_path, &m_editor, m_docManager.GetModDocumentFromID(id), false);
            InvalidateRect(m_tabBar, nullptr, FALSE);

            if (bAddToMRU)
                SHAddToRecentDocs(SHARD_PATHW, filepath.c_str());
            if (m_fileTree.GetPath().empty() && m_fileTree.TracksDocuments())
            {
                m_fileTree.SetPath(CPathUtils::GetParentDirectory(filepath), false);
                ResizeChildWindows();
            }
            UpdateTab(id);
            m_gitRefreshNeeded = true;
            CCommandHandler::Instance().OnDocumentOpen(id);
        }
        else
        {
            CMRU::Instance().RemovePath(filepath, false);
        }
        m_editor.EnableChangeHistory();
    }
    m_insertionIndex = -1;
    return index;
}

// TODO: consider continuing merging process,
// how to merge with OpenFileAs with OpenFile
bool CMainWindow::OpenFileAs(const std::wstring& tempPath, const std::wstring& realpath, bool bModified)
{
    // If we can't open it, not much we can do.
    m_bIgnoreFileChanges = true;
    OnOutOfScope(m_bIgnoreFileChanges = false;)
    if (OpenFile(tempPath, 0) < 0)
        return false;

    std::wstring filepath = CPathUtils::GetLongPathname(tempPath);

    // Get the id for the document we just loaded,
    // it'll currently have a temporary name.
    auto         docID    = m_docManager.GetIdForPath(filepath);
    if (!docID.IsValid())
        return false;
    auto& doc = m_docManager.GetModDocumentFromID(docID);
    doc.m_path            = CPathUtils::GetLongPathname(realpath);
    doc.m_diskDigest.clear();
    doc.m_bIsDirty        = bModified;
    doc.m_bNeedsSaving    = bModified;
    m_docManager.UpdateFileTime(doc, true);
    std::wstring sFileName = CPathUtils::GetFileName(doc.m_path);
    const auto&  lang      = CLexStyles::Instance().GetLanguageForDocument(doc, m_scratchEditor);
    m_editor.Scintilla().SetReadOnly(doc.m_bIsReadonly || doc.m_bIsWriteProtected);
    m_editor.SetupLexerForLang(lang);
    doc.SetLanguage(lang);
    UpdateTab(docID);
    RefreshAnnotations();
    if (sFileName.empty())
        m_tabBar.SetCurrentTitle(GetNewTabName().c_str());
    else
        m_tabBar.SetCurrentTitle(sFileName.c_str());
    UpdateCaptionBar();
    UpdateStatusBar(true);

    return true;
}

// Called when the user drops a selection of files (or a folder!) onto
// BowPad's main window. The response is to try to load all those files.
// Note: this function is also called from clipboard functions, so we must
// not call DragFinish() on the hDrop object here!
void CMainWindow::HandleDropFiles(HDROP hDrop, bool externalDrop)
{
    if (!hDrop)
        return;
    int                       filesDropped = DragQueryFile(hDrop, 0xffffffff, nullptr, 0);
    std::vector<std::wstring> files;
    for (int i = 0; i < filesDropped; ++i)
    {
        UINT len     = DragQueryFile(hDrop, i, nullptr, 0);
        auto pathBuf = std::make_unique<wchar_t[]>(len + 2LL);
        DragQueryFile(hDrop, i, pathBuf.get(), len + 1);
        files.push_back(pathBuf.get());
    }

    if (externalDrop && std::any_of(files.begin(), files.end(), [](const auto& path) {
            return PathIsDirectoryW(path.c_str());
        }))
    {
        for (const auto& entry : files)
        {
            if (PathIsDirectoryW(entry.c_str()))
            {
                CMRU::Instance().AddPath(entry);
                OpenWorkspaceFolder(entry);
            }
            else
                OpenFile(entry, OpenFlags::AddToMRU);
        }
        ShowFileTree(true);
        return;
    }

    if (files.size() == 1)
    {
        if (CPathUtils::GetFileExtension(files[0]) == L"bplex")
        {
            // ask whether to install or open the file
            ResString        rTitle(g_hRes, IDS_IMPORTBPLEX_TITLE);
            ResString        rQuestion(g_hRes, IDS_IMPORTBPLEX_QUESTION);
            ResString        rImport(g_hRes, IDS_IMPORTBPLEX_IMPORT);
            ResString        rOpen(g_hRes, IDS_IMPORTBPLEX_OPEN);
            std::wstring     sQuestion          = CStringUtils::Format(rQuestion, CPathUtils::GetFileName(files[0]).c_str());

            TASKDIALOGCONFIG tdc                = {sizeof(TASKDIALOGCONFIG)};
            tdc.dwFlags                         = TDF_USE_COMMAND_LINKS | TDF_POSITION_RELATIVE_TO_WINDOW | TDF_SIZE_TO_CONTENT | TDF_ALLOW_DIALOG_CANCELLATION;
            TASKDIALOG_BUTTON aCustomButtons[2] = {};
            aCustomButtons[0].nButtonID         = 100;
            aCustomButtons[0].pszButtonText     = rImport;
            aCustomButtons[1].nButtonID         = 101;
            aCustomButtons[1].pszButtonText     = rOpen;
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
            int     nClickedBtn    = 0;
            HRESULT hr             = TaskDialogIndirect(&tdc, &nClickedBtn, nullptr, nullptr);
            if (CAppUtils::FailedShowMessage(hr))
                nClickedBtn = 0;
            if (nClickedBtn == 100)
            {
                // import the file
                CopyFile(files[0].c_str(), (CAppUtils::GetDataPath() + L"\\" + CPathUtils::GetFileName(files[0])).c_str(), FALSE);
                return;
            }
        }
    }

    BlockAllUIUpdates(true);
    OnOutOfScope(BlockAllUIUpdates(false););

    ShowProgressCtrl(static_cast<UINT>(CIniSettings::Instance().GetInt64(L"View", L"progressdelay", 1000)));
    OnOutOfScope(HideProgressCtrl());

    constexpr size_t maxFiles    = 100;
    int              fileCounter = 0;
    for (const auto& filename : files)
    {
        ++fileCounter;
        SetProgress(fileCounter, static_cast<DWORD>(files.size()));
        if (PathIsDirectory(filename.c_str()))
        {
            std::vector<std::wstring> recurseFiles;
            CDirFileEnum              enumerator(filename);
            bool                      bIsDir = false;
            std::wstring              path;
            // Collect no more than maxFiles + 1 files. + 1 so we know we have too many.
            while (enumerator.NextFile(path, &bIsDir, false))
            {
                if (!bIsDir)
                {
                    recurseFiles.push_back(std::move(path));
                    if (recurseFiles.size() > maxFiles)
                        break;
                }
            }
            if (recurseFiles.size() <= maxFiles)
            {
                std::sort(recurseFiles.begin(), recurseFiles.end(),
                          [](const std::wstring& lhs, const std::wstring& rhs) {
                              return CPathUtils::PathCompare(lhs, rhs) < 0;
                          });

                CMRU::Instance().AddPath(filename);
                for (const auto& f : recurseFiles)
                    OpenFile(f, 0);
            }
        }
        else
            OpenFile(filename, OpenFlags::AddToMRU);
    }
}

void CMainWindow::HandleCopyDataCommandLine(const COPYDATASTRUCT& cds)
{
    if (!cds.lpData || !cds.cbData || cds.cbData % sizeof(wchar_t))
        return;
    const auto text = static_cast<LPCWSTR>(cds.lpData);
    const auto length = cds.cbData / sizeof(wchar_t);
    if (text[length - 1] != L'\0' || wmemchr(text, L'\0', length - 1))
        return;
    CCmdLineParser parser(text);
    LPCTSTR        path = parser.GetVal(L"path");
    if (path)
    {
        if (PathIsDirectory(path))
        {
            if (!m_fileTree.GetPath().empty()) // File tree not empty: create a new empty tab first.
                OpenNewTab();
            CMRU::Instance().AddPath(path);
            OpenWorkspaceFolder(path);
            ShowFileTree(true);
        }
        else
        {
            auto         list      = GetFileListFromGlobPath(path);
            unsigned int openFlags = OpenFlags::AddToMRU;
            if (!parser.HasKey(L"newifmissing"))
                openFlags |= OpenFlags::AskToCreateIfMissing;
            else
                openFlags |= OpenFlags::NewIfMissing;
            for (const auto& p : list)
            {
                auto idx = OpenFile(p, openFlags);
                if (idx >= 0)
                {
                    if (parser.HasVal(L"waitMutex"))
                        m_docManager.RegisterWaiter(m_tabBar.GetIDFromIndex(idx), parser.GetVal(L"waitMutex"));
                    if (parser.HasVal(L"line"))
                    {
                        GoToLine(static_cast<size_t>(parser.GetLongLongVal(L"line") - 1));
                    }
                }
            }
        }
    }
    else
    {
        // find out if there are paths specified without the key/value pair syntax
        int      nArgs     = 0;

        LPCWSTR* szArgList = const_cast<LPCWSTR*>(CommandLineToArgvW(text, &nArgs));
        OnOutOfScope(LocalFree(szArgList););
        if (!szArgList)
            return;

        BlockAllUIUpdates(true);
        OnOutOfScope(BlockAllUIUpdates(false););
        int filesOpened = 0;
        // no need for a progress dialog here:
        // the command line is limited in size, so there can't be too many
        // filePaths passed here
        for (int i = 1; i < nArgs; i++)
        {
            if (szArgList[i][0] != '/')
            {
                if (PathIsDirectory(szArgList[i]))
                {
                    if (!m_fileTree.GetPath().empty()) // File tree not empty: create a new empty tab first.
                        OpenNewTab();
                    CMRU::Instance().AddPath(szArgList[i]);
                    OpenWorkspaceFolder(szArgList[i]);
                    ShowFileTree(true);
                }
                else
                {
                    auto         list      = GetFileListFromGlobPath(szArgList[i]);
                    unsigned int openFlags = OpenFlags::AddToMRU;
                    if (!parser.HasKey(L"newifmissing"))
                        openFlags |= OpenFlags::AskToCreateIfMissing;
                    else
                        openFlags |= OpenFlags::NewIfMissing;
                    for (const auto& p : list)
                    {
                        auto idx = OpenFile(p, openFlags);
                        if (idx >= 0)
                        {
                            ++filesOpened;
                            if (parser.HasVal(L"waitMutex"))
                                m_docManager.RegisterWaiter(m_tabBar.GetIDFromIndex(idx), parser.GetVal(L"waitMutex"));
                        }
                    }
                }
            }
        }

        if ((filesOpened == 1) && parser.HasVal(L"line"))
        {
            GoToLine(static_cast<size_t>(parser.GetLongLongVal(L"line") - 1));
        }
    }
}

// The sender closes its tab only after the receiver accepts the transfer.
bool CMainWindow::HandleCopyDataMoveTab(const COPYDATASTRUCT& cds)
{
    if (!cds.lpData || !cds.cbData || cds.cbData % sizeof(wchar_t))
        return false;
    std::wstring payload(static_cast<const wchar_t*>(cds.lpData), cds.cbData / sizeof(wchar_t));
    if (payload.find(L'\0') != std::wstring::npos)
        return false;
    std::wistringstream input(std::move(payload));
    std::wstring realPath, tempPath, modified;
    if (!std::getline(input, realPath, L'*') || !std::getline(input, tempPath, L'*') ||
        !std::getline(input, modified, L'*') || (modified != L"0" && modified != L"1") ||
        tempPath.empty() || (!realPath.empty() && !CPathUtils::PathCompare(realPath, tempPath)))
        return false;
    int encoding, saving;
    bool bom, savingBom;
    FILETIME stamp{};
    input >> std::noskipws;
    auto field = [&](auto& value) { return (input >> value) && input.get() == L'*'; };
    std::wstring content, digest;
    if (!field(encoding) || !field(saving) || !field(bom) || !field(savingBom) ||
        !field(stamp.dwHighDateTime) || !field(stamp.dwLowDateTime) ||
        !std::getline(input, digest, L'*') || (!digest.empty() && digest.size() != 64) ||
        digest.find_first_not_of(L"0123456789abcdef") != digest.npos || !std::getline(input, content, L'*'))
        return false;
    auto pos = readTabState(input, UndoText::decode);
    if (!pos)
        return false;

    const bool dirty = modified == L"1";
    if (!realPath.empty())
    {
        const auto docID = m_docManager.GetIdForPath(realPath);
        if (docID.IsValid())
        {
            // Switching to the existing tab would discard the sender's edits.
            if (dirty)
                return false;
            m_tabBar.ActivateAt(m_tabBar.GetIndexFromID(docID));
            return true;
        }
    }
    if (!OpenFileAs(tempPath, realPath, dirty))
        return false;
    auto& moved = m_docManager.GetModDocumentFromID(m_tabBar.GetCurrentTabId());
    moved.m_encoding = encoding;
    moved.m_encodingSaving = saving;
    moved.m_bHasBOM = bom;
    moved.m_bHasBOMSaving = savingBom;
    moved.m_lastWriteTime = stamp;
    for (auto digit : digest) moved.m_diskDigest.push_back(static_cast<char>(digit));
    pos->m_undoData.content = CUnicodeUtils::StdGetUTF8(content);
    m_editor.RestoreCurrentPos(*pos);
    UpdateStatusBar(true);
    return true;
}

static bool AskToCopyOrMoveFile(HWND hWnd, const std::wstring& filename, const std::wstring& hitpath, bool bCopy)
{
    ResString         rTitle(g_hRes, IDS_FILE_DROP);
    ResString         rQuestion(g_hRes, bCopy ? IDS_FILE_DROP_COPY : IDS_FILE_DROP_MOVE);
    ResString         rDoIt(g_hRes, bCopy ? IDS_FILE_DROP_DOCOPY : IDS_FILE_DROP_DOMOVE);
    ResString         rCancel(g_hRes, IDS_FILE_DROP_CANCEL);
    // Show exactly what we are creating.
    std::wstring      sQuestion         = CStringUtils::Format(rQuestion, filename.c_str(), hitpath.c_str());

    TASKDIALOGCONFIG  tdc               = {sizeof(TASKDIALOGCONFIG)};
    TASKDIALOG_BUTTON aCustomButtons[2] = {};
    int               bi                = 0;
    aCustomButtons[bi].nButtonID        = 101;
    aCustomButtons[bi++].pszButtonText  = rDoIt;
    aCustomButtons[bi].nButtonID        = 100;
    aCustomButtons[bi++].pszButtonText  = rCancel;
    tdc.pButtons                        = aCustomButtons;
    tdc.cButtons                        = bi;
    assert(tdc.cButtons <= _countof(aCustomButtons));
    tdc.nDefaultButton     = 101;

    tdc.hwndParent         = hWnd;
    tdc.hInstance          = g_hRes;
    tdc.dwFlags            = TDF_USE_COMMAND_LINKS | TDF_POSITION_RELATIVE_TO_WINDOW | TDF_SIZE_TO_CONTENT | TDF_ALLOW_DIALOG_CANCELLATION;
    tdc.pszWindowTitle     = MAKEINTRESOURCE(IDS_APP_TITLE);
    tdc.pszMainIcon        = TD_INFORMATION_ICON;
    tdc.pszMainInstruction = rTitle;
    tdc.pszContent         = sQuestion.c_str();
    int     nClickedBtn    = 0;
    HRESULT hr             = TaskDialogIndirect(&tdc, &nClickedBtn, nullptr, nullptr);
    if (CAppUtils::FailedShowMessage(hr))
        nClickedBtn = 0;
    bool bDoIt = (nClickedBtn == 101);
    return bDoIt;
}

void CMainWindow::SendTabToWindow(DocID id, HWND target)
{
    if (!m_docManager.HasDocumentID(id))
        return;
    if (m_tabBar.GetIndexFromID(id) < 0)
        return;

    auto& doc = m_docManager.GetModDocumentFromID(id);
    const auto tempPath = CTempFiles::Instance().GetTempFilePath(true);
    if (tempPath.empty())
        return;
    OnOutOfScope(DeleteFile(tempPath.c_str()););
    if (m_docManager.HasWaiter(id))
    {
        MessageBoxW(*this, L"Another program is waiting for this tab. Finish editing it in this window.", L"Move tab", MB_ICONINFORMATION);
        return;
    }
    auto transfer = doc;
    transfer.m_encodingSaving = CP_UTF8;
    transfer.m_bHasBOMSaving = true;
    if (!m_docManager.SaveFile(*this, transfer, tempPath))
        return;

    CPosData current;
    const bool active = m_tabBar.GetCurrentTabId() == id;
    if (active)
        m_editor.SaveCurrentPos(current);
    const auto& pos = active ? current : doc.m_position;
    std::wostringstream output;
    output << doc.m_path << L'*' << tempPath << L'*'
           << (doc.m_bIsDirty || doc.m_bNeedsSaving ? L"1*" : L"0*")
           << doc.m_encoding << L'*' << doc.m_encodingSaving << L'*' << doc.m_bHasBOM << L'*' << doc.m_bHasBOMSaving << L'*'
           << doc.m_lastWriteTime.dwHighDateTime << L'*' << doc.m_lastWriteTime.dwLowDateTime << L'*'
           << std::wstring(doc.m_diskDigest.begin(), doc.m_diskDigest.end()) << L'*'
           << CUnicodeUtils::StdGetUnicode(pos.m_undoData.content) << L'*'
           << pos.m_nFirstVisibleLine << L'*' << pos.m_nWrapLineOffset << L'*'
           << pos.m_nStartPos << L'*' << pos.m_nEndPos << L'*' << pos.m_xOffset << L'*'
           << static_cast<int>(pos.m_nSelMode) << L'*' << pos.m_nScrollWidth << L'*'
           << pos.m_lastStyleLine << L'*' << pos.m_lineStateVector.size() << L'*';
    for (auto line : pos.m_lineStateVector)
        output << line << L'*';
    const auto& undo = pos.m_undoData;
    output << undo.m_actions.size() << L'*';
    if (!undo.m_actions.empty())
    {
        output << undo.m_currentAction << L'*' << undo.m_savePoint << L'*' << undo.m_tentative << L'*';
        for (const auto& action : undo.m_actions)
            output << action.type << L'*' << action.position << L'*'
                   << UndoText::encode(action.text) << L'*';
    }

    auto data = output.str();
    if (!output || data.size() > MAXDWORD / sizeof(wchar_t))
        return;
    COPYDATASTRUCT copy{CD_COMMAND_MOVETAB, static_cast<DWORD>(data.size() * sizeof(wchar_t)), data.data()};
    // A successful launch does not imply that the other editor loaded the file.
    // Only the receiving editor can acknowledge the move.
    DWORD_PTR accepted = 0;
    constexpr UINT transferTimeoutMs = 10000;
    if (SendMessageTimeout(target, WM_COPYDATA, reinterpret_cast<WPARAM>(m_hwnd), reinterpret_cast<LPARAM>(&copy),
                           SMTO_BLOCK | SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, transferTimeoutMs, &accepted) && accepted)
    {
        const int index = m_tabBar.GetIndexFromID(id);
        if (index >= 0)
            CloseTab(index, true);
    }
    else
        ::MessageBox(*this, L"Could not move the tab. The original is still open.", GetAppName().c_str(), MB_OK | MB_ICONERROR);
}

void CMainWindow::AcceptTabWindow(HWND target)
{
    DWORD pid = 0;
    if (!target || !GetWindowThreadProcessId(target, &pid))
        return;
    auto it = m_pendingTabMoves.find(pid);
    if (it == m_pendingTabMoves.end() || FindAppMainWindow(target) != target)
        return;
    auto move = std::move(it->second);
    m_pendingTabMoves.erase(it);
    if (WaitForSingleObject(move.process, 0) != WAIT_TIMEOUT || !m_docManager.HasDocumentID(move.id) ||
        m_docManager.GetDocumentFromID(move.id).m_document != move.document)
        return;
    SendTabToWindow(move.id, target);
}

void CMainWindow::HandleTabDroppedOutside(int tab, POINT pt)
{
    if (tab < 0 || tab >= m_tabBar.GetItemCount())
        return;
    const auto docID = m_tabBar.GetIDFromIndex(tab);
    if (!m_docManager.HasDocumentID(docID))
        return;
    auto& doc = m_docManager.GetModDocumentFromID(docID);
    if (HWND hDroppedWnd = WindowFromPoint(pt))
    {
        if (HWND target = FindAppMainWindow(hDroppedWnd); target && target != m_hwnd)
        {
            SendTabToWindow(docID, target);
            return;
        }
        if ((hDroppedWnd == m_fileTree) && (!doc.m_path.empty()))
        {
            // drop over file tree
            auto hitPath = m_fileTree.GetDirPathForHitItem();
            if (!hitPath.empty())
            {
                auto fileName = CPathUtils::GetFileName(doc.m_path);
                auto destPath = CPathUtils::Append(hitPath, fileName);

                if (CPathUtils::PathCompare(doc.m_path, destPath))
                {
                    bool bCopy = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                    if (AskToCopyOrMoveFile(*this, fileName, destPath, bCopy))
                    {
                        if (bCopy)
                        {
                            if (PathFileExistsW(destPath.c_str()) &&
                                MessageBoxW(*this, L"Replace the existing file?", destPath.c_str(),
                                            MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES)
                                return;
                            if (!m_docManager.SaveFile(*this, doc, destPath))
                                return;
                            OpenFile(destPath, OpenFlags::AddToMRU);
                        }
                        else
                        {
                            if (MoveFile(doc.m_path.c_str(), destPath.c_str()))
                            {
                                doc.m_path = destPath;
                                m_tabBar.ActivateAt(tab);
                            }
                        }
                    }
                    return;
                }
            }
        }
    }

    // Wait for the child to finish initializing. Take the snapshot only then,
    // so edits made while the child is starting are included in the move.
    std::erase_if(m_pendingTabMoves, [&](const auto& entry) {
        return entry.second.id == docID || WaitForSingleObject(entry.second.process, 0) != WAIT_TIMEOUT;
    });
    const auto executable = CPathUtils::GetModulePath();
    auto command = L"\"" + executable + L"\" /multiple /receivetab:" + std::to_wstring(reinterpret_cast<UINT_PTR>(m_hwnd));
    STARTUPINFO startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (CreateProcess(executable.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process))
    {
        CloseHandle(process.hThread);
        m_pendingTabMoves.emplace(process.dwProcessId, PendingTabMove{docID, doc.m_document, std::move(process.hProcess)});
    }
}
