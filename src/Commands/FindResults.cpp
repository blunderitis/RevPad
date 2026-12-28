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

extern std::string g_sHighlightString;

// Will work with vector or deque.
template <typename T>
void moveAppend(T& dst, T& src)
{
    if (dst.empty())
        dst = std::move(src);
    else
    {
        dst.insert(dst.end(),
                   std::make_move_iterator(src.begin()),
                   std::make_move_iterator(src.end()));
        src.clear();
    }
}

LRESULT CFindReplaceDlg::DoListNotify(LPNMITEMACTIVATE lpNMItemActivate)
{
    switch (lpNMItemActivate->hdr.code)
    {
        case LVN_GETINFOTIP:
        {
            LPNMLVGETINFOTIP tip       = reinterpret_cast<LPNMLVGETINFOTIPW>(lpNMItemActivate);
            int              itemIndex = static_cast<size_t>(tip->iItem);
            if (itemIndex < 0 || itemIndex >= static_cast<int>(m_searchResults.size()))
            {
                assert(false);
                return 0;
            }
            const auto& sr = m_searchResults[itemIndex];
            if (sr.docID.IsValid())
            {
                const auto& doc = GetDocumentFromID(sr.docID);
                _snwprintf_s(tip->pszText, tip->cchTextMax, _TRUNCATE, L"%s (#%d)",
                             doc.m_path.c_str(), itemIndex);
            }
            else if (sr.hasPath())
            {
                _snwprintf_s(tip->pszText, tip->cchTextMax, _TRUNCATE, L"%s (#%d)",
                             m_foundPaths[sr.pathIndex].c_str(), itemIndex);
            }
            break;
        }
        case LVN_GETDISPINFO:
            // Note: the listview is Owner Draw which means you draw it,
            // but you still need to tell the list what exactly the text is
            // that you intend to draw or things like clicking the header to
            // re-size won't work.
            return GetListItemDispInfo(reinterpret_cast<NMLVDISPINFO*>(lpNMItemActivate));

        case LVN_ITEMCHANGED:
        {
            bool controlDown = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (controlDown)
                OnListItemChanged(reinterpret_cast<LPNMLISTVIEW>(lpNMItemActivate));
            break;
        }
        case NM_CLICK:
        {
            int item = lpNMItemActivate->iItem;
            if (item > 0)
                m_trackingOn = false;
            break;
        }
        case NM_DBLCLK:
            DoListItemAction(lpNMItemActivate->iItem);
            break;
        case NM_SETFOCUS:
            SetDefaultButton(IDC_FINDRESULTSACTION, true);
            break;
        case NM_KILLFOCUS:
            RestorePreviousDefaultButton();
            break;
        case NM_CUSTOMDRAW:
            return DrawListItem(reinterpret_cast<NMLVCUSTOMDRAW*>(lpNMItemActivate));
        default:
            break;
    }
    return 0;
}

LRESULT CFindReplaceDlg::GetListItemDispInfo(NMLVDISPINFO* pDispInfo) const
{
    if ((pDispInfo->item.mask & LVIF_TEXT) != 0)
    {
        if (pDispInfo->item.pszText == nullptr)
            return 0;
        pDispInfo->item.pszText[0] = 0;
        int itemIndex              = pDispInfo->item.iItem;
        if (itemIndex < 0 || itemIndex >= static_cast<int>(m_searchResults.size()))
            return 0;

        std::wstring sTemp;
        const auto&  item = m_searchResults[itemIndex];
        switch (pDispInfo->item.iSubItem)
        {
            case 0: // file
                if (!item.docID.IsValid())
                    sTemp = CPathUtils::GetFileName(m_foundPaths[item.pathIndex]);
                else
                    sTemp = GetTitleForDocID(item.docID);
                StringCchCopy(pDispInfo->item.pszText, pDispInfo->item.cchTextMax, sTemp.c_str());
                break;

            case 1: // line
                if (m_searchType == IDC_FINDFILES)
                {
                    auto parent = CPathUtils::GetParentDirectory(m_foundPaths[item.pathIndex]);
                    StringCchCopy(pDispInfo->item.pszText, pDispInfo->item.cchTextMax, parent.c_str());
                }
                else
                {
                    sTemp = std::to_wstring(item.line + 1);
                    StringCchCopy(pDispInfo->item.pszText, pDispInfo->item.cchTextMax, sTemp.c_str());
                }
                break;

            case 2: // line text
                if (m_searchType != IDC_FINDFILES)
                    StringCchCopy(pDispInfo->item.pszText, pDispInfo->item.cchTextMax, item.lineText.c_str());
                break;
            default:
                break;
        }
    }
    return 0;
}

