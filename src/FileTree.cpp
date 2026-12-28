// Part of RevPad, derived from BowPad.
//
// Copyright (C) 2014-2025 - Stefan Kueng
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
#include "Review/Scanner.h"
#include "FileTree.h"
#include "MainWindow.h"
#include "ChangedFileNavigation.h"
#include "RevPadUI.h"
#include "DarkModeHelper.h"
#include "DirFileEnum.h"
#include "GDIHelpers.h"
#include "OnOutOfScope.h"
#include "PathUtils.h"
#include "resource.h"
#include "ResString.h"
#include "SysImageList.h"
#include "Theme.h"

#include <algorithm>
#include <format>
#include <Uxtheme.h>
#include <vector>
#include <VersionHelpers.h>

#pragma comment(lib, "Uxtheme.lib")

constexpr int         SCRATCH_QCM_FIRST    = 1;
constexpr int         SCRATCH_QCM_LAST     = 0x6FFF;

static IContextMenu2* g_pcm2               = nullptr;
static IContextMenu3* g_pcm3               = nullptr;

constexpr wchar_t     thisOsPathSeparator  = L'\\';
constexpr wchar_t     otherOsPathSeparator = L'/';

static size_t MaxTreeChildren()
{
    constexpr auto defaultLimit = 2000;
    const auto limit = CIniSettings::Instance().GetInt64(L"View", L"maxTreeChildren", defaultLimit);
    return limit > 0 ? static_cast<size_t>(limit) : defaultLimit;
}

// WM_SETREDRAW(TRUE) would also unhide an intentionally hidden workspace.
class SuspendTreeRedraw
{
public:
    explicit SuspendTreeRedraw(HWND window)
        : m_window(IsWindowVisible(window) ? window : nullptr)
    {
        if (m_window)
            SendMessage(m_window, WM_SETREDRAW, FALSE, 0);
    }
    ~SuspendTreeRedraw()
    {
        if (m_window)
            SendMessage(m_window, WM_SETREDRAW, TRUE, 0);
    }
private:
    HWND m_window;
};

inline bool           IsFolderSeparator(wchar_t c)
{
    return (c == thisOsPathSeparator || c == otherOsPathSeparator);
}

static HRESULT GetUIObjectOfFile(HWND hwnd, LPCWSTR pszPath, REFIID riid, void** ppv)
{
    *ppv              = nullptr;
    HRESULT      hr   = E_FAIL;
    LPITEMIDLIST pidl = nullptr;
    SFGAOF       sfgao{};
    if (SUCCEEDED(hr = SHParseDisplayName(pszPath, nullptr, &pidl, 0, &sfgao)))
    {
        IShellFolder* psf = nullptr;
        LPCITEMIDLIST pidlChild;
        if (SUCCEEDED(hr = SHBindToParent(pidl, IID_IShellFolder,
                                          reinterpret_cast<void**>(&psf), &pidlChild)))
        {
            hr = psf->GetUIObjectOf(hwnd, 1, &pidlChild, riid, nullptr, ppv);
            psf->Release();
        }
        CoTaskMemFree(pidl);
    }
    return hr;
}

static FileTreeItem* GetFileTreeItem(HWND hWnd, HTREEITEM hItem)
{
    TVITEM item = {};
    item.mask   = TVIF_PARAM;
    item.hItem  = hItem;
    if (TreeView_GetItem(hWnd, &item) != FALSE)
        return reinterpret_cast<FileTreeItem*>(item.lParam);
    return nullptr;
}

CFileTree::CFileTree(HINSTANCE hInst, void* obj)
    : CWindow(hInst)
    , ICommand(obj)
    , m_nBlockRefresh(0)
    , m_bRootBusy(false)
    , m_activeItem(nullptr)
    , m_bBlockExpansion(false)
    , m_hFont(nullptr)
{
}

CFileTree::~CFileTree()
{
    if (m_hFont)
        DeleteFont(m_hFont);
    Clear();
}

void CFileTree::Clear()
{
    m_activeItem = nullptr;
    m_pathWatcher.ClearPaths();
    CancelListings();
    SuspendTreeRedraw redraw(*this);
    TreeView_DeleteAllItems(*this);
    m_data.clear();
}

void CFileTree::SetPath(const std::wstring& path, bool forceRefresh, bool openedFolder)
{
    // Document tracking may refresh the current root, but only opening a folder switches it.
    if (!openedFolder && m_explicitWorkspace && CPathUtils::PathCompare(path, m_path) != 0)
        return;
    if (openedFolder) m_explicitWorkspace = !path.empty();
    if (openedFolder || m_path != path)
    {
        ++m_workspaceGeneration;
        m_chooseView = !path.empty();
        m_imagePath.clear();
        m_changesOnly = false;
        PostMessage(GetParent(*this), WM_GITSTATUSCHANGED, 0, 0);
        InvalidateUICommand(cmdWorkspaceChangesOnly, UI_INVALIDATIONS_PROPERTY, &UI_PKEY_BooleanValue);
    }
    if (m_path != path)
        Clear();
    if (forceRefresh || m_path != path)
    {
        m_bBlockExpansion = false;
        m_path = path;
        Refresh(TVI_ROOT);
    }
}

