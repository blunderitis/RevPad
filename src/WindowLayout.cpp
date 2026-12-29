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
}

void CMainWindow::HandleCreate(HWND hwnd)
{
    m_hwnd = hwnd;
    Initialize();

    const bool elevated = SysInfo::Instance().IsUACEnabled() && SysInfo::Instance().IsElevated();
    const auto resource = MAKEINTRESOURCE(elevated ? IDI_BOWPAD_ELEVATED : IDI_BOWPAD);
    auto setIcon = [&](WPARAM type, int width, int height) {
        auto icon = LoadImage(GetModuleHandle(nullptr), resource, IMAGE_ICON, GetSystemMetrics(width), GetSystemMetrics(height), LR_SHARED);
        if (icon)
            SendMessage(hwnd, WM_SETICON, type, reinterpret_cast<LPARAM>(icon));
    };
    setIcon(ICON_BIG, SM_CXICON, SM_CYICON);
    setIcon(ICON_SMALL, SM_CXSMICON, SM_CYSMICON);

    if (elevated)
    {
        ITaskbarList3Ptr pTaskBarInterface;
        HRESULT          hr = CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pTaskBarInterface));
        if (SUCCEEDED(hr))
        {
            pTaskBarInterface->SetOverlayIcon(m_hwnd, m_hShieldIcon, L"elevated");
        }
    }
}

void CMainWindow::SaveWorkspaceFolders()
{
    auto& settings = CIniSettings::Instance();
    settings.Delete(L"WorkspaceFolders", nullptr);
    for (size_t i = 0; i < m_workspaceFolders.size(); ++i)
        settings.SetString(L"WorkspaceFolders", std::to_wstring(i).c_str(), m_workspaceFolders[i].c_str());
    settings.SetInt64(L"Workspace", L"FolderCount", static_cast<int64_t>(m_workspaceFolders.size()));
}

void CMainWindow::LoadWorkspaceFolders()
{
    auto& settings = CIniSettings::Instance();
    auto count = settings.GetInt64(L"Workspace", L"FolderCount", -1);
    auto add = [&](const std::wstring& path) {
        if (PathIsDirectoryW(path.c_str()) && std::none_of(m_workspaceFolders.begin(), m_workspaceFolders.end(),
            [&](const auto& other) { return CPathUtils::PathCompare(other, path) == 0; }))
            m_workspaceFolders.push_back(path);
    };
    if (count < 0)
        add(settings.GetString(L"Workspace", L"LastFolder", L""));
    for (int64_t i = 0; i < count; ++i)
        add(settings.GetString(L"WorkspaceFolders", std::to_wstring(i).c_str(), L""));
    if (count != static_cast<int64_t>(m_workspaceFolders.size())) SaveWorkspaceFolders();
    UpdateWorkspaceHeaders();
}

void CMainWindow::UpdateWorkspaceHeaders()
{
    TreeView_DeleteAllItems(m_workspaceHeaders);
    for (size_t i = 0; i < m_workspaceFolders.size(); ++i)
    {
        const auto& path = m_workspaceFolders[i];
        bool active = CPathUtils::PathCompare(path, m_fileTree.GetPath()) == 0;
        auto label = WorkspaceHeaderLabel(path, active && !m_workspaceFolded);
        TVINSERTSTRUCTW item{};
        item.hParent = TVI_ROOT;
        item.hInsertAfter = TVI_LAST;
        item.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_STATE;
        item.item.pszText = label.data();
        item.item.lParam = static_cast<LPARAM>(i);
        item.item.stateMask = TVIS_BOLD;
        item.item.state = active ? TVIS_BOLD : 0;
        auto inserted = TreeView_InsertItem(m_workspaceHeaders, &item);
        if (active) TreeView_SelectItem(m_workspaceHeaders, inserted);
    }
    ResizeChildWindows();
}