LRESULT CFindReplaceDlg::DrawListItem(NMLVCUSTOMDRAW* pLVCD)
{
    switch (pLVCD->nmcd.dwDrawStage)
    {
        case CDDS_PREPAINT:
            return CDRF_NOTIFYITEMDRAW;
        case CDDS_ITEMPREPAINT:
            // Tell Windows to send draw notifications for each subitem.
            return CDRF_NOTIFYSUBITEMDRAW;
        case CDDS_ITEMPREPAINT | CDDS_ITEM | CDDS_SUBITEM:
        {
            pLVCD->clrText = CTheme::Instance().GetThemeColor(::GetSysColor(COLOR_WINDOWTEXT));
            switch (pLVCD->iSubItem)
            {
                case 0: // file
                case 1: // line/path
                    return CDRF_DODEFAULT;

                case 2: // line text
                    return DrawListItemWithMatches(pLVCD);
                default:
                    break;
            }
            break;
        }
        default:
            break;
    }
    return CDRF_DODEFAULT;
}

LRESULT CFindReplaceDlg::DrawListItemWithMatches(NMLVCUSTOMDRAW* pLVCD)
{
    HWND      hListControl = pLVCD->nmcd.hdr.hwndFrom;
    const int itemIndex    = static_cast<int>(pLVCD->nmcd.dwItemSpec);
    if (itemIndex < 0 || itemIndex >= static_cast<int>(m_searchResults.size()))
        return CDRF_DODEFAULT;

    const CSearchResult& searchResult  = m_searchResults[itemIndex];
    const std::wstring&  text          = searchResult.lineText;
    size_t               matchStart    = searchResult.posInLineStart;
    size_t               matchEnd      = searchResult.posInLineEnd;

    constexpr auto       mainDrawFlags = DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS;

    if (matchStart == matchEnd)
        return CDRF_DODEFAULT;

    // Even though we initialize the 'rect' here with nmcd.rc,
    // we must not use it but use the rects from GetItemRect()
    // and GetSubItemRect(). Because on XP, the nmcd.rc has
    // bogus data in it.
    RECT rect = pLVCD->nmcd.rc;
    // find the margin where the text label starts
    RECT labelRC{}, boundsRC{}, iconRC{};

    ListView_GetItemRect(hListControl, itemIndex, &labelRC, LVIR_LABEL);
    ListView_GetItemRect(hListControl, itemIndex, &iconRC, LVIR_ICON);
    ListView_GetItemRect(hListControl, itemIndex, &boundsRC, LVIR_BOUNDS);

    // DrawListColumnBackground(pLVCD);
    int leftMargin = labelRC.left - boundsRC.left;
    if (pLVCD->iSubItem)
        leftMargin -= (iconRC.right - iconRC.left);

    if (pLVCD->iSubItem != 0)
        ListView_GetSubItemRect(hListControl, itemIndex, pLVCD->iSubItem, LVIR_BOUNDS, &rect);

    int borderWidth = 0;
    if (IsAppThemed())
    {
        HTHEME hTheme = OpenThemeData(*this, L"LISTVIEW");
        GetThemeMetric(hTheme, pLVCD->nmcd.hdc, LVP_LISTITEM, LISS_NORMAL, TMT_BORDERSIZE, &borderWidth);
        CloseThemeData(hTheme);
    }
    else
    {
        borderWidth = GetSystemMetrics(SM_CXBORDER);
    }

    if (ListView_GetExtendedListViewStyle(hListControl) & LVS_EX_CHECKBOXES)
    {
        // I'm not very happy about this fixed margin here but I haven't found a way
        // to ask the system what the margin really is.
        // At least it works on XP/Vista/win7 even with increased font sizes
        leftMargin = 4;
    }

    LVITEM item{};
    item.iItem     = itemIndex;
    item.iSubItem  = 0;
    item.mask      = LVIF_IMAGE | LVIF_STATE;
    item.stateMask = static_cast<UINT>(-1);
    ListView_GetItem(hListControl, &item);
    assert(item.iItem == itemIndex);

    // Draw the icon for the first column.
    if (pLVCD->iSubItem == 0)
    {
        rect       = boundsRC;
        rect.right = rect.left + ListView_GetColumnWidth(hListControl, 0) - 2 * borderWidth;
        rect.left  = iconRC.left;

        if (item.iImage >= 0)
        {
            POINT      pt{rect.left, rect.top};
            HIMAGELIST hImgList = ListView_GetImageList(hListControl, LVSIL_SMALL);
            ImageList_Draw(hImgList, item.iImage, pLVCD->nmcd.hdc, pt.x, pt.y, ILD_TRANSPARENT);
            leftMargin -= iconRC.left;
        }
        else
        {
            int state = 0;
            if ((item.state & LVIS_SELECTED) != 0)
            {
                if (ListView_GetHotItem(hListControl) == itemIndex)
                    state = CBS_CHECKEDHOT;
                else
                    state = CBS_CHECKEDNORMAL;
            }
            else
            {
                if (ListView_GetHotItem(hListControl) == itemIndex)
                    state = CBS_UNCHECKEDHOT;
            }
            if (state && (ListView_GetExtendedListViewStyle(hListControl) & LVS_EX_CHECKBOXES))
            {
                RECT irc = boundsRC;
                irc.left += borderWidth;
                irc.right     = iconRC.left;
                HTHEME hTheme = OpenThemeData(*this, L"BUTTON");
                DrawThemeBackground(hTheme, pLVCD->nmcd.hdc, BP_CHECKBOX, state, &irc, nullptr);
                CloseThemeData(hTheme);
            }
        }
    }
    InflateRect(&rect, -(2 * borderWidth), 0);

    // NOTE: Be aware of the comment about this field in the NM_CUSTOMDRAW event.
    COLORREF textColor = pLVCD->clrText;

    SetTextColor(pLVCD->nmcd.hdc, textColor);
    SetBkMode(pLVCD->nmcd.hdc, TRANSPARENT);

    rect.left += leftMargin;
    RECT     rc = rect;

    LVCOLUMN column{};
    column.mask = LVCF_FMT;
    ListView_GetColumn(hListControl, pLVCD->iSubItem, &column);
    // Is the column left- or right-aligned? (we don't handle centered yet).
    if (column.fmt & LVCFMT_RIGHT)
    {
        DrawText(pLVCD->nmcd.hdc, text.c_str(), -1, &rc, mainDrawFlags | DT_CALCRECT);
        rect.left = rect.right - (rc.right - rc.left);
        if (!IsAppThemed())
        {
            rect.left += 2 * borderWidth;
            rect.right += 2 * borderWidth;
        }
    }

    rc = rect;

    if (m_resultsType == ResultsType::FileNames || m_resultsType == ResultsType::FirstLines)
    {
        DrawText(pLVCD->nmcd.hdc, text.c_str(), static_cast<int>(text.size()), &rc, mainDrawFlags);
        return CDRF_SKIPDEFAULT;
    }

    bool invalid = (matchStart >= text.size() || matchEnd > text.size() || matchEnd < matchStart);
    // Functions are a kind of match but we don't know where exactly.
    // Same is true of anything with invalid data.
    if (m_resultsType == ResultsType::Functions || invalid)
    {
        auto oldColor = SetTextColor(pLVCD->nmcd.hdc, MATCH_COLOR);
        DrawText(pLVCD->nmcd.hdc, text.c_str(), static_cast<int>(text.size()), &rc, mainDrawFlags);
        SetTextColor(pLVCD->nmcd.hdc, oldColor);
        return CDRF_SKIPDEFAULT;
    }

    // Regex search can match over several lines, but here we only draw one line.
    // Draw the text before the match.
    int beforeMatchLen = static_cast<int>(matchStart);
    int matchLen       = static_cast<int>(matchEnd - matchStart);
    int afterMatchLen  = static_cast<int>(text.size() - matchEnd);

    if (beforeMatchLen > 0) // Draw the line text before the match.
    {
        DrawText(pLVCD->nmcd.hdc, text.c_str(), beforeMatchLen, &rc, mainDrawFlags);
        DrawText(pLVCD->nmcd.hdc, text.c_str(), beforeMatchLen, &rc, mainDrawFlags | DT_CALCRECT);
        rect.left = rc.right;
    }
    rc = rect;
    // DT_CALCRECT does not account for the last character that's not fully drawn but clipped,
    // it only calculates until the last char that's fully drawn. To avoid drawing
    // beyond the rect, only draw matches and after-match text if we have at least 4 pixels
    // left to draw.
    if ((matchLen > 0) && (rect.left + 4 < rect.right)) // Draw the text that is the match.
    {
        auto oldColor = SetTextColor(pLVCD->nmcd.hdc, MATCH_COLOR);
        DrawText(pLVCD->nmcd.hdc, &text[matchStart], matchLen, &rc, mainDrawFlags);
        DrawText(pLVCD->nmcd.hdc, &text[matchStart], matchLen, &rc, mainDrawFlags | DT_CALCRECT);
        rect.left = rc.right;
        SetTextColor(pLVCD->nmcd.hdc, oldColor);
    }
    rc = rect;
    if ((afterMatchLen > 0) && (rect.left + 4 < rect.right)) // Draw the line text after the match.
        DrawText(pLVCD->nmcd.hdc, &text[matchEnd], afterMatchLen, &rc, mainDrawFlags);

    return CDRF_SKIPDEFAULT;
}