bool CFileTree::Init(HINSTANCE /*hInst*/, HWND hParent)
{
    INITCOMMONCONTROLSEX icce = {};
    icce.dwSize               = sizeof(icce);
    icce.dwICC                = ICC_TREEVIEW_CLASSES;
    InitCommonControlsEx(&icce);
    CreateEx(0, WS_VISIBLE | WS_CHILD | WS_TABSTOP | TVS_HASBUTTONS | TVS_HASLINES | TVS_LINESATROOT | TVS_DISABLEDRAGDROP | TVS_SHOWSELALWAYS | TVS_TRACKSELECT | TVS_INFOTIP, hParent, nullptr, WC_TREEVIEW);
    if (!*this)
        return false;
    TreeView_SetExtendedStyle(*this, TVS_EX_AUTOHSCROLL | TVS_EX_DOUBLEBUFFER, TVS_EX_AUTOHSCROLL | TVS_EX_DOUBLEBUFFER);
    TreeView_SetImageList(*this, CSysImageList::GetInstance(), TVSIL_NORMAL);

    NONCLIENTMETRICS ncm{};
    ncm.cbSize = sizeof(NONCLIENTMETRICS);
    SystemParametersInfo(SPI_GETNONCLIENTMETRICS, sizeof(NONCLIENTMETRICS), &ncm, 0U);
    m_hFont = CreateFontIndirect(&ncm.lfStatusFont);

    OnThemeChanged(CTheme::Instance().IsDarkTheme());

    SetTimer(*this, 100, 2000, nullptr);

    return true;
}

LRESULT CALLBACK CFileTree::WinMsgHandler(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    const bool menuMessage = uMsg == WM_INITMENUPOPUP || uMsg == WM_DRAWITEM ||
                             uMsg == WM_MEASUREITEM || uMsg == WM_MENUCHAR;
    if (menuMessage && g_pcm3)
    {
        LRESULT lRes = 0;
        if (g_pcm3->HandleMenuMsg2(uMsg, wParam, lParam, &lRes) == S_OK)
        {
            return lRes;
        }
    }
    else if (menuMessage && g_pcm2)
    {
        if (g_pcm2->HandleMenuMsg(uMsg, wParam, lParam) == S_OK)
        {
            return 0;
        }
    }

    switch (uMsg)
    {
        case WM_PAINT:
            if (m_path.empty())
            {
                PAINTSTRUCT ps;
                HDC         hdc = BeginPaint(hwnd, &ps);
                RECT        rc{};
                GetClientRect(*this, &rc);

                GDIHelpers::FillSolidRect(hdc, &rc, CTheme::Instance().GetThemeColor(GetSysColor(COLOR_WINDOW)));
                ::SetTextColor(hdc, CTheme::Instance().GetThemeColor(GetSysColor(COLOR_WINDOWTEXT)));

                ResString text(hResource, IDS_FILETREE_EMPTY);
                auto      oldFont  = SelectObject(hdc, m_hFont);
                RECT      textRect = rc;
                DrawText(hdc, text, -1, &textRect, DT_CALCRECT | DT_CENTER | DT_NOPREFIX | DT_EXPANDTABS | DT_NOCLIP);
                auto height       = textRect.bottom - textRect.top;
                RECT drawTextRect = rc;
                drawTextRect.top  = rc.top + (rc.bottom - rc.top) / 2 - height / 2;
                DrawText(hdc, text, -1, &drawTextRect, DT_CENTER | DT_NOPREFIX | DT_EXPANDTABS | DT_NOCLIP);
                SelectObject(hdc, oldFont);
                EndPaint(hwnd, &ps);
            }
            break;
        case WM_SHOWWINDOW:
            if (wParam)
                Refresh(TVI_ROOT, true);
            break;
        case WM_CONTEXTMENU:
        {
            if (g_pcm2 || g_pcm3) return 0;
            HTREEITEM hSelItem = TreeView_GetSelection(*this);
            POINT     pt{};
            POINTSTOPOINT(pt, lParam);

            if (pt.x == -1 && pt.y == -1)
            {
                hSelItem = TreeView_GetSelection(*this);
                RECT rc{};
                TreeView_GetItemRect(*this, hSelItem, &rc, TRUE);
                pt.x = rc.left;
                pt.y = rc.top;
                ClientToScreen(*this, &pt);
            }
            else
            {
                ScreenToClient(*this, &pt);

                TV_HITTESTINFO tvHti{};
                tvHti.pt        = pt;
                HTREEITEM hItem = TreeView_HitTest(*this, &tvHti);
                if ((tvHti.flags & TVHT_ONITEM) != 0)
                {
                    hSelItem = hItem;
                }
                ClientToScreen(*this, &pt);
            }
            if (hSelItem == nullptr)
                break;
            const FileTreeItem* pTreeItem = GetFileTreeItem(*this, hSelItem);
            if (!pTreeItem)
            {
                APPVERIFY(false);
                break; // switch.
            }

            const auto path = pTreeItem->path; // Shell calls may pump messages and refresh the tree.
            IContextMenuPtr pcm      = nullptr;
            HTREEITEM       hRefresh = nullptr;
            if (SUCCEEDED(GetUIObjectOfFile(hwnd, path.c_str(),
                                            IID_IContextMenu, reinterpret_cast<void**>(&pcm))))
            {
                HMENU hmenu = CreatePopupMenu();
                if (hmenu)
                {
                    OnOutOfScope(
                        DestroyMenu(hmenu););
                    if (SUCCEEDED(pcm->QueryContextMenu(hmenu, 0,
                                                        SCRATCH_QCM_FIRST, SCRATCH_QCM_LAST,
                                                        CMF_NORMAL)))
                    {
                        pcm->QueryInterface(IID_IContextMenu2, reinterpret_cast<void**>(&g_pcm2));
                        pcm->QueryInterface(IID_IContextMenu3, reinterpret_cast<void**>(&g_pcm3));
                        int iCmd = TrackPopupMenuEx(hmenu, TPM_RETURNCMD,
                                                    pt.x, pt.y, hwnd, nullptr);
                        if (g_pcm2)
                        {
                            g_pcm2->Release();
                            g_pcm2 = nullptr;
                        }
                        if (g_pcm3)
                        {
                            g_pcm3->Release();
                            g_pcm3 = nullptr;
                        }
                        if (iCmd > 0)
                        {
                            CMINVOKECOMMANDINFOEX info = {0};
                            info.cbSize                = sizeof(info);
                            info.fMask                 = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE;
                            if (GetKeyState(VK_CONTROL) < 0)
                            {
                                info.fMask |= CMIC_MASK_CONTROL_DOWN;
                            }
                            if (GetKeyState(VK_SHIFT) < 0)
                            {
                                info.fMask |= CMIC_MASK_SHIFT_DOWN;
                            }
                            info.hwnd     = hwnd;
                            info.lpVerb   = MAKEINTRESOURCEA(iCmd - SCRATCH_QCM_FIRST);
                            info.lpVerbW  = MAKEINTRESOURCEW(iCmd - SCRATCH_QCM_FIRST);
                            info.nShow    = SW_SHOWNORMAL;
                            info.ptInvoke = pt;
                            pcm->InvokeCommand(reinterpret_cast<LPCMINVOKECOMMANDINFO>(&info));
                            hRefresh = GetItemForPath(CPathUtils::GetParentDirectory(path));
                            if (hRefresh == nullptr)
                                hRefresh = TVI_ROOT;
                        }
                    }
                }
                pcm.Release();
                if (hRefresh)
                    Refresh(hRefresh);
            }
        }
        break;
        case WM_THREADRESULTREADY:
            FinishListings();
            return 0;
        case WM_TIMER:
            FinishListings();
            HandleChangeNotifications();
            break;
        default:
            break;
    }
    if (prevWndProc)
        return prevWndProc(hwnd, uMsg, wParam, lParam);
    return DefWindowProc(hwnd, uMsg, wParam, lParam);
}

