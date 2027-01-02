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

LRESULT CMainWindow::HandleTabBarEvents(const NMHDR& nmHdr, WPARAM /*wParam*/, LPARAM lParam)
{
    TBHDR tbh = {};
    if (nmHdr.idFrom != reinterpret_cast<UINT_PTR>(&m_tabBar))
    {
        // Events that are not from CTabBar might be
        // lower level and of type HMHDR, not TBHDR
        // and therefore missing tabOrigin.
        // In case they are NMHDR, map them to TBHDR and set
        // an obviously bogus value for tabOrigin so it isn't
        // used by mistake.
        // We need a TBHDR type to notify commands with.
        tbh.hdr       = nmHdr;
        tbh.tabOrigin = ~0; // Obviously bogus value.
        lParam        = reinterpret_cast<LPARAM>(&tbh);
    }

    TBHDR*       ptbHdr = reinterpret_cast<TBHDR*>(lParam);
    const TBHDR& tbHdr  = *ptbHdr;
    assert(tbHdr.hdr.code == nmHdr.code);

    OnOutOfScope(CCommandHandler::Instance().TabNotify(ptbHdr));

    switch (nmHdr.code)
    {
        case TCN_GETCOLOR:
        {
            if (tbHdr.tabOrigin >= 0 && tbHdr.tabOrigin < m_tabBar.GetItemCount())
            {
                auto docId = m_tabBar.GetIDFromIndex(tbHdr.tabOrigin);
                APPVERIFY(docId.IsValid());
                if (m_docManager.HasDocumentID(docId))
                {
                    auto clr = GetColorForDocument(docId);
                    if (clr == 0 || CTheme::Instance().IsHighContrastMode())
                    {
                        clr = CTheme::Instance().GetThemeColor(GetSysColor(COLOR_3DFACE));
                    }
                    return CTheme::Instance().GetThemeColor(clr, true);
                }
            }
            else
                APPVERIFY(false);
            break;
        }
        case TCN_SELCHANGE:
            HandleTabChange(nmHdr);
            InvalidateRect(m_fileTree, nullptr, TRUE);
            break;
        case TCN_SELCHANGING:
            HandleTabChanging(nmHdr);
            break;
        case TCN_TABDELETE:
            HandleTabDelete(tbHdr);
            break;
        case TCN_TABDROPPEDOUTSIDE:
        {
            DWORD pos = GetMessagePos();
            POINT pt{GET_X_LPARAM(pos), GET_Y_LPARAM(pos)};
            HandleTabDroppedOutside(ptbHdr->tabOrigin, pt);
        }
        break;
        case TCN_GETDROPICON:
        {
            DWORD pos = GetMessagePos();
            POINT pt{GET_X_LPARAM(pos), GET_Y_LPARAM(pos)};
            auto  hPtWnd = WindowFromPoint(pt);
            if (hPtWnd == m_fileTree)
            {
                auto        docID = m_tabBar.GetIDFromIndex(ptbHdr->tabOrigin);
                const auto& doc   = m_docManager.GetDocumentFromID(docID);
                if (!doc.m_path.empty())
                {
                    if (GetKeyState(VK_CONTROL) & 0x8000)
                        return reinterpret_cast<LRESULT>(::LoadCursor(hResource, MAKEINTRESOURCE(IDC_DRAG_COPYFILE)));
                    return reinterpret_cast<LRESULT>(::LoadCursor(hResource, MAKEINTRESOURCE(IDC_DRAG_MOVEFILE)));
                }
            }
        }
        break;
        default:
            break;
    }
    return 0;
}