RECT CFindReplaceDlg::DrawListColumnBackground(NMLVCUSTOMDRAW* pLVCD)
{
    HWND      hListControl = pLVCD->nmcd.hdr.hwndFrom;
    const int itemIndex    = static_cast<int>(pLVCD->nmcd.dwItemSpec);

    // Get the selected state of the item being drawn.
    LVITEM    rItem{};
    rItem.mask      = LVIF_STATE;
    rItem.iItem     = itemIndex;
    rItem.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
    ListView_GetItem(hListControl, &rItem);

    RECT rect{};
    ListView_GetSubItemRect(hListControl, itemIndex, pLVCD->iSubItem, LVIR_BOUNDS, &rect);

    // The rect we get for column 0 always extends over the whole row instead of just
    // the column itself. Since we must not redraw the background for the whole row (other columns
    // might not be asked to redraw), we have to find the right border of the column
    // another way.
    if (pLVCD->iSubItem == 0)
        rect.right = ListView_GetColumnWidth(hListControl, 0);

    // Fill the background.
    if (IsAppThemed())
    {
        auto brush = ::CreateSolidBrush(CTheme::Instance().GetThemeColor(::GetSysColor(COLOR_WINDOW)));
        if (brush == nullptr)
            return rect;

        ::FillRect(pLVCD->nmcd.hdc, &rect, brush);
        ::DeleteObject(brush);

        HTHEME hTheme = OpenThemeData(*this, L"Explorer::ListView");
        int    state  = (pLVCD->nmcd.uItemState & CDIS_HOT) ? LISS_HOT : LISS_NORMAL;
        if ((rItem.state & LVIS_SELECTED) != 0)
        {
            if (::GetFocus() == hListControl)
                state = (pLVCD->nmcd.uItemState & CDIS_HOT) ? LISS_HOTSELECTED : LISS_SELECTED;
            else
                state = LISS_SELECTEDNOTFOCUS;
        }
        if (IsThemeBackgroundPartiallyTransparent(hTheme, LVP_LISTDETAIL, state))
            DrawThemeParentBackground(*this, pLVCD->nmcd.hdc, &rect);
        // don't draw the background if state is normal:
        // it would draw a border around the item/subitem, which is *not* how the
        // item should look!
        if (state != LISS_NORMAL)
        {
            DrawThemeBackground(hTheme, pLVCD->nmcd.hdc, LVP_LISTITEM, state, &rect, nullptr);
        }
        CloseThemeData(hTheme);
    }
    else
    {
        HBRUSH brush = nullptr;
        if ((rItem.state & LVIS_SELECTED) != 0)
        {
            if (::GetFocus() == hListControl)
                brush = CreateSolidBrush(CTheme::Instance().GetThemeColor(::GetSysColor(COLOR_HIGHLIGHT)));
            else
                brush = CreateSolidBrush(CTheme::Instance().GetThemeColor(::GetSysColor(COLOR_BTNFACE)));
        }
        else
            brush = CreateSolidBrush(CTheme::Instance().GetThemeColor(::GetSysColor(COLOR_WINDOW)));
        if (brush == nullptr)
            return rect;

        ::FillRect(pLVCD->nmcd.hdc, &rect, brush);
        ::DeleteObject(brush);
    }

    return rect;
}