HTREEITEM CFileTree::RecurseTree(HTREEITEM hItem, ItemHandler handler)
{
    HTREEITEM hFound = hItem;
    while (hFound)
    {
        if (hFound == TVI_ROOT)
            hFound = TreeView_GetNextItem(*this, TVI_ROOT, TVGN_ROOT);
        HTREEITEM hNext = TreeView_GetNextItem(*this, hFound, TVGN_NEXT);
        if (hFound && handler(hFound))
            return hFound;
        HTREEITEM hChild = TreeView_GetChild(*this, hFound);
        if (hChild)
        {
            hChild = RecurseTree(hChild, handler);
            if (hChild)
                return hChild;
        }
        hFound = hNext;
    }
    return nullptr;
}

void CFileTree::ExpandItem(HTREEITEM hItem, bool expand)
{
    if (expand)
        Refresh(hItem, false, true);
    else if (auto* fi = GetFileTreeItem(*this, hItem))
        m_pathWatcher.RemovePath(fi->path);
}

static void SortItems(std::vector<std::unique_ptr<FileTreeItem>>& items)
{
    auto ordered = [](const auto& lhs, const auto& rhs) {
        if (lhs->isDot)
            return false;
        if (rhs->isDot)
            return true;

        if (lhs->isDir != rhs->isDir)
            return !lhs->isDir;

        auto res = CompareStringEx(nullptr, LINGUISTIC_IGNORECASE | SORT_DIGITSASNUMBERS | SORT_STRINGSORT,
                                   lhs->path.c_str(), static_cast<int>(lhs->path.length()),
                                   rhs->path.c_str(), static_cast<int>(rhs->path.length()),
                                   nullptr, nullptr, 0);
        return res == CSTR_GREATER_THAN;
    };
    std::sort(items.begin(), items.end(), ordered);
}

static void ListDirectory(FileTreeData& data, std::stop_token stop)
{
    const auto& refreshPath = data.refreshPath;
    const auto refreshRoot = data.refreshRoot;
    if (refreshRoot == TVI_ROOT)
    {
        // add an entry ".." which is used to go to the
        // parent folder.
        if (!PathIsRootW(refreshPath.c_str()))
        {
            auto parentDir = CPathUtils::GetParentDirectory(refreshPath);
            auto fi        = std::make_unique<FileTreeItem>();
            fi->path       = std::move(parentDir);
            fi->isDir      = true;
            fi->isDot      = true;

            data.data.push_back(std::move(fi));
        }
    }
    CDirFileEnum enumerator(refreshPath);
    enumerator.SetAttributesToIgnore(FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_DEVICE | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_VIRTUAL);
    bool         bIsDir = false;
    std::wstring path;
    while (!stop.stop_requested() && enumerator.NextFile(path, &bIsDir, false))
    {
        auto fi   = std::make_unique<FileTreeItem>();
        fi->path  = std::move(path);
        fi->isDir = bIsDir;

        data.data.push_back(std::move(fi));
    }
    if (!stop.stop_requested())
        SortItems(data.data);
}