void CMainWindow::ShowTablistDropdown(HWND hWnd, int offsetX, int offsetY, bool sortByTab)
{
    if (hWnd)
    {
        RECT rc{};
        GetWindowRect(hWnd, &rc);
        auto hMenu = CreatePopupMenu();
        if (hMenu)
        {
            OnOutOfScope(DestroyMenu(hMenu));
            auto                                       currentIndex = m_tabBar.GetCurrentTabIndex();
            std::multimap<std::wstring, int, ci_lessW> prepList;
            int                                        tabCount = m_tabBar.GetItemCount();
            for (int i = 0; i < tabCount; ++i)
            {
                prepList.insert(std::make_pair(m_tabBar.GetTitle(i), i));
            }
            std::multimap<std::wstring, int, ci_lessW> tablist;
            std::map<int, std::wstring>                tablistTab;
            for (auto& [tabTitle, tabIndex] : prepList)
            {
                auto count = std::ranges::count_if(prepList, [&](const auto& item) -> bool {
                    return item.first == tabTitle;
                });
                if (count > 1)
                {
                    wchar_t     pathBuf[30] = {0};
                    const auto& doc         = m_docManager.GetDocumentFromID(m_tabBar.GetIDFromIndex(tabIndex));
                    const auto parent = CPathUtils::GetParentDirectory(doc.m_path);
                    const auto compact = PathCompactPathEx(pathBuf, parent.c_str(), _countof(pathBuf), 0);
                    auto text = CStringUtils::Format(L"%s (%s)",
                                                     tabTitle.c_str(),
                                                     compact ? pathBuf : parent.c_str());
                    tablist.insert(std::make_pair(text, tabIndex + 1));
                    tablistTab[tabIndex + 1] = text;
                }
                else
                {
                    tablist.insert(std::make_pair(tabTitle, tabIndex + 1));
                    tablistTab[tabIndex + 1] = tabTitle;
                }
            }
            if (sortByTab)
            {
                for (auto& [tabIndex, tabTitle] : tablistTab)
                {
                    AppendMenu(hMenu, tabIndex == (currentIndex + 1) ? MF_STRING | MF_CHECKED : MF_STRING, tabIndex, tabTitle.c_str());
                }
            }
            else
            {
                for (auto& [tabTitle, tabIndex] : tablist)
                {
                    AppendMenu(hMenu, tabIndex == (currentIndex + 1) ? MF_STRING | MF_CHECKED : MF_STRING, tabIndex, tabTitle.c_str());
                }
            }
            TPMPARAMS tpm{};
            tpm.cbSize    = sizeof(TPMPARAMS);
            tpm.rcExclude = rc;
            auto tab      = TrackPopupMenuEx(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_LEFTBUTTON | TPM_VERTICAL, rc.left + offsetX, rc.bottom + offsetY, *this, &tpm);
            if (tab > 0)
            {
                --tab;
                if (tab != currentIndex)
                    m_tabBar.ActivateAt(tab);
            }
        }
    }
}

LRESULT CMainWindow::HandleEditorEvents(const NMHDR& nmHdr, WPARAM wParam, LPARAM lParam)
{
    if (nmHdr.code == NM_COOLSB_CUSTOMDRAW)
        return m_editor.HandleScrollbarCustomDraw(wParam, reinterpret_cast<NMCSBCUSTOMDRAW*>(lParam));
    if (nmHdr.code == NM_COOLSB_CLICK)
    {
        auto pNmcb = reinterpret_cast<NMCOOLBUTMSG*>(lParam);
        return DoCommand(pNmcb->uCmdId, 0);
    }
    SCNotification*       pScn = reinterpret_cast<SCNotification*>(lParam);
    const SCNotification& scn  = *pScn;

    m_editor.ReflectEvents(pScn);
    m_autoCompleter.HandleScintillaEvents(pScn);

    // Save and Save All query document state when they refresh the ribbon.
    if (scn.nmhdr.code == SCN_SAVEPOINTREACHED || scn.nmhdr.code == SCN_SAVEPOINTLEFT)
        HandleSavePoint(scn);
    CCommandHandler::Instance().ScintillaNotify(pScn);
    switch (scn.nmhdr.code)
    {
        case SCN_MARGINRIGHTCLICK:
            if (scn.margin == SC_MARGE_GIT)
            {
                auto& sci = m_editor.Scintilla();
                sci.GotoPos(scn.position);
                const auto line = static_cast<int>(sci.LineFromPosition(scn.position));
                HMENU menu = CreatePopupMenu();
                AppendMenuW(menu, MF_STRING | (m_overlay.at(line) && !sci.ReadOnly() ? MF_ENABLED : MF_GRAYED),
                            cmdRevertChange, L"Revert Change");
                AppendMenuW(menu, MF_STRING, cmdReviewNote, L"Review Note");
                POINT pt{};
                GetCursorPos(&pt);
                TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, *this, nullptr);
                DestroyMenu(menu);
            }
            break;
        case SCN_MARGINCLICK:
            if (scn.margin == SC_MARGE_GIT && m_drawnVersion == m_overlayVersion)
            {
                auto& sci = m_editor.Scintilla();
                auto line = sci.LineFromPosition(scn.position);
                ShowGitDeletion(static_cast<int>(line));
            }
            else
                m_editor.MarginClick(pScn);
            break;
        case SCN_FOCUSOUT:
            DismissDeletedCodePreview();
            break;
        case SCN_UPDATEUI:
            if (scn.updated & (SC_UPDATE_V_SCROLL | SC_UPDATE_H_SCROLL | SC_UPDATE_SELECTION))
                m_deletedCodePreview.dismissIfMoved(m_editor.Scintilla());
            HandleUpdateUI(scn);
            break;
        case SCN_CHARADDED:
            if (IsSchemeDocument()) Scheme::typed(m_editor.Scintilla(), scn.ch, scn.ch == ' ' ? &SchemeNames() : nullptr);
            else HandleAutoIndent(scn);
            break;
        case SCN_MODIFYATTEMPTRO:
            HandleWriteProtectedEdit();
            break;
        case SCN_DWELLSTART:
        {
            auto& sci = m_editor.Scintilla();
            int left = 0;
            for (int i = 0; i < SC_MARGE_GIT; ++i) left += sci.MarginWidthN(i);
            if (scn.x >= left && scn.x < left + sci.MarginWidthN(SC_MARGE_GIT))
                StartBlame(static_cast<int>(sci.LineFromPosition(sci.PositionFromPoint(scn.x, scn.y))));
            else
            {
                m_dwellStartPos = scn.position;
                HandleDwellStart(scn);
            }
        }
            break;
        case SCN_DWELLEND:
            EndBlame();
            SetTimer(*this, TIMER_DWELLEND, 300, nullptr);
            break;
        case SCN_CALLTIPCLICK:
            OpenUrlAtPos(m_dwellStartPos);
            break;
        case SCN_ZOOM:
            DismissDeletedCodePreview();
            m_editor.UpdateLineNumberWidth();
            UpdateStatusBar(false);
            break;
        case SCN_BP_MOUSEMSG:
            return HandleMouseMsg(scn);
        case SCN_MODIFIED:
        {
            if (pScn->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT))
            {
                DismissDeletedCodePreview();
                auto id = m_tabBar.GetCurrentTabId();
                if (m_docManager.HasDocumentID(id))
                {
                    if (IsSchemeDocument()) SetTimer(*this, TIMER_SCHEME_COLOUR, 140, nullptr);
                    if (m_pendingDrafts.empty())
                        SetTimer(*this, TIMER_DRAFTS, 5000, nullptr);
                    m_pendingDrafts.insert(id);
                }
                ++m_overlayVersion;
                RefreshAnnotations();
            }
        }
        break;
        default:
            break;
    }
    return 0;
}