void CFindReplaceDlg::ShowResults(bool bShow)
{
    RECT windowRect{}, infoRect{};
    GetWindowRect(*this, &windowRect);
    GetWindowRect(GetDlgItem(*this, IDC_SEARCHINFO), &infoRect);
    int  height       = infoRect.bottom - windowRect.top;
    HWND hListControl = GetDlgItem(*this, IDC_FINDRESULTS);
    auto isVisible    = IsWindowVisible(hListControl);
    if (bShow && !isVisible)
    {
        MoveWindow(*this, windowRect.left, windowRect.top, windowRect.right - windowRect.left, height + 300, TRUE);
        ShowWindow(hListControl, SW_SHOW);
    }
    else if (!bShow && isVisible)
    {
        MoveWindow(*this, windowRect.left, windowRect.top, windowRect.right - windowRect.left, height + 15, TRUE);
        ShowWindow(hListControl, SW_HIDE);
    }
}

void CFindReplaceDlg::InitResultsList()
{
    m_trackingOn      = true;

    HWND hListControl = GetDlgItem(*this, IDC_FINDRESULTS);
    // SetWindowTheme(hListControl, L"Explorer", nullptr);
    ListView_SetItemCountEx(hListControl, 0, 0);

    if (m_resultsListInitialized != ResultsType::Unknown && m_resultsListInitialized == m_resultsType)
        return;

    auto hListHeader = ListView_GetHeader(hListControl);
    int  c           = Header_GetItemCount(hListHeader) - 1;
    while (c >= 0)
        ListView_DeleteColumn(hListControl, c--);

    DWORD exStyle = LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP | LVS_EX_LABELTIP | LVS_EX_FULLROWSELECT;
    ListView_SetExtendedListViewStyle(hListControl, exStyle);

    // NOTE: m_searchType or m_resultsType could be set here to adjust the titles if need be.
    auto      filesOnly = m_resultsType == ResultsType::FileNames;
    ResString sFile(g_hRes, IDS_FINDRESULT_HEADERFILE);
    ResString sLine(g_hRes, filesOnly ? IDS_FINDRESULT_HEADERPATH : IDS_FINDRESULT_HEADERLINE);
    ResString sLineText(g_hRes, IDS_FINDRESULT_HEADERLINETEXT);

    LVCOLUMN  lvc{};
    lvc.mask    = LVCF_TEXT | LVCF_FMT;
    lvc.fmt     = LVCFMT_LEFT;
    // Note: pszText does not change what it points to here despite not being const.
    lvc.pszText = const_cast<LPWSTR>(sFile.c_str());
    ListView_InsertColumn(hListControl, 0, &lvc);
    lvc.pszText = const_cast<LPWSTR>(sLine.c_str());
    lvc.fmt     = filesOnly ? LVCFMT_LEFT : LVCFMT_RIGHT;
    ListView_InsertColumn(hListControl, 1, &lvc);
    if (!filesOnly)
    {
        lvc.fmt     = LVCFMT_LEFT;
        lvc.pszText = const_cast<LPWSTR>(sLineText.c_str());
        ListView_InsertColumn(hListControl, 2, &lvc);
    }

    ListView_SetColumnWidth(hListControl, 0, 200);
    ListView_SetColumnWidth(hListControl, 1, filesOnly ? LVSCW_AUTOSIZE_USEHEADER : 70);
    if (!filesOnly)
        ListView_SetColumnWidth(hListControl, 2, LVSCW_AUTOSIZE_USEHEADER);
    m_resultsListInitialized = m_resultsType;
}