void CFileTree::Refresh(HTREEITEM refreshRoot, bool force /*= false*/, bool expanding /*= false*/)
{
    InvalidateUICommand(cmdFileTree, UI_INVALIDATIONS_PROPERTY, &UI_PKEY_Enabled);
    InvalidateUICommand(cmdFileTree, UI_INVALIDATIONS_PROPERTY, &UI_PKEY_BooleanValue);

    if (m_path.empty() || (!force && !IsWindowVisible(*this)))
        return;
    if (m_nBlockRefresh)
        return;

    if (m_bRootBusy)
        return;

    auto* item = refreshRoot == TVI_ROOT ? nullptr : GetFileTreeItem(*this, refreshRoot);
    if (refreshRoot != TVI_ROOT && (!item || !item->isDir || item->busy))
        return;
    const auto refreshPath = item ? item->path : m_path;
    if (refreshPath.empty() || !PathFileExists(refreshPath.c_str()))
        return;

    if (item)
        item->busy = true;
    else
    {
        m_bRootBusy = true;
        m_pathWatcher.ClearPaths();
    }
    m_pathWatcher.AddPath(refreshPath);
    TreeView_SetItemState(*this, refreshRoot, TVIS_CUT, TVIS_CUT);
    {
        SuspendTreeRedraw redraw(*this);
        if (!expanding)
            SetActiveItem(nullptr);
        if (!item)
            TreeView_DeleteAllItems(*this);
        else
            while (auto child = TreeView_GetChild(*this, refreshRoot))
            {
                if (!TreeView_DeleteItem(*this, child))
                {
                    item->busy = false;
                    TreeView_SetItemState(*this, refreshRoot, 0, TVIS_CUT);
                    return;
                }
            }
        DiscardListings(refreshRoot, refreshPath);
    }

    if (m_changesOnly && refreshRoot == TVI_ROOT && gitMarks)
    {
        auto data = std::make_unique<FileTreeData>();
        data->refreshPath = m_path;
        data->refreshRoot = TVI_ROOT;
        const auto files = ChangedFilePaths();
        for (auto it = files.rbegin(); it != files.rend(); ++it)
        {
            const auto& path = *it;
            auto file = std::make_unique<FileTreeItem>();
            file->path = path;
            auto start = m_path.size();
            if (start < path.size() && IsFolderSeparator(path[start])) ++start;
            file->displayPath = path.substr(start);
            data->data.push_back(std::move(file));
        }
        ApplyListing(std::move(data), expanding);
        return;
    }

    auto& listing = m_listings.emplace_back();
    listing.expanding = expanding;
    listing.result = std::make_unique<FileTreeData>();
    listing.result->refreshRoot = refreshRoot;
    listing.result->refreshPath = refreshPath;
    try
    {
        listing.worker = std::jthread([&listing, window = static_cast<HWND>(*this)](std::stop_token stop) {
            try
            {
                ListDirectory(*listing.result, stop);
            }
            catch (const std::exception&)
            {
                listing.result->data.clear();
            }
            listing.ready = true;
            PostMessage(window, WM_THREADRESULTREADY, 0, 0);
        });
    }
    catch (const std::system_error&)
    {
        listing.ready = true;
        FinishListings();
    }
}

void CFileTree::DiscardListings(HTREEITEM root, const std::wstring& path)
{
    auto discarded = [&](const FileTreeData& data) {
        return root == TVI_ROOT || data.refreshRoot == root || PathIsChild(path, data.refreshPath);
    };
    for (auto& listing : m_listings)
        if (discarded(*listing.result))
            listing.worker.request_stop();
    std::erase_if(m_data, [&](const auto& entry) { return discarded(*entry.second); });
}

void CFileTree::FinishListings()
{
    // A window message is only a wakeup. A closed tree never leaves heap pointers in the queue.
    for (;;)
    {
        auto done = std::find_if(m_listings.begin(), m_listings.end(), [](const Listing& job) {
            return job.ready.load();
        });
        if (done == m_listings.end())
            return;
        const bool cancelled = done->worker.get_stop_token().stop_requested();
        const bool expanding = done->expanding;
        auto data = std::move(done->result);
        m_listings.erase(done);
        if (!cancelled)
            ApplyListing(std::move(data), expanding);
    }
}