void CMainWindow::ClearGitOverlay()
{
    EndBlame();
    ++m_overlayVersion;
    m_overlay = {};
    m_overlayPath.clear();
    m_baselineTime = 0;
    DrawGitOverlay();
}

void CMainWindow::DrawGitOverlay()
{
    auto& sci = m_editor.Scintilla();
    for (int mark : {MARK_GIT_ADDED, MARK_GIT_CHANGED, MARK_GIT_DELETED, MARK_GIT_BACKGROUND, MARK_GIT_CHANGED_BACKGROUND})
        sci.MarkerDeleteAll(mark);
    const auto previous = sci.IndicatorCurrent();
    sci.SetIndicatorCurrent(INDIC_GIT_CHANGED);
    sci.IndicatorClearRange(0, sci.Length());
    sci.SetMarginWidthN(SC_MARGE_GIT, m_showGitChanges ? CDPIAware::Instance().Scale(m_editor, 18) : 0);
    for (const auto& hunk : m_overlay.hunks)
    {
        for (int i = 0; i < hunk.modified; ++i)
            sci.MarkerAddSet(hunk.line + i, (1 << MARK_GIT_CHANGED) | (1 << MARK_GIT_CHANGED_BACKGROUND));
        for (int i = 0; i < hunk.added; ++i)
        {
            auto line = hunk.line + hunk.modified + i;
            sci.MarkerAddSet(line, (1 << MARK_GIT_ADDED) | (1 << MARK_GIT_BACKGROUND));
        }
        for (const auto& span : hunk.spans)
            sci.IndicatorFillRange(span.offset, span.length);
        if (hunk.deletionLine >= 0)
            sci.MarkerAdd(hunk.deletionLine, MARK_GIT_DELETED);
    }
    sci.SetIndicatorCurrent(previous);
}