void CFindReplaceDlg::CheckRegex(bool flash)
{
    try
    {
        auto              findText = GetDlgItemText(IDC_SEARCHCOMBO);
        const std::wregex ignEx(findText.get(),
                                std::regex_constants::icase | std::regex_constants::ECMAScript);
        Clear(IDC_SEARCHINFO);
    }
    catch (const std::exception&)
    {
        SetInfoText(IDS_REGEX_NOTOK, flash ? AlertMode::Flash : AlertMode::None);
    }
}

void CFindReplaceDlg::EnableControls(bool bEnable)
{
    DialogEnableWindow(IDC_FINDBTN, bEnable);
    DialogEnableWindow(IDC_FINDPREVIOUS, bEnable);
    DialogEnableWindow(IDC_FINDALL, bEnable);
    DialogEnableWindow(IDC_FINDALLINTABS, bEnable);
    DialogEnableWindow(IDC_REPLACEBTN, bEnable);
    DialogEnableWindow(IDC_REPLACEALLBTN, bEnable);
    DialogEnableWindow(IDC_FINDALLINDIR, bEnable);
    DialogEnableWindow(IDC_SEARCHCOMBO, bEnable);
    DialogEnableWindow(IDC_REPLACECOMBO, bEnable);
    DialogEnableWindow(IDC_MATCHWORD, bEnable);
    DialogEnableWindow(IDC_MATCHREGEX, bEnable);
    DialogEnableWindow(IDC_MATCHCASE, bEnable);
    DialogEnableWindow(IDC_FUNCTIONS, bEnable);
    DialogEnableWindow(IDC_SETSEARCHFOLDER, bEnable);
    DialogEnableWindow(IDC_SETSEARCHFOLDERCURRENT, bEnable);
    DialogEnableWindow(IDC_SEARCHFOLDERFOLLOWTAB, bEnable);
    DialogEnableWindow(IDC_SETSEARCHFOLDERTOPARENT, bEnable);
    DialogEnableWindow(IDC_SEARCHSUBFOLDERS, bEnable);
    DialogEnableWindow(IDC_FINDFILES, bEnable);
    DialogEnableWindow(IDC_SEARCHFOLDER, bEnable);
    DialogEnableWindow(IDC_SEARCHFILES, bEnable);
    if (GetDlgItem(*this, IDC_EXCLUDEFOLDERS)) DialogEnableWindow(IDC_EXCLUDEFOLDERS, bEnable);
}

void CFindReplaceDlg::DoClose()
{
    // If the user closes the window soon after an error,
    // then re-opens, the previous error will be there which will
    // will make it look like they just did a new search or something.
    KillTimer(*this, TIMER_INFOSTRING);
    Clear(IDC_SEARCHINFO);

    ShowResults(false);
    ShowWindow(*this, SW_HIDE);
    g_sHighlightString.clear();
    DocScrollUpdate();
    // Search results can get quite large (especially for find in files with sub-folders)
    // so ensure the results are discarded when the dialog is closed.
    // Modeless dialogs are hidden and not destroyed on close so we don't want results
    // still taking up memory.
    // Note: at this time shrink_to_fit doesn't appear to be as effective as swap.

    // Intentional use of scope is to encourage early destruction.
    {
        SearchResults esr;
        std::swap(m_searchResults, esr);
        SearchPaths esp;
        std::swap(m_foundPaths, esp);
    }
    {
        SearchResults esr;
        std::swap(m_pendingSearchResults, esr);
        SearchPaths esp;
        std::swap(m_pendingFoundPaths, esp);
    }
    // Reset the window to it's starting size.
    // Most users will probably find resetting the size helpful.
    // Resetting the position is more subjective and could be irritating so we don't do that.
    // Some experimentation may be required to find the best default. For now just do size.
    SetWindowPos(*this, nullptr, 0, 0, m_originalSize.cx, m_originalSize.cy,
                 SWP_NOACTIVATE | SWP_NOREDRAW | SWP_NOMOVE | SWP_NOOWNERZORDER | SWP_NOZORDER);
    m_resultsListInitialized = ResultsType::Unknown;
}