void CFileTree::ApplyListing(std::unique_ptr<FileTreeData> pData, bool expanding)
{
    auto* fi = pData->refreshRoot == TVI_ROOT ? nullptr : GetFileTreeItem(*this, pData->refreshRoot);
    if (pData->refreshRoot != TVI_ROOT && (!fi || CPathUtils::PathCompare(fi->path, pData->refreshPath) != 0))
        return;

    SuspendTreeRedraw redraw(*this);

    std::wstring activePath;
    if (HasActiveDocument())
    {
        const auto& doc = GetActiveDocument();
        if (!doc.m_path.empty() && (m_path.size() < doc.m_path.size()))
        {
            if (CPathUtils::PathCompare(m_path, doc.m_path.substr(0, m_path.size())) == 0)
            {
                activePath = doc.m_path;
            }
        }
    }
    bool activepathmarked = false;
    if (pData->data.size() < MaxTreeChildren())
    {
        for (const auto& item : pData->data)
        {
            activepathmarked = InsertItem(item.get(), pData->refreshRoot, TVI_FIRST, activePath) || activepathmarked;
        }
    }
    else
    {
        ResString text(hResource, IDS_FILETREE_TOO_MANY_FILES);
        auto      dataSize  = pData->data.size();
        auto      dummyPath = std::vformat(text.c_str(), std::make_wformat_args(dataSize));
        auto      pFi       = std::make_unique<FileTreeItem>();
        pFi->path           = dummyPath;
        pFi->maxDummy       = true;
        pData->data.push_back(std::move(pFi));
        activepathmarked = InsertItem(pData->data.back().get(), pData->refreshRoot, TVI_FIRST, L"");
    }

    TreeView_Expand(*this, pData->refreshRoot, TVE_EXPAND);
    TreeView_SetItemState(*this, pData->refreshRoot, 0, TVIS_CUT);

    if (fi)
        fi->busy = false;
    else
        m_bRootBusy = false;

    const auto root = pData->refreshRoot;
    m_data[root] = std::move(pData);
    PostMessage(GetParent(*this), WM_GITSTATUSCHANGED, 0, 0);

    if (!m_changesOnly && !activePath.empty() && !activepathmarked && !m_path.empty())
    {
        // the current path does not appear to be visible, so
        // refresh all sub-paths down to the active path
        std::wstring expandPath = CPathUtils::GetParentDirectory(activePath);
        HTREEITEM    hItem      = GetItemForPath(expandPath);
        if (hItem == nullptr)
        {
            while ((hItem == nullptr) && !expandPath.empty() && (expandPath.size() > m_path.size()))
            {
                expandPath = CPathUtils::GetParentDirectory(expandPath);
                hItem      = GetItemForPath(expandPath);
            }
            // Refresh only when descending to a different directory.
            // A hidden child or junction cannot appear on the next identical scan.
            if (hItem && hItem != root)
                Refresh(hItem);
        }
    }
    MarkActiveDocument(!expanding, false);
    if (m_refreshAfterListing && !m_bRootBusy)
    {
        m_refreshAfterListing = false;
        Refresh(TVI_ROOT);
    }
}

HTREEITEM CFileTree::GetHitItem() const
{
    DWORD mPos = GetMessagePos();
    POINT pt{};
    pt.x = GET_X_LPARAM(mPos);
    pt.y = GET_Y_LPARAM(mPos);
    ScreenToClient(*this, &pt);
    TV_HITTESTINFO tvHti{};
    tvHti.pt        = pt;
    HTREEITEM hItem = TreeView_HitTest(*this, &tvHti);
    if ((tvHti.flags & TVHT_ONITEM) == 0)
        return nullptr;
    return hItem;
}

std::wstring CFileTree::GetPathForHitItem(bool* isDir, bool* isDot) const
{
    if (isDir)
        (*isDir) = false;
    if (isDot)
        (*isDot) = false;
    HTREEITEM hItem = GetHitItem();
    if (hItem)
    {
        const FileTreeItem* pTreeItem = GetFileTreeItem(*this, hItem);
        if (pTreeItem)
        {
            if (isDir)
                (*isDir) = pTreeItem->isDir;
            if (isDot)
                (*isDot) = pTreeItem->isDot;
            if (pTreeItem->maxDummy)
                return {};
            return pTreeItem->path;
        }
    }
    return {};
}

std::wstring CFileTree::GetPathForSelItem(bool* isDir, bool* isDot) const
{
    if (isDir)
        (*isDir) = false;
    if (isDot)
        (*isDot) = false;
    HTREEITEM hItem = TreeView_GetSelection(*this);
    if (hItem)
    {
        const FileTreeItem* pTreeItem = GetFileTreeItem(*this, hItem);
        if (pTreeItem)
        {
            if (isDir)
                (*isDir) = pTreeItem->isDir;
            if (isDot)
                (*isDot) = pTreeItem->isDot;
            if (pTreeItem->maxDummy)
                return {};
            return pTreeItem->path;
        }
    }
    return std::wstring();
}

std::wstring CFileTree::GetPathForItem(HTREEITEM hItem) const
{
    const FileTreeItem* pTreeItem = GetFileTreeItem(*this, hItem);
    if (pTreeItem)
    {
        if (pTreeItem->maxDummy)
            return {};
        return pTreeItem->path;
    }
    return {};
}

std::wstring CFileTree::GetDirPathForHitItem() const
{
    HTREEITEM hItem = GetHitItem();
    if (hItem)
    {
        const FileTreeItem* pTreeItem = GetFileTreeItem(*this, hItem);
        if (pTreeItem)
        {
            if (pTreeItem->isDir)
                return pTreeItem->path;
            if (pTreeItem->maxDummy)
                return {};
            return pTreeItem->path.substr(0, pTreeItem->path.find_last_of('\\'));
        }
    }
    return GetPath();
}