void CMainWindow::RefreshGitOverlay()
{
    if (m_hoverJob.valid() && m_hoverJob.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready)
    {
        auto text = m_hoverJob.get();
        if (m_hoverStop && !*m_hoverStop && !text.empty() && !m_editor.Scintilla().CallTipActive())
        {
            m_editor.Scintilla().CallTipShow(m_editor.Scintilla().PositionFromLine(m_hoverLine), text.c_str());
            m_showingBlame = true;
        }
    }
    auto id = m_tabBar.GetCurrentTabId();
    if (!m_showGitChanges || !m_docManager.HasDocumentID(id))
        return;
    const auto& doc = m_docManager.GetDocumentFromID(id);
    auto path = doc.m_path;
    const auto mark = m_gitMarks.find(path);
    if (m_review.mode == Review::Mode::Working && mark != m_gitMarks.end() && !mark->second.originalPath.empty())
        path = mark->second.originalPath;
    if (path != m_overlayPath)
    {
        ClearGitOverlay();
        m_overlayPath = path;
    }
    if (m_overlayJob.valid())
    {
        if (m_overlayJob.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
            return;
        auto result = m_overlayJob.get();
        if (m_jobVersion == m_overlayVersion)
        {
            const bool redraw = m_drawnVersion != m_overlayVersion || m_overlay.hunks != result.hunks;
            m_overlay = std::move(result);
            if (m_jobRefreshedBaseline) m_baselineTime = GetTickCount64();
            if (redraw) DrawGitOverlay();
            m_drawnVersion = m_overlayVersion;
        }
    }
    auto& sci = m_editor.Scintilla();
    const auto length = sci.Length();
    if (path.empty() || !fitsGitOverlay(length, sci.LineCount()))
    {
        if (!m_overlay.hunks.empty())
        {
            m_overlay.hunks.clear();
            DrawGitOverlay();
        }
        return;
    }
    const auto now = GetTickCount64();
    const bool refresh = !m_baselineTime || (GetForegroundWindow() == m_hwnd && now - m_baselineTime > 15000);
    if (!refresh && m_drawnVersion == m_overlayVersion)
        return;

    std::string buffer;
    if (length && (refresh || m_overlay.baseline))
        buffer.assign(static_cast<const char*>(sci.RangePointer(0, length)), length);
    m_jobVersion = m_overlayVersion;
    m_overlayJob = std::async(std::launch::async, CompareGitBuffer, std::move(path), doc.m_encoding,
                              std::move(buffer), m_overlay.baseline, refresh, std::cref(m_gitStopping), m_review);
    m_jobRefreshedBaseline = refresh;
}

void CMainWindow::DismissDeletedCodePreview()
{
    m_deletedCodePreview.dismiss(m_editor.Scintilla());
}

void CMainWindow::ShowGitDeletion(int line)
{
    DismissDeletedCodePreview();
    for (const auto& hunk : m_overlay.hunks)
        if (hunk.deletionLine == line && !hunk.deleted.empty())
        {
            m_keyboardPreview = false;
            m_deletedCodePreview.show(m_editor.Scintilla(), line, ("Deleted from baseline:\n" + hunk.deleted).c_str());
            break;
        }
}

void CMainWindow::NavigateGitChange(bool forward)
{
    const int previousPreview = m_deletedCodePreview.dismiss(m_editor.Scintilla());
    if (m_overlay.hunks.empty() || m_drawnVersion != m_overlayVersion)
        return;
    auto& sci = m_editor.Scintilla();
    const auto line = sci.LineFromPosition(sci.CurrentPos());
    const int target = m_overlay.adjacentLine(line, forward);
    if (target < 0)
        return;
    sci.EnsureVisible(target);
    sci.GotoLine(target);
    SetFocus(m_editor);
    if (target != previousPreview) ShowGitDeletion(target);
}


void CMainWindow::RefreshGitStatus()
{
    if (m_gitJob.valid())
    {
        if (m_gitJob.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
            return;
        auto result = m_gitJob.get();
        if (m_gitJobVersion == m_reviewVersion && result != m_gitMarks)
        {
            m_gitMarks.swap(result);
            ReviewCaption();
            m_fileTree.UpdateGitLabels();
            InvalidateRect(m_fileTree, nullptr, FALSE);
            InvalidateRect(m_tabBar, nullptr, FALSE);
        }
    }
    if (!m_gitRefreshNeeded && (GetForegroundWindow() != m_hwnd || GetTickCount64() - m_gitLastRefresh < 15000))
        return;
    auto dirs = m_fileTree.GetGitDirectories();
    for (int i = 0; i < m_tabBar.GetItemCount(); ++i)
    {
        auto id = m_tabBar.GetIDFromIndex(i);
        if (m_docManager.HasDocumentID(id))
        {
            auto parent = CPathUtils::GetParentDirectory(m_docManager.GetDocumentFromID(id).m_path);
            if (!parent.empty())
                dirs.insert(parent);
        }
    }
    m_gitLastRefresh = GetTickCount64();
    m_gitRefreshNeeded = false;
    auto folder = m_fileTree.NeedsWorkspaceMode() ? m_fileTree.GetPath() : std::wstring{};
    m_gitJobVersion = m_reviewVersion;
    m_gitJob = std::async(std::launch::async, [this, session = m_review, dirs = std::move(dirs), folder = std::move(folder),
                                               generation = m_fileTree.WorkspaceGeneration(), hwnd = m_hwnd] {
        if (!folder.empty())
        {
            const bool tracked = HasTrackedGitChanges(folder, m_gitStopping);
            if (!m_gitStopping) PostMessage(hwnd, WM_WORKSPACEGITMODE, generation, tracked);
        }
        auto marks = ReadGitStatus(dirs, m_gitStopping);
        if (!session.root.empty())
        {
            try
            {
                auto changes = session.changes(m_gitStopping);
                if (session.mode != Review::Mode::Working)
                    std::erase_if(marks, [&](const auto& pair) { return session.contains(pair.first); });
                for (auto& [file, change] : changes)
                {
                    const auto path = (session.root / file).wstring();
                    if (session.mode == Review::Mode::Working && !marks.contains(path)) continue;
                    auto& mark = marks[path];
                    if (session.mode != Review::Mode::Working)
                    {
                        mark.kind = static_cast<wchar_t>(change.kind);
                        mark.staged = session.mode == Review::Mode::Staged;
                        mark.unstaged = false;
                    }
                    mark.hidden = session.hideReviewed && change.reviewed;
                    mark.review = std::move(change);
                }
            }
            catch (const std::exception&)
            {
                if (session.mode != Review::Mode::Working)
                    std::erase_if(marks, [&](const auto& pair) { return session.contains(pair.first); });
            }
        }
        return marks;
    });
}

LRESULT CMainWindow::HandleFileTreeEvents(const NMHDR& nmHdr, WPARAM /*wParam*/, LPARAM lParam)
{
    LPNMTREEVIEW pNmTv = reinterpret_cast<LPNMTREEVIEWW>(lParam);
    switch (nmHdr.code)
    {
        case NM_RETURN:
        {
            bool isDir = false;
            bool isDot = false;
            auto path  = m_fileTree.GetPathForSelItem(&isDir, &isDot);
            if (!path.empty())
            {
                HandleTreePath(path, isDir, isDot);
                return TRUE;
            }
        }
        break;
        case NM_CLICK:
        case NM_DBLCLK:
        {
            bool isDir = false;
            bool isDot = false;
            auto path  = m_fileTree.GetPathForHitItem(&isDir, &isDot);
            if (path.empty())
                break;
            if (isDir && !isDot)
            {
                if (nmHdr.code == NM_DBLCLK)
                    return TRUE; // The first click already toggled this folder.
                TreeView_Expand(m_fileTree, m_fileTree.GetHitItem(), TVE_TOGGLE);
            }
            else if (nmHdr.code == NM_CLICK)
            {
                HandleTreePath(path, isDir, isDot);
                PostMessage(*this, WM_SETFOCUS, TRUE, 0);
            }
        }
        break;
        case NM_RCLICK:
        {
            // the tree control does not get the WM_CONTEXTMENU message.
            // see http://support.microsoft.com/kb/222905 for details about why
            // so we have to work around this and handle the NM_RCLICK instead
            // and send the WM_CONTEXTMENU message from here.
            SendMessage(m_fileTree, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(m_hwnd), GetMessagePos());
        }
        break;
        case TVN_ITEMEXPANDING:
        {
            m_fileTree.ExpandItem(pNmTv->itemNew.hItem, (pNmTv->action & TVE_EXPAND) != 0);
        }
        break;
        case NM_CUSTOMDRAW:
        {
            auto* draw = reinterpret_cast<LPNMTVCUSTOMDRAW>(lParam);
            const bool dark = CTheme::Instance().IsDarkTheme();
            if (draw->nmcd.dwDrawStage == CDDS_PREPAINT)
                return CDRF_NOTIFYITEMDRAW;
            if (draw->nmcd.dwDrawStage == CDDS_ITEMPREPAINT)
            {
                const auto* item = reinterpret_cast<const FileTreeItem*>(draw->nmcd.lItemlParam);
                if (item && !item->isDot && !item->maxDummy)
                {
                    auto it = m_gitMarks.find(item->path);
                    if (it != m_gitMarks.end() && !(draw->nmcd.uItemState & CDIS_SELECTED) && !CTheme::Instance().IsHighContrastMode())
                    {
                        draw->clrText = it->second.Color(dark);
                        if (dark)
                            draw->clrTextBk = CTheme::Instance().GetThemeColor(RGB(255, 255, 255), true);
                        return CDRF_DODEFAULT;
                    }
                }
            }
            if (dark)
            {
                LPNMTVCUSTOMDRAW lpNMCustomDraw = reinterpret_cast<LPNMTVCUSTOMDRAW>(lParam);
                // only do custom drawing when in dark theme
                switch (lpNMCustomDraw->nmcd.dwDrawStage)
                {
                    case CDDS_PREPAINT:
                        return CDRF_NOTIFYITEMDRAW;
                    case CDDS_ITEMPREPAINT:
                    {
                        if (IsWindows8OrGreater())
                        {
                            lpNMCustomDraw->clrText   = CTheme::Instance().GetThemeColor(RGB(0, 0, 0), true);
                            lpNMCustomDraw->clrTextBk = CTheme::Instance().GetThemeColor(RGB(255, 255, 255), true);
                        }
                        else
                        {
                            if ((lpNMCustomDraw->nmcd.uItemState & CDIS_SELECTED) != 0 &&
                                (lpNMCustomDraw->nmcd.uItemState & CDIS_FOCUS) == 0)
                            {
                                lpNMCustomDraw->clrTextBk = CTheme::Instance().GetThemeColor(RGB(255, 255, 255), true);
                                lpNMCustomDraw->clrText   = RGB(128, 128, 128);
                            }
                        }

                        return CDRF_DODEFAULT;
                    }
                    default:
                        break;
                }
                return CDRF_DODEFAULT;
            }
        }
        break;
        case TVN_GETINFOTIP:
        {
            auto pInfoTip = reinterpret_cast<NMTVGETINFOTIPW*>(pNmTv);
            auto path     = m_fileTree.GetPathForItem(pInfoTip->hItem);
            auto it = m_gitMarks.find(path);
            if (it != m_gitMarks.end())
                path += it->second.Tooltip();
            lstrcpyn(pInfoTip->pszText, path.c_str(), pInfoTip->cchTextMax);
        }
        break;
        default:
            break;
    }
    return 0;
}

void CMainWindow::HandleTreePath(const std::wstring& path, bool isDir, bool isDot)
{
    if (isDir)
    {
        if (isDot)
        {
            CMRU::Instance().AddPath(path);
            OpenWorkspaceFolder(path);
        }
    }
    else
    {
        if ((m_fileTree.ChangesOnly() || m_gitMarks.contains(path)) && m_fileTree.PreviewImage(path)) return;
        if (m_fileTree.ChangesOnly() && !PathFileExists(path.c_str())) return;
        bool         control   = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        unsigned int openFlags = OpenFlags::AddToMRU;
        if (control)
            openFlags |= OpenFlags::OpenIntoActiveTab;
        OpenFile(path, openFlags);
    }
}

std::vector<std::wstring> CMainWindow::GetFileListFromGlobPath(const std::wstring& path)
{
    std::vector<std::wstring> results;
    if (path.find_first_of(L"*?") == std::string::npos)
    {
        results.push_back(path);
        return results;
    }
    CDirFileEnum enumerator(path);
    bool         bIsDir = false;
    std::wstring enumPath;
    while (enumerator.NextFile(enumPath, &bIsDir, false))
    {
        if (!bIsDir)
        {
            results.push_back(enumPath);
        }
    }

    return results;
}

void CMainWindow::HandleStatusBar(WPARAM wParam, LPARAM lParam)
{
    switch (wParam)
    {
        case WM_LBUTTONUP:
        {
            switch (lParam)
            {
                case STATUSBAR_TABS:
                {
                    auto  pos = GetMessagePos();
                    POINT pt  = {GET_X_LPARAM(pos), GET_Y_LPARAM(pos)};
                    ScreenToClient(m_statusBar, &pt);
                    ShowTablistDropdown(m_statusBar, pt.x, pt.y, false);
                }
                break;
                default:
                    break;
            }
        }
        break;
        case WM_CONTEXTMENU:
        {
            switch (lParam)
            {
                case STATUSBAR_ZOOM:
                    HandleStatusBarZoom();
                    break;
                case STATUSBAR_EOL_FORMAT:
                    HandleStatusBarEOLFormat();
                    break;
                default:
                    break;
            }
            break;
        }
        case WM_LBUTTONDBLCLK:
        {
            switch (lParam)
            {
                case STATUSBAR_CUR_POS:
                    DoCommand(cmdGotoLine, 0);
                    break;
                case STATUSBAR_TABSPACE:
                    DoCommand(cmdUseTabs, 0);
                    break;
                case STATUSBAR_R2L:
                {
                    auto biDi = m_editor.Scintilla().Bidirectional();
                    m_editor.SetReadDirection(biDi == Scintilla::Bidirectional::R2L ? Scintilla::Bidirectional::Disabled : Scintilla::Bidirectional::R2L);
                    auto& doc     = m_docManager.GetModDocumentFromID(m_tabBar.GetCurrentTabId());
                    doc.m_readDir = m_editor.Scintilla().Bidirectional();
                }
                break;
                case STATUSBAR_TYPING_MODE:
                    m_editor.Scintilla().EditToggleOvertype();
                    break;
                case STATUSBAR_ZOOM:
                    m_editor.Scintilla().SetZoom(0);
                    break;
                case STATUSBAR_EDITORCONFIG:
                {
                    auto& doc                 = m_docManager.GetModDocumentFromID(m_tabBar.GetCurrentTabId());
                    auto  editorConfigEnabled = CEditorConfigHandler::Instance().IsEnabled(doc.m_path);
                    CEditorConfigHandler::Instance().EnableForPath(doc.m_path, !editorConfigEnabled);
                    if (!editorConfigEnabled)
                        CEditorConfigHandler::Instance().ApplySettingsForPath(doc.m_path, &m_editor, doc, true);
                }
                break;
                default:
                    break;
            }
            UpdateStatusBar(true);
        }
        break;
        default:
            break;
    }
}

void CMainWindow::HandleStatusBarEOLFormat()
{
    DWORD msgPos = GetMessagePos();
    int   xPos   = GET_X_LPARAM(msgPos);
    int   yPos   = GET_Y_LPARAM(msgPos);

    HMENU hPopup = CreatePopupMenu();
    if (!hPopup)
        return;
    OnOutOfScope(
        DestroyMenu(hPopup););
    auto                       currentEolMode   = m_editor.Scintilla().EOLMode();
    EOLFormat                  currentEolFormat = toEolFormat(currentEolMode);
    static constexpr EOLFormat options[]        = {EOLFormat::Win_Format, EOLFormat::Mac_Format, EOLFormat::Unix_Format};
    constexpr size_t           numOptions       = std::size(options);
    for (size_t i = 0; i < numOptions; ++i)
    {
        std::wstring eolName       = getEolFormatDescription(options[i]);
        UINT         menuItemFlags = MF_STRING;
        if (options[i] == currentEolFormat)
            menuItemFlags |= MF_CHECKED | MF_DISABLED;
        AppendMenu(hPopup, menuItemFlags, i + 1, eolName.c_str());
    }
    auto result = TrackPopupMenu(hPopup, TPM_RIGHTALIGN | TPM_TOPALIGN | TPM_RETURNCMD, xPos, yPos, 0, *this, nullptr);
    if (result != FALSE)
    {
        size_t optionIndex       = static_cast<size_t>(result) - 1;
        auto   selectedEolFormat = options[optionIndex];
        if (selectedEolFormat != currentEolFormat)
        {
            auto selectedEolMode = toEolMode(selectedEolFormat);
            m_editor.Scintilla().SetEOLMode(selectedEolMode);
            m_editor.Scintilla().ConvertEOLs(selectedEolMode);
            auto id = m_tabBar.GetCurrentTabId();
            if (m_docManager.HasDocumentID(id))
            {
                auto& doc    = m_docManager.GetModDocumentFromID(id);
                doc.m_format = selectedEolFormat;
                UpdateStatusBar(true);
            }
        }
    }
}

void CMainWindow::HandleStatusBarZoom()
{
    DWORD msgPos = GetMessagePos();
    int   xPos   = GET_X_LPARAM(msgPos);
    int   yPos   = GET_Y_LPARAM(msgPos);

    HMENU hPopup = CreatePopupMenu();
    if (hPopup)
    {
        OnOutOfScope(
            DestroyMenu(hPopup););
        AppendMenu(hPopup, MF_STRING, 25, GetZoomPC(25).c_str());
        AppendMenu(hPopup, MF_STRING, 50, GetZoomPC(50).c_str());
        AppendMenu(hPopup, MF_STRING, 75, GetZoomPC(75).c_str());
        AppendMenu(hPopup, MF_STRING, 100, GetZoomPC(100).c_str());
        AppendMenu(hPopup, MF_STRING, 125, GetZoomPC(125).c_str());
        AppendMenu(hPopup, MF_STRING, 150, GetZoomPC(150).c_str());
        AppendMenu(hPopup, MF_STRING, 175, GetZoomPC(175).c_str());
        AppendMenu(hPopup, MF_STRING, 200, GetZoomPC(200).c_str());

        // Note the font point size is a factor in what determines the zoom percentage the user actually gets.
        // So the values above are estimates. However, the status bar shows the true/exact setting that resulted.
        // This might be necessary as the user can adjust the zoom through ctrl + mouse wheel to get finer/other settings
        // than we offer here. We could round and lie to make the status bar and estimates match (meh) or
        // we could show real size in the menu to be consistent (arguably better), but we don't take either approach yet,
        // and opt to show the user nice instantly relate-able percentages that we then don't quite honor precisely in practice.
        auto cmd = TrackPopupMenu(hPopup, TPM_RIGHTALIGN | TPM_TOPALIGN | TPM_RETURNCMD, xPos, yPos, 0, *this, nullptr);
        if (cmd != 0)
            SetZoomPC(cmd);
    }
}

LRESULT CMainWindow::DoCommand(WPARAM wParam, LPARAM lParam)
{
    auto id = LOWORD(wParam);
    if (id != cmdNextGitChange && id != cmdPrevGitChange) DismissDeletedCodePreview();
    switch (id)
    {
        case cmdSchemeConsole:
        case cmdSchemeEvaluate:
        case cmdSchemeDocument:
        case cmdSchemeInline:
        case cmdSchemeRun:
        case cmdSchemeExpand:
        case cmdSchemePrevious:
        case cmdSchemeNext:
        case cmdSchemeCallers:
        case cmdSchemeInstall:
        case cmdSchemeInterpreter:
            SchemeCommand(id);
            break;
        case cmdReviewTools:
        case cmdSaveCheckpoint:
        case cmdMarkReviewed:
        case cmdHideReviewed:
        case cmdReviewNote:
        case cmdCopyReview:
        case cmdSignatureChanges:
        case cmdChangedFunctions:
        case cmdRevertChange:
            ReviewCommand(id);
            break;
        case cmdWorkspaceChangesOnly:
            m_fileTree.SetChangesOnly(!m_fileTree.ChangesOnly());
            break;
        case cmdShowGitChanges:
            m_showGitChanges = !m_showGitChanges;
            CIniSettings::Instance().SetInt64(L"View", L"ShowGitChanges", m_showGitChanges);
            ClearGitOverlay();
            g_pFramework->InvalidateUICommand(id, UI_INVALIDATIONS_PROPERTY, &UI_PKEY_BooleanValue);
            break;
        case cmdNextChangedFile:
        case cmdPrevChangedFile:
            m_fileTree.NavigateChangedFile(id == cmdPrevChangedFile);
            SetFocus(m_editor);
            break;
        case cmdNextGitChange:
        case cmdPrevGitChange:
            NavigateGitChange(id == cmdNextGitChange);
            break;
        case cmdExit:
            PostMessage(m_hwnd, WM_CLOSE, 0, 0);
            break;
        case cmdNew:
            OpenNewTab();
            break;
        case cmdClose:
            CloseTab(m_tabBar.GetCurrentTabIndex());
            break;
        case cmdCloseAll:
            CloseAllTabs();
            break;
        case cmdCloseAllButThis:
            CloseAllButCurrentTab();
            break;
        case cmdCopyPath:
            CopyCurDocPathToClipboard();
            break;
        case cmdCopyName:
            CopyCurDocNameToClipboard();
            break;
        case cmdCopyDir:
            CopyCurDocDirToClipboard();
            break;
        case cmdExplore:
            ShowCurDocInExplorer();
            break;
        case cmdExploreProperties:
            ShowCurDocExplorerProperties();
            break;
        case cmdPasteHistory:
            PasteHistory();
            break;
        case cmdTabListDropdownMenu:
            ShowTablistDropdown(reinterpret_cast<HWND>(lParam), 0, 0, true);
            break;
        case cmdOnlineHelp:
        {
            const auto url = CUnicodeUtils::StdGetUnicode(OnlineHelpUrl);
            SHELLEXECUTEINFOW info{};
            info.cbSize = sizeof(info);
            info.fMask  = SEE_MASK_FLAG_NO_UI;
            info.hwnd   = *this;
            info.lpVerb = L"open";
            info.lpFile = url.c_str();
            info.nShow  = SW_SHOWNORMAL;
            if (!ShellExecuteExW(&info))
                MessageBoxW(*this, (L"Could not open the default browser.\n\n" + url).c_str(), L"Online Help", MB_OK | MB_ICONERROR);
            break;
        }
        case cmdAbout:
            About();
            break;
        case cmdCommandPalette:
            ShowCommandPalette();
            break;
        case cmdSettings:
        {
            CSettingsDlg dlg;
            dlg.DoModal(g_hInst, IDD_SETTINGS, *this);
        }
        break;
        case cmdAutocompleteConfig:
        {
            CAutoCompleteConfigDlg dlg(this);
            dlg.DoModal(g_hRes, IDD_CODESNIPPETS, *this);
        }
        break;
        case cmdAutoComplete:
        {
            SCNotification scn{};
            scn.ch         = ' ';
            scn.nmhdr.code = SCN_CHARADDED;
            m_autoCompleter.HandleScintillaEvents(&scn);
        }
        break;
        case cmdNextLexer:
        {
#ifdef _DEBUG
            // just for testing lexers
            auto  ls          = CLexStyles::Instance().GetLanguages();
            auto& doc         = m_docManager.GetModDocumentFromID(m_tabBar.GetCurrentTabId());
            auto  currentLang = CUnicodeUtils::StdGetUnicode(doc.GetLanguage());
            bool  found       = false;
            for (const auto& l : ls)
            {
                if (found)
                {
                    auto lang = CUnicodeUtils::StdGetUTF8(l);
                    m_editor.SetupLexerForLang(lang);
                    CLexStyles::Instance().SetLangForPath(doc.m_path, lang);
                    doc.SetLanguage(lang);
                    UpdateStatusBar(true);
                    break;
                }
                if (l == currentLang)
                    found = true;
            }
#endif
        }
        break;
        default:
        {
            ICommand* pCmd = CCommandHandler::Instance().GetCommand(id);
            if (pCmd)
                pCmd->Execute();
        }
        break;
    }
    return 1;
}