void CFindReplaceDlg::OnClose()
{
    m_bStop = true;
    if (m_searchThread.joinable())
        m_searchThread.join();
    m_threadsRunning = false;
    m_batches.clear();
}

void CFindReplaceDlg::CheckSearchOptions()
{
    HWND hSearchFolder    = GetDlgItem(*this, IDC_SEARCHFOLDER);
    bool haveSearchFolder = GetDlgItemTextLength(IDC_SEARCHFOLDER) > 0 || ComboBox_GetCurSel(hSearchFolder) != CB_ERR;
    // Don't offer to find files or in files if there are no folder and files specified.
    EnableWindow(GetDlgItem(*this, IDC_FINDALLINDIR), haveSearchFolder);
}

void CFindReplaceDlg::SetSearchFolder(const std::wstring& folder)
{
    SetDlgItemText(*this, IDC_SEARCHFOLDER, folder.c_str());
    CheckSearchOptions();
}

LRESULT CALLBACK CFindReplaceDlg::ListViewSubClassProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR uIdSubclass, DWORD_PTR /*dwRefData*/)
{
    // CFindReplaceDlg* pThis = reinterpret_cast<CFindReplaceDlg*>(dwRefData);
    switch (uMsg)
    {
        case WM_NCDESTROY:
            RemoveWindowSubclass(hWnd, ListViewSubClassProc, uIdSubclass);
            break;
        default:
            break;
    }
    auto result = DefSubclassProc(hWnd, uMsg, wParam, lParam);
    return result;
}

LRESULT CALLBACK CFindReplaceDlg::EditSubClassProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR uIdSubclass, DWORD_PTR dwRefData)
{
    CFindReplaceDlg* pThis = reinterpret_cast<CFindReplaceDlg*>(dwRefData);
    switch (uMsg)
    {
        case WM_NCDESTROY:
        {
            KillTimer(hWnd, TIMER_SUGGESTION);
            RemoveWindowSubclass(hWnd, EditSubClassProc, uIdSubclass);
            break;
        }
        default:
            break;
    }
    auto result = DefSubclassProc(hWnd, uMsg, wParam, lParam);
    switch (uMsg)
    {
        case WM_CHAR:
            if (wParam != VK_DELETE && wParam != VK_BACK)
                SetTimer(hWnd, TIMER_SUGGESTION, 100, nullptr);
            break;
        case WM_TIMER:
            if (wParam == TIMER_SUGGESTION)
            {
                KillTimer(hWnd, TIMER_SUGGESTION);
                std::wstring currentName      = pThis->GetDlgItemText(IDC_SEARCHFILES).get();
                std::wstring searchFolder     = pThis->GetDlgItemText(IDC_SEARCHFOLDER).get();
                bool         searchSubFolders = IsDlgButtonChecked(*pThis, IDC_SEARCHSUBFOLDERS) == BST_CHECKED;
                auto         suggestion       = pThis->OfferFileSuggestion(searchFolder, searchSubFolders, currentName);
                if (!suggestion.empty())
                {
                    Edit_SetText(hWnd, suggestion.c_str());
                    Edit_SetSel(hWnd, currentName.size(), -1);
                }
            }
            break;
        default:
            break;
    }
    return result;
}

void CFindReplaceDlg::LoadSearchStrings()
{
    std::vector<std::wstring> searchStrings;
    m_maxSearchStrings = LoadData(searchStrings, DEFAULT_MAX_SEARCH_STRINGS,
                                  L"searchreplace", L"maxsearch", L"search%d");
    LoadCombo(IDC_SEARCHCOMBO, searchStrings);
}

void CFindReplaceDlg::SaveSearchStrings() const
{
    std::vector<std::wstring> searchStrings;
    SaveCombo(IDC_SEARCHCOMBO, searchStrings);
    SaveData(searchStrings, L"searchreplace", L"maxsearch", L"search%d");
}

void CFindReplaceDlg::UpdateSearchStrings(const std::wstring& item)
{
    UpdateCombo(IDC_SEARCHCOMBO, item, m_maxSearchStrings);
}

void CFindReplaceDlg::LoadReplaceStrings()
{
    std::vector<std::wstring> replaceStrings;
    m_maxReplaceStrings = LoadData(replaceStrings, DEFAULT_MAX_REPLACE_STRINGS,
                                   L"searchreplace", L"maxreplace", L"replace%d");
    LoadCombo(IDC_REPLACECOMBO, replaceStrings);
}