void CMainWindow::SetReviewWorkspace(const std::wstring& path)
{
    m_review = path.empty() ? Review::Session{} : Review::Session(path, CAppUtils::GetDataPath());
    auto active = m_tabBar.GetCurrentTabId();
    if (m_docManager.HasDocumentID(active))
        Review::paintNotes(m_editor.Scintilla(), m_review, m_docManager.GetDocumentFromID(active).m_path);
    ++m_reviewVersion;
    ClearGitOverlay();
    m_fileTree.SetPath(path, true, true);
    ReviewCaption();
}

void CMainWindow::OpenWorkspaceFolder(const std::wstring& path)
{
    if (!PathIsDirectoryW(path.c_str())) return;
    std::erase_if(m_workspaceFolders, [&](const auto& other) { return CPathUtils::PathCompare(path, other) == 0; });
    m_workspaceFolders.push_back(path);
    ActivateWorkspaceFolder(path);
}

void CMainWindow::CloseWorkspaceFolder(size_t index)
{
    const bool active = CPathUtils::PathCompare(m_workspaceFolders[index], m_fileTree.GetPath()) == 0;
    m_workspaceFolders.erase(m_workspaceFolders.begin() + index);
    if (!active && !m_workspaceFolders.empty())
    {
        SaveWorkspaceFolders();
        UpdateWorkspaceHeaders();
        return;
    }

    while (!m_workspaceFolders.empty() && !PathIsDirectoryW(m_workspaceFolders.back().c_str()))
        m_workspaceFolders.pop_back();
    ActivateWorkspaceFolder(m_workspaceFolders.empty() ? std::wstring{} : m_workspaceFolders.back());
}

void CMainWindow::ActivateWorkspaceFolder(const std::wstring& path)
{
    auto& settings = CIniSettings::Instance();
    settings.SetString(L"Workspace", L"LastFolder", path.c_str());
    settings.SetInt64(L"Workspace", L"Folded", 0);
    m_workspaceFolded = false;
    SaveWorkspaceFolders();
    SetReviewWorkspace(path);
    if (path.empty())
    {
        ShowFileTree(false);
        SetFocus(m_editor);
    }
    UpdateWorkspaceHeaders();
    m_gitRefreshNeeded = true;
    RefreshGitStatus();
}

void CMainWindow::HandleAfterInit()
{
    UpdateWindow(*this);

    CMRU::Instance().Load();
    LoadWorkspaceFolders();
    CCommandHandler::Instance().BeforeLoad();
    CCmdLineParser parser(GetCommandLine());
    const auto source = parser.HasVal(L"receivetab")
                            ? reinterpret_cast<HWND>(static_cast<UINT_PTR>(parser.GetLongLongVal(L"receivetab")))
                            : nullptr;
    if (m_elevatePath.empty() && !source)
        RestoreDrafts();

    if ((m_pathsToOpen.size() == 1) && (PathIsDirectory(m_pathsToOpen.begin()->first.c_str())))
    {
        if (!m_fileTree.GetPath().empty()) // File tree not empty: create a new empty tab first.
            OpenNewTab();
        if (m_bPathsToOpenMRU)
            CMRU::Instance().AddPath(m_pathsToOpen.begin()->first);
        OpenWorkspaceFolder(m_pathsToOpen.begin()->first);
        ShowFileTree(true);
    }
    else if (m_pathsToOpen.size() > 0)
    {
        unsigned int openFlags = 0;
        if (!parser.HasKey(L"newifmissing"))
            openFlags |= OpenFlags::AskToCreateIfMissing;
        else
            openFlags |= OpenFlags::NewIfMissing;
        if (m_bPathsToOpenMRU)
            openFlags |= OpenFlags::AddToMRU;
        BlockAllUIUpdates(true);
        OnOutOfScope(BlockAllUIUpdates(false););

        ShowProgressCtrl(static_cast<UINT>(CIniSettings::Instance().GetInt64(L"View", L"progressdelay", 1000)));
        OnOutOfScope(HideProgressCtrl());

        int fileCounter = 0;
        for (const auto& [path, line] : m_pathsToOpen)
        {
            ++fileCounter;
            SetProgress(fileCounter, static_cast<DWORD>(m_pathsToOpen.size()));
            auto idx = OpenFile(path, openFlags);
            if (idx >= 0)
            {
                if (parser.HasVal(L"waitMutex"))
                    m_docManager.RegisterWaiter(m_tabBar.GetIDFromIndex(idx), parser.GetVal(L"waitMutex"));
                if (line != static_cast<size_t>(-1))
                    GoToLine(line);
            }
        }
    }
    m_pathsToOpen.clear();
    m_bPathsToOpenMRU = true;
    if (!m_elevatePath.empty())
    {
        ElevatedSave(m_elevatePath, m_elevateSavePath, m_initLine);
        m_elevatePath.clear();
        m_elevateSavePath.clear();
    }

    EnsureAtLeastOneTab();
    if (!m_fileTree.HasExplicitWorkspace() && !m_workspaceFolders.empty())
    {
        auto& settings = CIniSettings::Instance();
        std::wstring last = settings.GetString(L"Workspace", L"LastFolder", L"");
        if (std::find(m_workspaceFolders.begin(), m_workspaceFolders.end(), last) != m_workspaceFolders.end())
        {
            SetReviewWorkspace(last);
            m_workspaceFolded = settings.GetInt64(L"Workspace", L"Folded", 0) != 0;
            m_gitRefreshNeeded = true;
            RefreshGitStatus();
        }
        UpdateWorkspaceHeaders();
        ShowFileTree(true);
    }
    m_fileTree.EnableDocumentTracking();

    m_updateCheck.start(*this, false);

    CCommandHandler::Instance().AfterInit();
    if (source && FindAppMainWindow(source) == source)
        PostMessage(source, WM_TABWINDOWREADY, reinterpret_cast<WPARAM>(m_hwnd), 0);
}