void CFileTree::OnThemeChanged(bool bDark)
{
    if (!IsWindows8OrGreater())
    {
        // At least on Windows 7:
        // In dark mode the "Explorer" style icons for 'expand folder' aren't clear.
        // The highlight mode for selected tree items that do not
        // have the focus are too bright and blocky too such that they take attention
        // away from the main editor window.
        // THe main window has owner draw code to undo this effect
        // but windows themes override that code so we turn them of here.
        if (bDark)
        {
            SetWindowTheme(*this, nullptr, nullptr);
            TreeView_SetBkColor(*this, CTheme::Instance().GetThemeColor(RGB(255, 255, 255), true));
            TreeView_SetTextColor(*this, CTheme::Instance().GetThemeColor(RGB(0, 0, 0), true));
        }
        else
        {
            SetWindowTheme(*this, L"Explorer", nullptr);
            TreeView_SetTextColor(*this, CLR_INVALID);
            TreeView_SetBkColor(*this, CLR_INVALID);
        }
    }
    else
    {
        if (bDark)
        {
            DarkModeHelper::Instance().AllowDarkModeForWindow(*this, TRUE);
            if FAILED (SetWindowTheme(*this, L"DarkMode_Explorer", nullptr))
                SetWindowTheme(*this, L"Explorer", nullptr);
        }
        else
            SetWindowTheme(*this, L"Explorer", nullptr);
        if (bDark)
        {
            TreeView_SetBkColor(*this, CTheme::Instance().GetThemeColor(RGB(255, 255, 255), true));
        }
        else
        {
            TreeView_SetBkColor(*this, CLR_INVALID);
        }
    }
}

bool CFileTree::Execute()
{
    return false;
}

UINT CFileTree::GetCmdId()
{
    return cmdFileTreeControl;
}

void CFileTree::TabNotify(TBHDR* ptbhdr)
{
    if ((ptbhdr->hdr.code == TCN_SELCHANGE))
    {
        if (m_nBlockRefresh)
            return;
        m_bBlockExpansion = false;
        MarkActiveDocument(true, true);
    }
}

void CFileTree::MarkActiveDocument(bool ensureVisible, bool followDocument)
{
    InvalidateUICommand(cmdFileTree, UI_INVALIDATIONS_PROPERTY, &UI_PKEY_Enabled);
    InvalidateUICommand(cmdFileTree, UI_INVALIDATIONS_PROPERTY, &UI_PKEY_BooleanValue);
    bool bRecurseDone = false;
    if (HasActiveDocument())
    {
        const auto& doc = GetActiveDocument();
        if (!doc.m_path.empty())
        {
            if (followDocument && m_trackDocuments && !PathIsChild(m_path, doc.m_path))
            {
                SetPath(CPathUtils::GetParentDirectory(doc.m_path));
            }
        }
        if (!doc.m_path.empty() && (m_path.size() < doc.m_path.size()))
        {
            if (CPathUtils::PathCompare(m_path, doc.m_path.substr(0, m_path.size())) == 0)
            {
                // find the path
                RecurseTree(TreeView_GetChild(*this, TVI_ROOT), [&](HTREEITEM hItem) -> bool {
                    const FileTreeItem* pTreeItem = GetFileTreeItem(*this, hItem);
                    if (pTreeItem)
                    {
                        if (!pTreeItem->isDir)
                        {
                            if (CPathUtils::PathCompare(doc.m_path, pTreeItem->path) == 0)
                            {
                                if (ensureVisible)
                                    TreeView_EnsureVisible(*this, hItem);
                                TreeView_SetItemState(*this, hItem, TVIS_BOLD, TVIS_BOLD);
                                SetActiveItem(hItem);
                                m_bBlockExpansion = true;
                                return true;
                            }
                        }
                        else
                        {
                            if (!m_bBlockExpansion && PathIsChild(pTreeItem->path, doc.m_path))
                                TreeView_Expand(*this, hItem, TVE_EXPAND);
                        }
                    }
                    return false;
                });
                bRecurseDone = true;
            }
        }
    }
    if (!bRecurseDone)
    {
        SetActiveItem(nullptr);
    }
}

void CFileTree::SetActiveItem(HTREEITEM hItem)
{
    if (m_activeItem)
        TreeView_SetItemState(*this, m_activeItem, 0, TVIS_BOLD);
    if (hItem)
        TreeView_SetItemState(*this, hItem, TVIS_BOLD, TVIS_BOLD);
    m_activeItem = hItem;
}

bool CFileTree::PathIsChild(const std::wstring& parent, const std::wstring& child)
{
    if (parent.empty() || child.size() <= parent.size())
        return false;
    return (IsFolderSeparator(parent.back()) || IsFolderSeparator(child[parent.size()])) &&
           CPathUtils::PathCompare(parent, child.substr(0, parent.size())) == 0;
}