void CFindReplaceDlg::SaveReplaceStrings() const
{
    std::vector<std::wstring> replaceStrings;
    SaveCombo(IDC_REPLACECOMBO, replaceStrings);
    SaveData(replaceStrings, L"searchreplace", L"maxreplace", L"replace%d");
}

void CFindReplaceDlg::UpdateReplaceStrings(const std::wstring& item)
{
    UpdateCombo(IDC_REPLACECOMBO, item, m_maxReplaceStrings);
}

void CFindReplaceDlg::LoadSearchFolderStrings()
{
    std::vector<std::wstring> searchFolderStrings;
    m_maxSearchFolderStrings = LoadData(searchFolderStrings, DEFAULT_MAX_SEARCHFOLDER_STRINGS,
                                        L"searchreplace", L"maxsearchfolders", L"searchfolder%d");
    LoadCombo(IDC_SEARCHFOLDER, searchFolderStrings);
}

void CFindReplaceDlg::SaveSearchFolderStrings() const
{
    std::vector<std::wstring> searchFolderStrings;
    SaveCombo(IDC_SEARCHFOLDER, searchFolderStrings);
    SaveData(searchFolderStrings, L"searchreplace", L"maxsearchfolders", L"searchfolder%d");
}

void CFindReplaceDlg::UpdateSearchFolderStrings(const std::wstring& item)
{
    UpdateCombo(IDC_SEARCHFOLDER, item, m_maxSearchFolderStrings);
}

void CFindReplaceDlg::LoadSearchFileStrings()
{
    std::vector<std::wstring> searchFileStrings;
    m_maxSearchFileStrings = LoadData(searchFileStrings, DEFAULT_MAX_SEARCHFILE_STRINGS,
                                      L"searchreplace", L"maxsearchfiles", L"searchfile%d");
    LoadCombo(IDC_SEARCHFILES, searchFileStrings);
}

void CFindReplaceDlg::SaveSearchFileStrings() const
{
    std::vector<std::wstring> searchFileStrings;
    SaveCombo(IDC_SEARCHFILES, searchFileStrings);
    SaveData(searchFileStrings, L"searchreplace", L"maxsearchfiles", L"searchfile%d");
}

void CFindReplaceDlg::UpdateSearchFilesStrings(const std::wstring& item)
{
    UpdateCombo(IDC_SEARCHFILES, item, m_maxSearchFileStrings);
}

void CFindReplaceDlg::NotifyOnDocumentClose(DocID id)
{
    if (!m_open)
        return;

    // Search Results can have negative document id's.
    // If the closing document should ever be negative too we would match them.
    // That might be bad so check to avoid that.
    if (!id.IsValid())
    {
        assert(false);
        return;
    }

    auto        hFindResults = GetDlgItem(*this, IDC_FINDRESULTS);

    // Results are created by searching documents currently loaded into tabs
    // or searching documents on disk.
    // The former result types initially obtain their path via their associated document.
    // The later result types initially obtain their path via a path variable.

    // Closing a document means it's document object is about to be deleted,
    // so we must make sure any results referring to that document stop doing so.
    // We do this by migrating those results to refer to a path via a path variable
    // instead of any document.
    // If we don't do this, at best the results will refer to a detached document and
    // display blankly and be unusable; and at worst the app may crash or be hard to comprehend.
    // But by "fixing up" the results, the document can be re-opened again from the results
    // list after it's closed.
    // For "new" documents that closing that has never been saved,
    // we must/ delete the results for it, because we can't ever re-open a document
    // via it's result if it never persisted and is now gone.

    const auto& doc          = GetDocumentFromID(id);
    if (doc.m_path.empty())
    {
        // This is a "new" document that has never been saved, delete it's results
        // as it's closing.
        auto newEnd       = std::ranges::remove_if(m_searchResults, [&](const CSearchResult& item) {
                          return (item.docID == id);
                      }).begin();
        auto deletedCount = m_searchResults.end() - newEnd;
        m_searchResults.erase(newEnd, m_searchResults.end());
        if (deletedCount > 0)
            ListView_SetItemCountEx(hFindResults, static_cast<int>(m_searchResults.size()), 0);
    }
    else
    {
        // This is a persisted document that is closing. Fix up the results.
        // to they are remain usable and the original document they result to can be
        // re-opened. This logic looks little strange, but is simple really.
        // 1. Find the first result relating to the document closing.
        // 2. On the first result, fix up a path for it which will be relevant
        //    to all the other related results.
        // 3. For all results of the closing document id, set the id to -1
        // 4. We know we have found all results relating to the closing document id,
        //    after we've found one and then failed to match another.
        //    All document id's relating to the same document are contiguous.
        bool   found         = false;
        int    firstToRedraw = -1;
        int    redrawCount   = 0;
        size_t newPathIndex  = static_cast<size_t>(-1);
        for (int itemIndex = 0; itemIndex < static_cast<int>(m_searchResults.size()); ++itemIndex)
        {
            auto& item = m_searchResults[itemIndex];
            if (item.docID == id)
            {
                if (!found) // Found first.
                {
                    firstToRedraw = itemIndex;
                    if (item.hasPath())
                        m_foundPaths[item.pathIndex] = doc.m_path; // Fixes all.
                    else
                    {
                        m_foundPaths.push_back(doc.m_path);
                        newPathIndex = m_foundPaths.size() - 1; // Set so we go on to fix all others.
                    }
                    found = true;
                }
                item.docID = DocID();
                if (newPathIndex != static_cast<size_t>(-1))
                    item.pathIndex = newPathIndex;
                ++redrawCount;
            }
            else if (found) // Didn't find a match, but did earlier. We are done.
                break;
        }
        if (redrawCount > 0)
            ListView_RedrawItems(hFindResults, firstToRedraw, firstToRedraw + redrawCount - 1);
    }
}