void CMainWindow::ResizeChildWindows()
{
    RECT rect;
    GetClientRect(*this, &rect);
    if (!IsRectEmpty(&rect) )
    {
        constexpr UINT flags       = SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOZORDER | SWP_SHOWWINDOW | SWP_NOCOPYBITS;
        constexpr UINT noShowFlags = SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOZORDER | SWP_NOCOPYBITS;

        // note: if there are no tab items in the tab bar, the call to
        // TabCtrl_GetItemRect will return FALSE but the tabrc rect still has
        // the height data filled in.
        // And we only use the height, so it makes no difference.
        RECT           tabRc{};
        TabCtrl_GetItemRect(m_tabBar, 0, &tabRc);
        MapWindowPoints(m_tabBar, *this, reinterpret_cast<LPPOINT>(&tabRc), 2);
        const int tbHeight    = tabRc.bottom - tabRc.top;
        const int tabBtnWidth = tbHeight + CDPIAware::Instance().Scale(*this, 2);
        const int treeWidth   = m_fileTreeVisible ? m_treeWidth : 0;
        const int mainWidth   = rect.right - rect.left;
        const int btnMargin   = CDPIAware::Instance().Scale(*this, 2);

        SIZE toggleSize{};
        Button_GetIdealSize(m_ribbonToggle, &toggleSize);
        const int ribbonToggleWidth = max(toggleSize.cx + 2 * btnMargin, CDPIAware::Instance().Scale(*this, 72));
        const int ribbonToggleX = mainWidth - 3 * (tabBtnWidth + btnMargin) - ribbonToggleWidth;
        HDWP hDwp = BeginDeferWindowPos(12);
        DeferWindowPos(hDwp, m_ribbonToggle, nullptr, ribbonToggleX, rect.top + m_ribbonHeight,
                       ribbonToggleWidth, tbHeight, flags);
        DeferWindowPos(hDwp, m_statusBar, nullptr, rect.left, rect.bottom - m_statusBar.GetHeight(), mainWidth, m_statusBar.GetHeight(), flags);
        DeferWindowPos(hDwp, m_tabBar, nullptr, treeWidth + rect.left, rect.top + m_ribbonHeight, max(0, ribbonToggleX - treeWidth - btnMargin), rect.bottom - rect.top, flags);
        DeferWindowPos(hDwp, m_tablistBtn, nullptr, mainWidth - (3 * (tabBtnWidth + btnMargin)), rect.top + m_ribbonHeight, tabBtnWidth, tbHeight, flags);
        DeferWindowPos(hDwp, m_newTabBtn, nullptr, mainWidth - (2 * (tabBtnWidth + btnMargin)), rect.top + m_ribbonHeight, tabBtnWidth, tbHeight, flags);
        DeferWindowPos(hDwp, m_closeTabBtn, nullptr, mainWidth - tabBtnWidth - btnMargin, rect.top + m_ribbonHeight, tabBtnWidth, tbHeight, flags);
        const int room = max(0, rect.bottom - (m_ribbonHeight + tbHeight) - m_statusBar.GetHeight());
        const int console = m_schemePanel && IsWindowVisible(m_schemePanel)
                              ? min(room / 2, CDPIAware::Instance().Scale(*this, 215)) : 0;
        if (console)
            DeferWindowPos(hDwp, m_schemePanel, nullptr, rect.left + treeWidth,
                           rect.bottom - m_statusBar.GetHeight() - console, mainWidth - treeWidth, console, flags);
        DeferWindowPos(hDwp, m_editor, nullptr, rect.left + treeWidth, rect.top + m_ribbonHeight + tbHeight,
                       mainWidth - treeWidth, room - console, flags);
        const int paneHeight = max(0, rect.bottom - m_ribbonHeight - m_statusBar.GetHeight());
        const int paneWidth = max(0, treeWidth - CDPIAware::Instance().Scale(*this, 5));
        const int rowHeight = static_cast<int>(TreeView_GetItemHeight(m_workspaceHeaders));
        const int headers = min(static_cast<int>(m_workspaceFolders.size()) * rowHeight,
                                m_workspaceFolded ? paneHeight : max(rowHeight, paneHeight / 3));
        DeferWindowPos(hDwp, m_workspaceHeaders, nullptr, rect.left, rect.top + m_ribbonHeight, paneWidth, headers,
                       m_fileTreeVisible && headers ? flags : (noShowFlags | SWP_HIDEWINDOW));
        const int tools = m_fileTree.HasExplicitWorkspace() && !m_workspaceFolded ? CDPIAware::Instance().Scale(*this, 25) : 0;
        const int checkWidth = min(paneWidth, CDPIAware::Instance().Scale(*this, 34));
        const auto toolFlags = m_fileTreeVisible && tools ? flags : (noShowFlags | SWP_HIDEWINDOW);
        DeferWindowPos(hDwp, m_reviewButton, nullptr, rect.left, rect.top + m_ribbonHeight + headers,
                       paneWidth - checkWidth, tools, toolFlags);
        DeferWindowPos(hDwp, m_markReviewedButton, nullptr, rect.left + paneWidth - checkWidth,
                       rect.top + m_ribbonHeight + headers, checkWidth, tools, toolFlags);
        DeferWindowPos(hDwp, m_fileTree, nullptr, rect.left, rect.top + m_ribbonHeight + headers + tools, paneWidth,
                       max(0, paneHeight - headers - tools), m_fileTreeVisible && !m_workspaceFolded ? flags : (noShowFlags | SWP_HIDEWINDOW));
        EndDeferWindowPos(hDwp);
    }
}