void CFileTree::HandleChangeNotifications()
{
    auto changedPaths = m_pathWatcher.GetChangedPaths();
    if (!changedPaths.refresh && changedPaths.paths.empty())
        return;
    PostMessage(GetParent(*this), WM_GITSTATUSCHANGED, 0, 0);
    if (m_changesOnly) return; // The Git status result supplies this view.
    if (m_bRootBusy)
    {
        m_refreshAfterListing = true;
        return;
    }
    if (changedPaths.refresh)
    {
        Refresh(TVI_ROOT);
    }
    else
    {
        bool refreshRoot = false;
        for (const auto& [action, path] : changedPaths.paths)
        {
            if (refreshRoot)
                break;
            switch (action)
            {
                case FILE_ACTION_ADDED:
                case FILE_ACTION_RENAMED_NEW_NAME:
                {
                    HTREEITEM hDir = nullptr;
                    if (CPathUtils::PathCompare(CPathUtils::GetParentDirectory(path), m_path) == 0)
                        hDir = TVI_ROOT;
                    else
                        hDir = GetItemForPath(CPathUtils::GetParentDirectory(path));
                    auto dirIt = m_data.find(hDir);
                    if (hDir && dirIt != m_data.end())
                    {
                        if (auto& data = dirIt->second->data; data.size() < MaxTreeChildren())
                        {
                            if (GetItemForPath(path))
                                break; // The initial listing already included this notification.
                            auto fi   = std::make_unique<FileTreeItem>();
                            fi->isDir = PathIsDirectory(path.c_str()) != 0;
                            fi->path  = path;
                            data.push_back(std::move(fi));
                            SortItems(data);
                            HTREEITEM insertAfter = TVI_FIRST;
                            auto      foundIt     = std::find_if(data.begin(), data.end(), [&](const auto& fti) -> bool { return CPathUtils::PathCompare(fti->path, path) == 0; });
                            auto      nextIt      = foundIt;
                            ++nextIt;
                            if (nextIt != data.cend())
                            {
                                insertAfter = GetItemForPath((*nextIt)->path);
                            }
                            InsertItem(foundIt->get(), hDir, insertAfter, {});
                        }
                    }
                    else
                        refreshRoot = true;
                }
                break;
                case FILE_ACTION_REMOVED:
                case FILE_ACTION_RENAMED_OLD_NAME:
                {
                    auto hItem = GetItemForPath(path);
                    if (hItem)
                    {
                        auto parent = TreeView_GetParent(*this, hItem);
                        auto owner = m_data.find(parent ? parent : TVI_ROOT);
                        if (owner == m_data.end())
                        {
                            refreshRoot = true;
                            break;
                        }
                        auto& data = owner->second->data;
                        auto found = std::find_if(data.begin(), data.end(), [&](const auto& fi) {
                            return CPathUtils::PathCompare(fi->path, path) == 0;
                        });
                        if (found == data.end())
                        {
                            refreshRoot = true;
                            break;
                        }
                        if (!TreeView_DeleteItem(*this, hItem))
                        {
                            refreshRoot = true;
                            break;
                        }
                        if ((*found)->isDir)
                        {
                            m_pathWatcher.RemovePath(path);
                            DiscardListings(hItem, path);
                        }
                        data.erase(found);
                    }
                }
                break;
                default:
                    break;
            }
        }
        if (refreshRoot)
            Refresh(TVI_ROOT);
    }
}

static std::wstring GitItemLabel(const FileTreeItem& item, const GitStatusMap* marks)
{
    auto label = item.displayPath.empty() ? CPathUtils::GetFileName(item.path) : item.displayPath;
    if (marks && !item.maxDummy && !item.isDot)
    {
        auto it = marks->find(item.path);
        if (it != marks->end())
        {
            const auto& mark = it->second;
            label += L"  ";
            if (item.isDir) label += mark.kind == L'!' ? L"Conflict" : L"Changes";
            else label += Wide(mark.review.label(static_cast<char>(mark.kind)));
        }
    }
    return label;
}

std::vector<std::wstring> CFileTree::ChangedFilePaths() const
{
    std::vector<std::wstring> paths;
    if (gitMarks && !m_path.empty())
        for (const auto& [path, mark] : *gitMarks)
            if (!mark.folder && !mark.hidden && PathIsChild(m_path, path))
                paths.push_back(path);
    return paths;
}

bool CFileTree::PreviewImage(std::wstring path)
{
    m_imagePath.clear();
    if (!m_pMainWindow->ShowImageDiff(path)) return false;
    m_imagePath = std::move(path);
    m_imageTab = HasActiveDocument() ? GetActiveDocument().m_path : std::wstring{};
    return true;
}