void CFindReplaceDlg::NotifyOnDocumentSave(DocID id, bool /*saveAs*/)
{
    if (!m_open)
        return;
    // When the user saves the document the path can change either by getting
    // a path or changing it. Force the search results to update to reflect that.
    int  firstItemIndex = -1;
    int  itemCount      = 0;
    bool found          = false;
    for (int itemIndex = 0; itemIndex < static_cast<int>(m_searchResults.size()); ++itemIndex)
    {
        auto& item = m_searchResults[itemIndex];
        if (item.docID == id)
        {
            if (!found)
            {
                firstItemIndex = itemIndex;
                found          = true;
            }
            ++itemCount;
        }
        else if (found)
            break;
    }
    if (itemCount > 0)
    {
        auto hFindResults = GetDlgItem(*this, IDC_FINDRESULTS);
        ListView_RedrawItems(hFindResults, firstItemIndex, firstItemIndex + itemCount - 1);
    }
}

void CFindReplaceDlg::SelectItem(int item)
{
    HWND hFindResults = GetDlgItem(*this, IDC_FINDRESULTS);
    ListView_SetItemState(hFindResults, item,
                          LVIS_FOCUSED | LVIS_SELECTED, LVIS_FOCUSED | LVIS_SELECTED);
}

void CFindReplaceDlg::OnListItemChanged(LPNMLISTVIEW pListView)
{
    int  itemIndex    = pListView->iItem;
    HWND hFindResults = GetDlgItem(*this, IDC_FINDRESULTS);
    if (itemIndex == -1)
        return;
    int count = ListView_GetItemCount(hFindResults);
    if ((pListView->uNewState & LVIS_SELECTED) != 0)
    {
        if (count > 0 && itemIndex == count - 1)
            m_trackingOn = true;
        DoListItemAction(itemIndex);
    }
}

void CFindReplaceDlg::OnSearchResultsReady()
{
    // If the user was at the end of the list before the items arrived,
    // ensure they remain at the end of the list after the new items have been added.
    HWND hFindResults = GetDlgItem(*this, IDC_FINDRESULTS);
    bool hadSome      = (m_searchResults.size() > 0);

    std::deque<SearchBatch> batches;
    {
        std::lock_guard lock(m_waitingDataMutex);
        batches.swap(m_batches);
    }
    if (batches.empty())
        return;
    const bool finished = batches.back().finished;
    if (finished)
    {
        m_searchThread.join();
        m_threadsRunning = false;
    }
    for (auto& batch : batches)
    {
        for (auto& item : batch.results)
            item.pathIndex += m_foundPaths.size();
        moveAppend(m_searchResults, batch.results);
        moveAppend(m_foundPaths, batch.paths);
    }

    ListView_SetItemCountEx(hFindResults, m_searchResults.size(), 0);
    if (m_trackingOn)
    {
        int count = static_cast<int>(m_searchResults.size());
        if (count > 0)
        {
            SelectItem(count - 1);
            ListView_EnsureVisible(hFindResults, count - 1, FALSE);
        }
    }
    UpdateMatchCount(finished);
    if (finished)
    {
        EnableControls(true);
        if (!m_searchError.empty())
            SetDlgItemText(*this, IDC_SEARCHINFO, m_searchError.c_str());
    }
    // The first time data arrives focus on the first item.
    // If no results were found make it easy for the user change the search criteria,
    // but don't drag the focus away though from anywhere important to do so.
    if (!hadSome && m_searchResults.size() > 0)
        FocusOnFirstListItem(true);
    if (finished)
    {
        if (m_searchResults.size() == 0)
        {
            auto focusWnd = GetFocus();
            if (focusWnd == hFindResults)
            {
                if (m_searchType == IDC_FINDFILES)
                    FocusOn(IDC_SEARCHFILES);
                else
                    FocusOn(IDC_SEARCHCOMBO);
            }
        }
    }
}