bool CMainWindow::OnMouseMove(UINT nFlags, POINT point)
{
    if (m_bDragging)
    {
        if ((nFlags & MK_LBUTTON) != 0 && (point.x != m_oldPt.x))
        {
            SetFileTreeWidth(point.x);
            ResizeChildWindows();
        }
    }

    return true;
}

bool CMainWindow::OnLButtonDown(UINT nFlags, POINT point)
{
    UNREFERENCED_PARAMETER(nFlags);

    if (!m_bDragging)
    {
        RECT rcTree;
        GetWindowRect(m_fileTree, &rcTree);
        MapWindowPoints(nullptr, *this, reinterpret_cast<LPPOINT>(&rcTree), 2);
        if (point.y < rcTree.top)
            return true;
        if (point.y > rcTree.bottom)
            return true;
        if (point.x < rcTree.right - 20)
            return true;
        if (point.x > rcTree.right + 20)
            return true;

        SetCapture(*this);
        m_bDragging = true;
    }

    return true;
}

bool CMainWindow::OnLButtonUp(UINT nFlags, POINT point)
{
    UNREFERENCED_PARAMETER(nFlags);

    if (!m_bDragging)
        return false;

    SetFileTreeWidth(point.x);

    CIniSettings::Instance().SetInt64(L"View", L"FileTreeWidth", m_treeWidth);

    ReleaseCapture();
    m_bDragging = false;

    ResizeChildWindows();

    return true;
}