void CFileTree::NavigateChangedFile(bool previous)
{
    const auto files = ChangedFilePaths();
    auto current = HasActiveDocument() ? GetActiveDocument().m_path : std::wstring{};
    if (!m_imagePath.empty() && current == m_imageTab) current = m_imagePath;
    auto found = std::find_if(files.begin(), files.end(), [&](const auto& path) {
        return CPathUtils::PathCompare(path, current) == 0;
    });
    openAdjacentChangedFile(files.size(), found - files.begin(), previous, [&](size_t i) {
        const auto& path = files[i];
        if (!PreviewImage(path))
        {
            auto attributes = GetFileAttributesW(path.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
            if (OpenFile(path.c_str(), OpenFlags::AddToMRU | OpenFlags::IgnoreIfMissing) < 0) return false;
        }
        if (m_changesOnly)
            if (auto item = GetItemForPath(path))
            {
                TreeView_SelectItem(*this, item);
                TreeView_EnsureVisible(*this, item);
            }
        return true;
    });
}

void CFileTree::SetChangesOnly(bool enabled)
{
    m_chooseView = false;
    m_changesOnly = enabled;
    InvalidateUICommand(cmdWorkspaceChangesOnly, UI_INVALIDATIONS_PROPERTY, &UI_PKEY_BooleanValue);
    if (m_bRootBusy)
        m_refreshAfterListing = true;
    else
        Refresh(TVI_ROOT);
}

void CFileTree::ApplyWorkspaceMode(unsigned generation, bool changesOnly)
{
    if (generation != m_workspaceGeneration || !m_chooseView) return;
    m_chooseView = false;
    if (changesOnly != m_changesOnly) SetChangesOnly(changesOnly);
}

void CFileTree::UpdateGitLabels()
{
    if (m_changesOnly)
    {
        SetChangesOnly(true);
        return;
    }
    RecurseTree(TreeView_GetRoot(*this), [&](HTREEITEM handle) {
        const auto* item = GetFileTreeItem(*this, handle);
        if (item && !item->isDot && !item->maxDummy)
        {
            auto label = GitItemLabel(*item, gitMarks);
            TVITEM tv{};
            tv.mask = TVIF_TEXT;
            tv.hItem = handle;
            tv.pszText = label.data();
            TreeView_SetItem(*this, &tv);
        }
        return false;
    });
}

GitDirectories CFileTree::GetGitDirectories() const
{
    GitDirectories dirs;
    if (!m_path.empty())
        dirs.insert(m_path);
    for (const auto& [handle, data] : m_data)
        if (data && !data->refreshPath.empty())
            dirs.insert(data->refreshPath);
    return dirs;
}

bool CFileTree::InsertItem(const FileTreeItem* item, HTREEITEM parent, HTREEITEM insertAfter, const std::wstring& activePath)
{
    TVITEMEX       tvi    = {0};
    TVINSERTSTRUCT tvIns  = {nullptr};
    wchar_t        dots[] = L"..";

    tvi.mask              = TVIF_TEXT | TVIF_IMAGE | TVIF_SELECTEDIMAGE | TVIF_PARAM | TVIF_CHILDREN;

    const auto filename   = GitItemLabel(*item, gitMarks);
    tvi.pszText           = const_cast<LPWSTR>(filename.c_str());
    tvi.cchTextMax        = static_cast<int>(filename.length());
    tvi.cChildren         = 0;

    if (item->isDir)
    {
        auto dirIconIndex     = CSysImageList::GetInstance().GetDirIconIndex();
        auto dirOpenIconIndex = CSysImageList::GetInstance().GetDirOpenIconIndex();
        tvi.mask |= TVIF_EXPANDEDIMAGE;
        tvi.iImage         = dirIconIndex;
        tvi.iSelectedImage = dirIconIndex;
        tvi.iExpandedImage = dirOpenIconIndex;
        tvi.cChildren      = 1;
        if (item->isDot)
        {
            tvi.iImage         = 0;
            tvi.iSelectedImage = 0;
            tvi.iExpandedImage = 0;
            tvi.pszText        = dots;
            tvi.cchTextMax     = 3;
            tvi.cChildren      = 0;
        }
    }
    else
    {
        int fileIconIndex  = CSysImageList::GetInstance().GetFileIconIndex(item->path);
        tvi.iImage         = fileIconIndex;
        tvi.iSelectedImage = fileIconIndex;
    }
    if (item->maxDummy)
    {
        tvi.mask |= TVIF_STATE;
        tvi.state     = TVIS_CUT;
        tvi.stateMask = TVIS_CUT;
    }
    bool activePathMarked = false;
    if (!activePath.empty())
    {
        if (CPathUtils::PathCompare(item->path, activePath) == 0)
        {
            tvi.mask |= TVIF_STATE;
            tvi.state        = TVIS_BOLD;
            tvi.stateMask    = TVIS_BOLD;
            activePathMarked = true;
        }
    }

    tvi.lParam         = reinterpret_cast<LPARAM>(item);
    tvIns.itemex       = tvi;
    tvIns.hInsertAfter = insertAfter;
    tvIns.hParent      = parent;

    auto hInsertedItem = TreeView_InsertItem(*this, &tvIns);
    if (tvi.state == TVIS_BOLD)
        SetActiveItem(hInsertedItem);
    return activePathMarked;
}

void CFileTree::BlockRefresh(bool bBlock)
{
    if (bBlock)
        ++m_nBlockRefresh;
    else
        --m_nBlockRefresh;
    if (m_nBlockRefresh < 0)
    {
        // this should not happen!
        assert(false);
        m_nBlockRefresh = 0;
    }
    if (m_nBlockRefresh == 0)
    {
        Refresh(TVI_ROOT, false);
    }
}

void CFileTree::CancelListings()
{
    for (auto& listing : m_listings)
        listing.worker.request_stop();
    m_bRootBusy = false;
    m_refreshAfterListing = false;
}

HTREEITEM CFileTree::GetItemForPath(const std::wstring& expandpath)
{
    HTREEITEM hResult = nullptr;
    RecurseTree(TreeView_GetChild(*this, TVI_ROOT), [&](HTREEITEM hItem) -> bool {
        const FileTreeItem* pTreeItem = GetFileTreeItem(*this, hItem);
        if (pTreeItem)
        {
            if (CPathUtils::PathCompare(pTreeItem->path, expandpath) == 0)
            {
                hResult = hItem;
                return true;
            }
        }
        return false;
    });
    return hResult;
}