void CMainWindow::ShowFileTree(bool bShow)
{
    m_fileTreeVisible = bShow;
    ShowWindow(m_fileTree, m_fileTreeVisible ? SW_SHOW : SW_HIDE);
    ResizeChildWindows();
    CIniSettings::Instance().SetInt64(L"View", L"FileTree", m_fileTreeVisible ? 1 : 0);
}

COLORREF CMainWindow::GetColorForDocument(DocID id)
{
    const CDocument& doc        = m_docManager.GetDocumentFromID(id);
    std::wstring     folderPath = CPathUtils::GetParentDirectory(doc.m_path);
    // note: if the folder path is different in case but points to
    // the same folder on disk, the color will be different!
    auto             foundIt    = m_folderColorIndexes.find(folderPath);
    if (foundIt != m_folderColorIndexes.end())
        return folderColors[foundIt->second % MAX_FOLDERCOLORS];

    m_folderColorIndexes[folderPath] = m_lastFolderColorIndex;
    return folderColors[m_lastFolderColorIndex++ % MAX_FOLDERCOLORS];
}

void CMainWindow::OpenFiles(const std::vector<std::wstring>& paths, bool addToRecent)
{
    const unsigned int recentFlag = addToRecent ? OpenFlags::AddToMRU : 0;
    if (paths.size() == 1)
    {
        if (!paths[0].empty())
        {
            unsigned int openFlags = recentFlag;
            if ((GetKeyState(VK_CONTROL) & 0x8000) != 0)
                openFlags |= OpenFlags::OpenIntoActiveTab;
            OpenFile(paths[0], openFlags);
        }
    }
    else if (paths.size() > 0)
    {
        BlockAllUIUpdates(true);
        OnOutOfScope(BlockAllUIUpdates(false));
        ShowProgressCtrl(static_cast<UINT>(CIniSettings::Instance().GetInt64(L"View", L"progressdelay", 1000)));
        OnOutOfScope(HideProgressCtrl());

        // Open all that was selected or at least returned.
        DocID docToActivate;
        int   fileCounter = 0;
        for (const auto& file : paths)
        {
            ++fileCounter;
            SetProgress(fileCounter, static_cast<DWORD32>(paths.size()));
            // Remember whatever we first successfully open in order to return to it.
            if (OpenFile(file, recentFlag) >= 0 && !docToActivate.IsValid())
                docToActivate = m_docManager.GetIdForPath(file);
        }

        if (docToActivate.IsValid())
        {
            auto tabToActivate = m_tabBar.GetIndexFromID(docToActivate);
            m_tabBar.ActivateAt(tabToActivate);
        }
    }
}

void CMainWindow::BlockAllUIUpdates(bool block)
{
    std::vector<HWND> windows = {m_fileTree, m_statusBar};
    if (block)
    {
        if (m_blockCount == 0)
        {
            // don't block the main window, because WM_SETREDRAW with FALSE actually sets the WS_VISIBLE flag to false!
            // Which for a main window means that the taskbar representation gets drawn empty.
            for (auto window : windows)
                SendMessage(window, WM_SETREDRAW, FALSE, 0);
            // The tab bar redraws itself for every tab added or removed, which gets slow with many tabs.
            m_tabBar.SetRedraw(false);
        }
        FileTreeBlockRefresh(block);
        ++m_blockCount;
    }
    else
    {
        --m_blockCount;
        APPVERIFY(m_blockCount >= 0);
        if (m_blockCount == 0)
        {
            // unblock
            for (auto window : windows)
                SendMessage(window, WM_SETREDRAW, TRUE, 0);
            m_tabBar.SetRedraw(true);
            SendMessage(*this, WM_SETREDRAW, TRUE, 0);
            // force a redraw
            RedrawWindow(*this, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_INTERNALPAINT | RDW_ALLCHILDREN | RDW_UPDATENOW);
        }
        // FileTreeBlockRefresh maintains its own count.
        FileTreeBlockRefresh(block);
        if (m_blockCount == 0)
            ResizeChildWindows();
    }
}

int CMainWindow::UnblockUI()
{
    auto blockCount = m_blockCount;
    // Only unblock if it was blocked.
    if (m_blockCount > 0)
    {
        m_blockCount = 0;
        // Prompts refer to the active tab, so show the tab bar behind them.
        m_tabBar.SetRedraw(true);
        SendMessage(*this, WM_SETREDRAW, TRUE, 0);
        RedrawWindow(*this, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_INTERNALPAINT | RDW_ALLCHILDREN | RDW_UPDATENOW);
    }
    return blockCount;
}

void CMainWindow::ReBlockUI(int blockCount)
{
    if (blockCount)
    {
        m_blockCount = blockCount;
        m_tabBar.SetRedraw(false);
        SendMessage(*this, WM_SETREDRAW, FALSE, 0);
    }
}

void CMainWindow::ShowProgressCtrl(UINT delay)
{
    APPVERIFY(m_blockCount > 0);

    m_progressBar.SetDarkMode(CTheme::Instance().IsDarkTheme(), CTheme::Instance().GetThemeColor(GetSysColor(COLOR_WINDOW)));
    RECT rect;
    GetClientRect(*this, &rect);
    MapWindowPoints(*this, nullptr, reinterpret_cast<LPPOINT>(&rect), 2);
    SetWindowPos(m_progressBar, nullptr, rect.left, rect.bottom - m_statusBar.GetHeight(), rect.right - rect.left, m_statusBar.GetHeight(), SWP_NOACTIVATE | SWP_NOCOPYBITS);

    m_progressBar.ShowWindow(delay);
}

void CMainWindow::HideProgressCtrl()
{
    ShowWindow(m_progressBar, SW_HIDE);
}

void CMainWindow::SetProgress(DWORD32 pos, DWORD32 end)
{
    m_progressBar.SetRange(0, end);
    m_progressBar.SetPos(pos);
    UpdateWindow(m_progressBar);
}

void CMainWindow::SetFileTreeWidth(int width)
{
    m_treeWidth = width;
    m_treeWidth = max(50, m_treeWidth);
    RECT rc;
    GetClientRect(*this, &rc);
    m_treeWidth = min(m_treeWidth, rc.right - rc.left - 200);
}

void CMainWindow::AddAutoCompleteWords(const std::string& lang, std::map<std::string, AutoCompleteType>&& words)
{
    m_autoCompleter.AddWords(lang, words);
}

void CMainWindow::AddAutoCompleteWords(const std::string& lang, const std::map<std::string, AutoCompleteType>& words)
{
    m_autoCompleter.AddWords(lang, words);
}

void CMainWindow::AddAutoCompleteWords(const DocID& docID, std::map<std::string, AutoCompleteType>&& words)
{
    m_autoCompleter.AddWords(docID, words);
}

void CMainWindow::AddAutoCompleteWords(const DocID& docID, const std::map<std::string, AutoCompleteType>& words)
{
    m_autoCompleter.AddWords(docID, words);
}
