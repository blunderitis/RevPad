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

IUIFramework* g_pFramework = nullptr; // Reference to the Ribbon framework.

namespace
{
RECT WorkspaceCloseRect(HWND headers, HTREEITEM item)
{
    RECT row{}, client{};
    if (!TreeView_GetItemRect(headers, item, &row, FALSE) || !GetClientRect(headers, &client))
        return {};
    row.right = client.right;
    row.left = max(0L, row.right - (row.bottom - row.top));
    return row;
}

LRESULT DrawWorkspaceHeader(const NMCUSTOMDRAW& draw, const std::vector<std::wstring>& folders, bool folded)
{
    if (draw.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
    if (draw.dwDrawStage != CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;
    const auto index = static_cast<size_t>(draw.lItemlParam);
    if (index >= folders.size()) return CDRF_DODEFAULT;

    auto headers = draw.hdr.hwndFrom;
    auto item = reinterpret_cast<HTREEITEM>(draw.dwItemSpec);
    auto close = WorkspaceCloseRect(headers, item);
    if (IsRectEmpty(&close)) return CDRF_DODEFAULT;
    RECT row{0, close.top, close.right, close.bottom};
    const bool selected = (draw.uItemState & CDIS_SELECTED) != 0;
    const bool active = (TreeView_GetItemState(headers, item, TVIS_BOLD) & TVIS_BOLD) != 0;
    const auto label = WorkspaceHeaderLabel(folders[index], active && !folded);
    auto dc = draw.hdc;
    const int saved = SaveDC(dc);
    SetDCBrushColor(dc, selected ? GetSysColor(COLOR_HIGHLIGHT) : TreeView_GetBkColor(headers));
    FillRect(dc, &row, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    SetTextColor(dc, selected ? GetSysColor(COLOR_HIGHLIGHTTEXT) : TreeView_GetTextColor(headers));
    SetBkMode(dc, TRANSPARENT);
    RECT text = row;
    text.left += GetSystemMetrics(SM_CXEDGE);
    text.right = close.left;
    constexpr UINT flags = DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX;
    DrawTextW(dc, label.c_str(), -1, &text, flags | DT_END_ELLIPSIS);
    DrawTextW(dc, L"\u00D7", 1, &close, flags | DT_CENTER);
    if (draw.uItemState & CDIS_FOCUS) DrawFocusRect(dc, &row);
    RestoreDC(dc, saved);
    return CDRF_SKIPDEFAULT;
}

// The ribbon uses native Rich Edit children for font and numeric fields.
LRESULT CALLBACK RibbonEditSubclass(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR)
{
    if (message == EM_SETBKGNDCOLOR)
    {
        // Remember the ribbon's requested color so light mode can restore it.
        SetWindowSubclass(hwnd, RibbonEditSubclass, id, wParam ? CLR_DEFAULT : static_cast<COLORREF>(lParam));
        const auto& theme = CTheme::Instance();
        if (theme.IsDarkTheme() && !theme.IsHighContrastMode())
        {
            const auto color = wParam ? GetSysColor(COLOR_WINDOW) : static_cast<COLORREF>(lParam);
            if (GetRValue(color) > 160 && GetGValue(color) > 160 && GetBValue(color) > 160)
                return DefSubclassProc(hwnd, message, FALSE, theme.GetThemeColor(GetSysColor(COLOR_WINDOW)));
        }
    }
    else if (message == EM_SETCHARFORMAT && lParam && CTheme::Instance().IsDarkTheme() && !CTheme::Instance().IsHighContrastMode())
    {
        const auto* requested = reinterpret_cast<const CHARFORMATW*>(lParam);
        if (requested->cbSize >= sizeof(CHARFORMATW) && requested->cbSize <= sizeof(CHARFORMAT2W) &&
            (requested->dwMask & CFM_COLOR))
        {
            CHARFORMAT2W format{};
            memcpy(&format, requested, requested->cbSize);
            format.dwEffects &= ~CFE_AUTOCOLOR;
            format.crTextColor = CTheme::Instance().GetThemeColor(GetSysColor(COLOR_WINDOWTEXT));
            return DefSubclassProc(hwnd, message, wParam, reinterpret_cast<LPARAM>(&format));
        }
    }
    else if (message == WM_NCDESTROY)
        RemoveWindowSubclass(hwnd, RibbonEditSubclass, id);
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

// Querying the visible ribbon page makes NetUI instantiate the native editors
// it otherwise paints as white placeholders until the pointer enters a field.
void MaterializeRibbonFields(IAccessible* page)
{
    long count = 0;
    if (FAILED(page->get_accChildCount(&count)) || count <= 0)
        return;

    std::vector<VARIANT> children(count);
    long fetched = 0;
    if (SUCCEEDED(AccessibleChildren(page, 0, count, children.data(), &fetched)))
    {
        for (long i = 0; i < fetched; ++i)
        {
            if (children[i].vt == VT_DISPATCH && children[i].pdispVal)
            {
                Microsoft::WRL::ComPtr<IAccessible> child;
                if (SUCCEEDED(children[i].pdispVal->QueryInterface(IID_PPV_ARGS(&child))))
                    MaterializeRibbonFields(child.Get());
            }
        }
    }
    for (auto& child : children)
        VariantClear(&child);
}

BOOL CALLBACK ThemeRibbonEdit(HWND hwnd, LPARAM)
{
    wchar_t name[32];
    if (!GetClassName(hwnd, name, _countof(name)))
        return TRUE;
    if (wcscmp(name, L"NetUICtrlNotifySink") == 0 && !GetWindow(hwnd, GW_CHILD) &&
        CTheme::Instance().IsDarkTheme() && !CTheme::Instance().IsHighContrastMode())
    {
        Microsoft::WRL::ComPtr<IAccessible> page;
        if (SUCCEEDED(AccessibleObjectFromWindow(GetParent(hwnd), static_cast<DWORD>(OBJID_CLIENT), IID_PPV_ARGS(&page))))
            MaterializeRibbonFields(page.Get());
        return TRUE;
    }
    if (_wcsicmp(name, MSFTEDIT_CLASS) != 0 ||
        !GetClassName(GetParent(hwnd), name, _countof(name)) || wcscmp(name, L"NetUICtrlNotifySink") != 0)
        return TRUE;

    const auto& theme = CTheme::Instance();
    DWORD_PTR original = 0;
    const bool hooked = GetWindowSubclass(hwnd, RibbonEditSubclass, 0, &original) != FALSE;
    if (theme.IsDarkTheme() && !theme.IsHighContrastMode())
    {
        if (!hooked)
        {
            const auto previous = SendMessage(hwnd, EM_SETBKGNDCOLOR, FALSE, theme.GetThemeColor(GetSysColor(COLOR_WINDOW)));
            SetWindowSubclass(hwnd, RibbonEditSubclass, 0, previous);
            // The ribbon can retain the light theme's text color on a theme switch.
            CHARFORMAT2 format{};
            format.cbSize = sizeof(format);
            format.dwMask = CFM_COLOR;
            format.crTextColor = theme.GetThemeColor(GetSysColor(COLOR_WINDOWTEXT));
            SendMessage(hwnd, EM_SETCHARFORMAT, SCF_ALL, reinterpret_cast<LPARAM>(&format));
        }
    }
    else if (hooked)
    {
        RemoveWindowSubclass(hwnd, RibbonEditSubclass, 0);
        SendMessage(hwnd, EM_SETBKGNDCOLOR, original == CLR_DEFAULT, original);
    }
    return TRUE;
}

// The ribbon creates its edit windows lazily when a tab or popup opens.
void CALLBACK OnRibbonWindowEvent(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG object, LONG child, DWORD, DWORD)
{
    if ((event == EVENT_OBJECT_CREATE || event == EVENT_OBJECT_SHOW) && object == OBJID_WINDOW && child == CHILDID_SELF)
        ThemeRibbonEdit(hwnd, 0);
}

} // namespace

CMainWindow::CMainWindow(HINSTANCE hInst, const WNDCLASSEX* wcx /* = nullptr*/)
    : CWindow(hInst, wcx)
    , m_statusBar(hInst)
    , m_tabBar(hInst)
    , m_editor(hInst)
    , m_fileTree(hInst, this)
    , m_tablistBtn(hInst)
    , m_newTabBtn(hInst)
    , m_closeTabBtn(hInst)
    , m_progressBar(hInst)
    , m_custToolTip(hResource)
    , m_treeWidth(0)
    , m_bDragging(false)
    , m_oldPt{0, 0}
    , m_fileTreeVisible(true)
    , m_bPathsToOpenMRU(true)
    , m_bIgnoreFileChanges(false)
    , m_initLine(0)
    , m_insertionIndex(-1)
    , m_windowRestored(false)
    , m_inMenuLoop(false)
    , m_scratchEditor(hResource)
    , m_lastFolderColorIndex(0)
    , m_blockCount(0)
    , m_normalThemeText(0)
    , m_normalThemeBack(0)
    , m_normalThemeHigh(0)
    , m_autoCompleter(this, &m_editor)
    , m_dwellStartPos(-1)
    , m_bBlockAutoIndent(false)
    , m_annotationsLastEndLine(0)
    , m_annotationsLastStartLine(0)
    , m_hShieldIcon(nullptr)
    , m_hCapsLockIcon(nullptr)
    , m_hLexerIcon(nullptr)
    , m_hZoomIcon(nullptr)
    , m_hZoomDarkIcon(nullptr)
    , m_hEmptyIcon(nullptr)
    , hEditorconfigActive(nullptr)
    , hEditorconfigInactive(nullptr)
    , m_cRef(1)
    , m_newCount(0)
    , m_pRibbon(nullptr)
    , m_ribbonHeight(0)
{
    auto cxIcon           = GetSystemMetrics(SM_CXSMICON);
    auto cyIcon           = GetSystemMetrics(SM_CYSMICON);

    m_hShieldIcon         = static_cast<HICON>(::LoadImage(hResource, MAKEINTRESOURCE(IDI_ELEVATED), IMAGE_ICON, cxIcon, cyIcon, LR_DEFAULTCOLOR));
    m_hCapsLockIcon       = static_cast<HICON>(::LoadImage(hResource, MAKEINTRESOURCE(IDI_CAPSLOCK), IMAGE_ICON, cxIcon, cyIcon, LR_DEFAULTCOLOR));
    m_hLexerIcon          = static_cast<HICON>(::LoadImage(hResource, MAKEINTRESOURCE(IDI_LEXER), IMAGE_ICON, cxIcon, cyIcon, LR_DEFAULTCOLOR));
    m_hZoomIcon           = static_cast<HICON>(::LoadImage(hResource, MAKEINTRESOURCE(IDI_ZOOM), IMAGE_ICON, cxIcon, cyIcon, LR_DEFAULTCOLOR));
    m_hZoomDarkIcon       = static_cast<HICON>(::LoadImage(hResource, MAKEINTRESOURCE(IDI_ZOOMDARK), IMAGE_ICON, cxIcon, cyIcon, LR_DEFAULTCOLOR));
    m_hEmptyIcon          = static_cast<HICON>(::LoadImage(hResource, MAKEINTRESOURCE(IDI_EMPTY), IMAGE_ICON, cxIcon, cyIcon, LR_DEFAULTCOLOR));
    hEditorconfigActive   = static_cast<HICON>(::LoadImage(hResource, MAKEINTRESOURCE(IDI_EDITORCONFIGACTIVE), IMAGE_ICON, cxIcon, cyIcon, LR_DEFAULTCOLOR));
    hEditorconfigInactive = static_cast<HICON>(::LoadImage(hResource, MAKEINTRESOURCE(IDI_EDITORCONFIGINACTIVE), IMAGE_ICON, cxIcon, cyIcon, LR_DEFAULTCOLOR));
    m_fileTreeVisible     = CIniSettings::Instance().GetInt64(L"View", L"FileTree", 1) != 0;
    m_scratchEditor.InitScratch(g_hRes);
}

extern void findReplaceFinish();
extern void regexCaptureFinish();

CMainWindow::~CMainWindow()
{
    if (m_ribbonEditHook)
        UnhookWinEvent(m_ribbonEditHook);
    DestroyIcon(m_hShieldIcon);
    DestroyIcon(m_hCapsLockIcon);
    DestroyIcon(m_hLexerIcon);
    DestroyIcon(m_hZoomIcon);
    DestroyIcon(m_hZoomDarkIcon);
    DestroyIcon(m_hEmptyIcon);
    DestroyIcon(hEditorconfigActive);
    DestroyIcon(hEditorconfigInactive);
}

// IUnknown method implementations.
ULONG STDMETHODCALLTYPE CMainWindow::AddRef()
{
    return InterlockedIncrement(&m_cRef);
}

ULONG STDMETHODCALLTYPE CMainWindow::Release()
{
    LONG cRef = InterlockedDecrement(&m_cRef);
    if (cRef == 0)
    {
        DebugBreak();
    }

    return cRef;
}

STDMETHODIMP CMainWindow::QueryInterface(REFIID iid, void** ppv)
{
    if (iid == __uuidof(IUnknown))
    {
        *ppv = static_cast<IUnknown*>(static_cast<IUIApplication*>(this));
    }
    else if (iid == __uuidof(IUIApplication))
    {
        *ppv = static_cast<IUIApplication*>(this);
    }
    else if (iid == __uuidof(IUICommandHandler))
    {
        *ppv = static_cast<IUICommandHandler*>(this);
    }
    else
    {
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

HRESULT CMainWindow::LoadRibbonSettings(IUnknown* pView)
{
    HRESULT hr = pView->QueryInterface(IID_PPV_ARGS(&m_pRibbon));
    if (!CAppUtils::FailedShowMessage(hr))
    {
        IStreamPtr   pStrm;
        std::wstring ribbonSettingsPath = CAppUtils::GetDataPath() + L"\\ribbonsettings";
        hr                              = SHCreateStreamOnFileEx(ribbonSettingsPath.c_str(), STGM_READ, 0, FALSE, nullptr, &pStrm);
        if (!CAppUtils::FailedShowMessage(hr))
        {
            hr = m_pRibbon->LoadSettingsFromStream(pStrm);
            CAppUtils::FailedShowMessage(hr);
        }
    }
    return hr;
}

HRESULT CMainWindow::SaveRibbonSettings()
{
    IStreamPtr   pStrm;
    std::wstring ribbonSettingsPath = CAppUtils::GetDataPath() + L"\\ribbonsettings";
    HRESULT      hr                 = SHCreateStreamOnFileEx(ribbonSettingsPath.c_str(),
                                                             STGM_WRITE | STGM_CREATE, FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, &pStrm);
    if (!CAppUtils::FailedShowMessage(hr))
    {
        LARGE_INTEGER  liPos{};
        ULARGE_INTEGER uliSize{};

        liPos.QuadPart   = 0;
        uliSize.QuadPart = 0;

        pStrm->Seek(liPos, STREAM_SEEK_SET, nullptr);
        pStrm->SetSize(uliSize);

        hr = m_pRibbon->SaveSettingsToStream(pStrm);
        CAppUtils::FailedShowMessage(hr);
    }
    m_pRibbon->Release();
    m_pRibbon = nullptr;
    return hr;
}

HRESULT CMainWindow::ResizeToRibbon()
{
    HRESULT hr = E_FAIL;
    if (m_pRibbon)
    {
        // Call to the framework to determine the desired height of the Ribbon.
        hr = m_pRibbon->GetHeight(&m_ribbonHeight);
        if (!CAppUtils::FailedShowMessage((hr)))
            ResizeChildWindows();
    }
    return hr;
}

//  PURPOSE: Called by the Ribbon framework for each command specified in markup, to allow
//           the host application to bind a command handler to that command.
STDMETHODIMP CMainWindow::OnCreateUICommand(
    UINT                nCmdID,
    UI_COMMANDTYPE      typeID,
    IUICommandHandler** ppCommandHandler)
{
    UNREFERENCED_PARAMETER(typeID);
    UNREFERENCED_PARAMETER(nCmdID);

    return QueryInterface(IID_PPV_ARGS(ppCommandHandler));
}

//  PURPOSE: Called when the state of a View (Ribbon is a view) changes, for example, created, destroyed, or resized.
STDMETHODIMP CMainWindow::OnViewChanged(
    UINT        viewId,
    UI_VIEWTYPE typeId,
    IUnknown*   pView,
    UI_VIEWVERB verb,
    INT         uReasonCode)
{
    UNREFERENCED_PARAMETER(uReasonCode);
    UNREFERENCED_PARAMETER(viewId);

    HRESULT hr = E_NOTIMPL;

    // Checks to see if the view that was changed was a Ribbon view.
    if (UI_VIEWTYPE_RIBBON == typeId)
    {
        switch (verb)
        {
                // The view was newly created.
            case UI_VIEWVERB_CREATE:
                hr = LoadRibbonSettings(pView);
                break;
                // The view has been resized.  For the Ribbon view, the application should
                // call GetHeight to determine the height of the ribbon.
            case UI_VIEWVERB_SIZE:
                hr = ResizeToRibbon();
                break;
                // The view was destroyed.
            case UI_VIEWVERB_DESTROY:
                hr = SaveRibbonSettings();
                break;
            default:
                break;
        }
    }

    return hr;
}

STDMETHODIMP CMainWindow::OnDestroyUICommand(
    UINT32             nCmdID,
    UI_COMMANDTYPE     typeID,
    IUICommandHandler* commandHandler)
{
    UNREFERENCED_PARAMETER(commandHandler);
    UNREFERENCED_PARAMETER(typeID);
    UNREFERENCED_PARAMETER(nCmdID);

    return E_NOTIMPL;
}

STDMETHODIMP CMainWindow::UpdateProperty(
    UINT               nCmdID,
    REFPROPERTYKEY     key,
    const PROPVARIANT* pPropVarCurrentValue,
    PROPVARIANT*       pPropVarNewValue)
{
    UNREFERENCED_PARAMETER(pPropVarCurrentValue);

    if (nCmdID == cmdWorkspaceChangesOnly && key == UI_PKEY_BooleanValue)
        return UIInitPropertyFromBoolean(key, m_fileTree.ChangesOnly(), pPropVarNewValue);
    if (nCmdID == cmdShowGitChanges && key == UI_PKEY_BooleanValue)
        return UIInitPropertyFromBoolean(key, m_showGitChanges, pPropVarNewValue);
    HRESULT hr    = E_NOTIMPL;
    HRESULT hrImg = E_NOTIMPL;
    if ((key == UI_PKEY_LargeImage) ||
        (key == UI_PKEY_SmallImage))
    {
        if (!IsWindows8OrGreater())
        {
            IUIImagePtr image = nullptr;
            const auto& imgIt = m_win7PNGWorkaroundData.find(nCmdID);
            if (imgIt != m_win7PNGWorkaroundData.end())
            {
                image = imgIt->second;
            }
            else
            {
                const auto& resourceData = CKeyboardShortcutHandler::Instance().GetResourceData();
                auto        whereAt      = std::find_if(resourceData.begin(), resourceData.end(),
                                                        [&](const auto& item) { return (static_cast<UINT>(item.second) == nCmdID); });
                while (whereAt != resourceData.end())
                {
                    auto sID = whereAt->first;
                    sID += L"_LargeImages_RESID";

                    auto ttIDit = resourceData.find(sID);
                    if (ttIDit == resourceData.end())
                    {
                        sID = whereAt->first;
                        sID += L"_SmallImages_RESID";
                        ttIDit = resourceData.find(sID);
                    }
                    if (ttIDit != resourceData.end())
                    {
                        if (SUCCEEDED(CAppUtils::CreateImage(MAKEINTRESOURCE(ttIDit->second), image)))
                        {
                            m_win7PNGWorkaroundData[nCmdID] = image;
                            break;
                        }
                    }
                    whereAt = std::find_if(std::next(whereAt), resourceData.end(),
                                           [&](const auto& item) { return (static_cast<UINT>(item.second) == nCmdID); });
                }
            }
            if (image)
            {
                hrImg = UIInitPropertyFromImage(key, image, pPropVarNewValue);
            }
        }
    }
    ICommand* pCmd = CCommandHandler::Instance().GetCommand(nCmdID);
    if (pCmd)
    {
        hr                    = pCmd->IUICommandHandlerUpdateProperty(key, pPropVarCurrentValue, pPropVarNewValue);
        std::wstring shortKey = CKeyboardShortcutHandler::Instance().GetTooltipTitleForCommand(static_cast<WORD>(nCmdID));
        if (!shortKey.empty())
            g_pFramework->InvalidateUICommand(nCmdID, UI_INVALIDATIONS_PROPERTY, &UI_PKEY_TooltipTitle);
        if (key == UI_PKEY_TooltipTitle)
        {
            if (!shortKey.empty())
            {
                hr = UIInitPropertyFromString(UI_PKEY_TooltipTitle, shortKey.c_str(), pPropVarNewValue);
            }
        }
    }
    if (hr == E_NOTIMPL)
    {
        const auto it = m_ribbonTranslations.find(nCmdID);
        if (it != m_ribbonTranslations.end())
        {
            for (const auto& [property, text] : it->second)
                if (property == key)
                    return InitPropVariantFromString(text.c_str(), pPropVarNewValue);
        }
    }
    if ((hrImg != E_NOTIMPL) && FAILED(hr))
        return hrImg;
    return hr;
}

STDMETHODIMP CMainWindow::Execute(
    UINT                  nCmdID,
    UI_EXECUTIONVERB      verb,
    const PROPERTYKEY*    key,
    const PROPVARIANT*    pPropVarValue,
    IUISimplePropertySet* pCommandExecutionProperties)
{
    HRESULT   hr   = S_OK;
    if (verb == UI_EXECUTIONVERB_EXECUTE && nCmdID != cmdNextGitChange && nCmdID != cmdPrevGitChange)
        DismissDeletedCodePreview();

    ICommand* pCmd = CCommandHandler::Instance().GetCommand(nCmdID);
    if (pCmd)
    {
        hr = pCmd->IUICommandHandlerExecute(verb, key, pPropVarValue, pCommandExecutionProperties);
        if (hr == E_NOTIMPL)
        {
            hr = S_OK;
            if (verb == UI_EXECUTIONVERB_EXECUTE)
                DoCommand(nCmdID, 0);
        }
    }
    else
        DoCommand(nCmdID, 0);
    return hr;
}

void CMainWindow::About() const
{
    CAboutDlg dlg(*this);
    dlg.DoModal(g_hRes, IDD_ABOUTBOX, *this, NULL);
}

void CMainWindow::ShowCommandPalette()
{
    if (!m_commandPaletteDlg)
        m_commandPaletteDlg = std::make_unique<CCommandPaletteDlg>(*this);

    RECT rect{};
    GetClientRect(*this, &rect);
    RECT tabrc{};
    TabCtrl_GetItemRect(m_tabBar, 0, &tabrc);
    MapWindowPoints(m_tabBar, *this, reinterpret_cast<LPPOINT>(&tabrc), 2);
    const int      treeWidth = m_fileTreeVisible ? m_treeWidth : 0;
    const int      marginY   = CDPIAware::Instance().Scale(*this, 10);
    const int      marginX   = CDPIAware::Instance().Scale(*this, 30);
    constexpr UINT flags     = SWP_NOOWNERZORDER | SWP_NOZORDER | SWP_SHOWWINDOW | SWP_NOCOPYBITS;

    m_commandPaletteDlg->ShowModeless(g_hRes, IDD_COMMANDPALETTE, *this, false);
    RECT thisRc{};
    GetClientRect(*m_commandPaletteDlg, &thisRc);
    RECT pos{};
    pos.left   = treeWidth + marginX + rect.left;
    pos.top    = tabrc.bottom + marginY + rect.top;
    pos.right  = rect.right - marginX;
    pos.bottom = pos.top + thisRc.bottom - thisRc.top;
    MapWindowPoints(*this, nullptr, reinterpret_cast<LPPOINT>(&pos), 2);

    SetWindowPos(*m_commandPaletteDlg, nullptr,
                 pos.left, pos.top, pos.right - pos.left, pos.bottom - pos.top,
                 flags);
    m_commandPaletteDlg->ClearFilterText();
}

std::wstring CMainWindow::GetAppName()
{
    auto title = LoadResourceWString(g_hRes, IDS_APP_TITLE);
    return title;
}

std::wstring CMainWindow::GetWindowClassName()
{
    return L"MandalaDev.RevPad.MainWindow." + CAppUtils::GetSessionID();
}

std::wstring CMainWindow::GetNewTabName()
{
    // Tab's start at 1, m_mewCount left at value of last ticket used.
    int          newCount = ++m_newCount;
    ResString    newRes(g_hRes, IDS_NEW_TABTITLE);
    std::wstring tabName = CStringUtils::Format(newRes, newCount);
    return tabName;
}

HWND CMainWindow::FindAppMainWindow(HWND hStartWnd, bool* isThisInstance) const
{
    std::wstring myClassName = GetWindowClassName();
    while (hStartWnd)
    {
        wchar_t classname[257]{}; // docs for WNDCLASS state that a class name is max 256 chars.
        GetClassName(hStartWnd, classname, _countof(classname));
        if (myClassName.compare(classname) == 0)
            break;
        hStartWnd = GetParent(hStartWnd);
    }
    if (isThisInstance)
        *isThisInstance = hStartWnd != nullptr && hStartWnd == *this;
    return hStartWnd;
}

static HRESULT SetTaskbarProperties(HWND window, bool elevated)
{
    Microsoft::WRL::ComPtr<IPropertyStore> store;
    HRESULT hr = SHGetPropertyStoreForWindow(window, IID_PPV_ARGS(store.GetAddressOf()));
    if (FAILED(hr))
        return hr;
    auto set = [&](REFPROPERTYKEY key, const std::wstring& value) {
        PROPVARIANT prop{};
        HRESULT result = InitPropVariantFromString(value.c_str(), &prop);
        if (SUCCEEDED(result))
            result = store->SetValue(key, prop);
        PropVariantClear(&prop);
        return result;
    };
    const auto path = CPathUtils::GetModulePath();
    auto command = L"\"" + path + L"\" /multiple";
    if (elevated)
        command += L" /admin";
    // The shell consumes the relaunch properties when the window AppID is assigned.
    hr = set(PKEY_AppUserModel_RelaunchCommand, command);
    if (SUCCEEDED(hr))
        hr = set(PKEY_AppUserModel_RelaunchDisplayNameResource, L"@" + path + L",-" + std::to_wstring(IDS_REVPAD_NAME));
    if (SUCCEEDED(hr))
        hr = set(PKEY_AppUserModel_RelaunchIconResource, path + L",-" + std::to_wstring(elevated ? IDI_REVPAD_TASKBAR_ELEVATED : IDI_REVPAD_TASKBAR));
    if (SUCCEEDED(hr))
        hr = set(PKEY_AppUserModel_ID, elevated ? APP_ID_ELEVATED : APP_ID);
    return SUCCEEDED(hr) ? store->Commit() : hr;
}

bool CMainWindow::RegisterAndCreateWindow(bool elevated)
{
    WNDCLASSEX wcx             = {sizeof(WNDCLASSEX)}; // Set size and zero out rest.

    // wcx.style = 0; - Don't use CS_HREDRAW or CS_VREDRAW with a Ribbon
    wcx.style                  = CS_DBLCLKS;
    wcx.lpfnWndProc            = stWinMsgHandler;
    wcx.hInstance              = hResource;
    const std::wstring clsName = GetWindowClassName();
    wcx.lpszClassName          = clsName.c_str();
    wcx.hIcon                  = LoadIcon(GetModuleHandle(nullptr), MAKEINTRESOURCE(IDI_BOWPAD));
    wcx.hbrBackground          = reinterpret_cast<HBRUSH>((COLOR_3DFACE + 1));
    wcx.hIconSm                = LoadIcon(GetModuleHandle(nullptr), MAKEINTRESOURCE(IDI_BOWPAD));
    wcx.hCursor                = LoadCursor(nullptr, static_cast<LPTSTR>(IDC_SIZEWE)); // for resizing the tree control
    if (RegisterWindow(&wcx))
    {
        // create the window hidden, then after the window is created use the RestoreWindowPos
        // methods of the CIniSettings to show the window and move it to the saved position.
        // RestoreWindowPos uses the API SetWindowPlacement() which ensures the window is automatically
        // shown on a monitor and not outside (e.g. if the window position was saved on an external
        // monitor but that monitor is not connected now).
        if (CreateEx(WS_EX_ACCEPTFILES | WS_EX_NOINHERITLAYOUT, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, nullptr))
        {
            SetTaskbarProperties(*this, elevated);
            CAutoCloakWindow autoCloak(*this);

            SetFileTreeWidth(static_cast<int>(CIniSettings::Instance().GetInt64(L"View", L"FileTreeWidth", 200)));
            std::wstring winPosKey = L"MainWindow_" + GetMonitorSetupHash();
            CIniSettings::Instance().RestoreWindowPos(winPosKey.c_str(), *this, 0);
            UpdateWindow(*this);
            m_editor.StartupDone();
            PostMessage(m_hwnd, WM_AFTERINIT, 0, 0);
            return true;
        }
    }
    return false;
}

LRESULT CALLBACK CMainWindow::WinMsgHandler(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_CREATE:
            HandleCreate(hwnd);
            break;
        case WM_COMMAND:
            if (m_ribbonToggle && reinterpret_cast<HWND>(lParam) == m_ribbonToggle && HIWORD(wParam) == BN_CLICKED)
            {
                const bool visible = Button_GetCheck(m_ribbonToggle) != BST_CHECKED;
                if (SetRibbonVisible(visible))
                    CIniSettings::Instance().SetInt64(L"View", L"ShowRibbon", visible);
                SetFocus(m_editor);
                return 0;
            }
            return DoCommand(wParam, lParam);
        case WM_SIZE:
            ResizeChildWindows();
            break;
        case WM_GETMINMAXINFO:
        {
            MINMAXINFO& mmi      = *reinterpret_cast<MINMAXINFO*>(lParam);
            mmi.ptMinTrackSize.x = 400;
            mmi.ptMinTrackSize.y = 100;
            return 0;
        }
        case WM_DRAWITEM:
        {
            const DRAWITEMSTRUCT& dis = *reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
            if (dis.CtlType == ODT_TAB)
                return ::SendMessage(dis.hwndItem, WM_DRAWITEM, wParam, lParam);
        }
        break;
        case WM_MOUSEMOVE:
            return OnMouseMove(static_cast<UINT>(wParam), {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});

        case WM_LBUTTONDOWN:
            return OnLButtonDown(static_cast<UINT>(wParam), {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});

        case WM_LBUTTONUP:
            return OnLButtonUp(static_cast<UINT>(wParam), {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});

        case WM_EDITORFILEDROP:
        case WM_DROPFILES:
        {
            auto hDrop = reinterpret_cast<HDROP>(wParam);
            OnOutOfScope(
                DragFinish(hDrop););
            HandleDropFiles(hDrop, true);
        }
        break;
        case WM_TABWINDOWREADY:
            AcceptTabWindow(reinterpret_cast<HWND>(wParam));
            return 0;
        case WM_COPYDATA:
        {
            if (lParam == 0)
                return 0;
            const COPYDATASTRUCT& cds = *reinterpret_cast<const COPYDATASTRUCT*>(lParam);
            switch (cds.dwData)
            {
                case CD_COMMAND_LINE:
                    HandleCopyDataCommandLine(cds);
                    break;
                case CD_COMMAND_MOVETAB:
                    return static_cast<LRESULT>(HandleCopyDataMoveTab(cds));
                default:
                    break;
            }
        }
        break;
        case WM_MOVETODESKTOP:
            PostMessage(*this, WM_MOVETODESKTOP2, wParam, lParam);
            break;
        case WM_MOVETODESKTOP2:
        {
            IVirtualDesktopManager* pvdm = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_VirtualDesktopManager, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pvdm))) && pvdm)
            {
                GUID guid{};
                if (SUCCEEDED(pvdm->GetWindowDesktopId(reinterpret_cast<HWND>(lParam), &guid)))
                    pvdm->MoveWindowToDesktop(*this, guid);
                SetForegroundWindow(*this);
                pvdm->Release();
            }
            return TRUE;
        }
        case WM_AFTERINIT:
            HandleAfterInit();
            break;
        case WM_NOTIFY:
        {
            LPNMHDR pnmHdr = reinterpret_cast<LPNMHDR>(lParam);
            APPVERIFY(pnmHdr != nullptr);
            if (pnmHdr == nullptr)
                return 0;
            const NMHDR& nmHdr = *pnmHdr;
            if (nmHdr.hwndFrom == m_workspaceHeaders)
            {
                if (nmHdr.code == NM_CUSTOMDRAW)
                    return DrawWorkspaceHeader(*reinterpret_cast<NMCUSTOMDRAW*>(lParam), m_workspaceFolders, m_workspaceFolded);
                bool close = nmHdr.code == TVN_KEYDOWN && reinterpret_cast<NMTVKEYDOWN*>(lParam)->wVKey == VK_DELETE;
                if (nmHdr.code == NM_CLICK || nmHdr.code == NM_RETURN || close)
                {
                    auto item = TreeView_GetSelection(m_workspaceHeaders);
                    if (nmHdr.code == NM_CLICK)
                    {
                        TVHITTESTINFO hit{};
                        GetCursorPos(&hit.pt);
                        ScreenToClient(m_workspaceHeaders, &hit.pt);
                        item = TreeView_HitTest(m_workspaceHeaders, &hit);
                        if (item)
                        {
                            const auto rect = WorkspaceCloseRect(m_workspaceHeaders, item);
                            close = PtInRect(&rect, hit.pt) != FALSE;
                        }
                    }
                    TVITEMW info{};
                    info.mask = TVIF_PARAM;
                    info.hItem = item;
                    if (item && TreeView_GetItem(m_workspaceHeaders, &info))
                    {
                        const auto index = static_cast<size_t>(info.lParam);
                        if (index >= m_workspaceFolders.size()) return TRUE;
                        if (close)
                        {
                            CloseWorkspaceFolder(index);
                            return TRUE;
                        }
                        auto path = m_workspaceFolders[index];
                        if (CPathUtils::PathCompare(path, m_fileTree.GetPath()) == 0)
                        {
                            m_workspaceFolded = !m_workspaceFolded;
                            CIniSettings::Instance().SetInt64(L"Workspace", L"Folded", m_workspaceFolded);
                            UpdateWorkspaceHeaders();
                        }
                        else
                            OpenWorkspaceFolder(path);
                    }
                    return TRUE;
                }
                return 0;
            }

            switch (nmHdr.code)
            {
                case TTN_GETDISPINFO:
                {
                    LPNMTTDISPINFO lpNmtdi = reinterpret_cast<LPNMTTDISPINFO>(lParam);
                    HandleGetDispInfo(static_cast<int>(nmHdr.idFrom), lpNmtdi);
                }
                break;
                default:
                    break;
            }

            if (nmHdr.idFrom == reinterpret_cast<UINT_PTR>(&m_tabBar) || nmHdr.hwndFrom == m_tabBar)
            {
                return HandleTabBarEvents(nmHdr, wParam, lParam);
            }
            if (nmHdr.idFrom == reinterpret_cast<UINT_PTR>(&m_editor) || nmHdr.hwndFrom == m_editor)
            {
                return HandleEditorEvents(nmHdr, wParam, lParam);
            }
            if (nmHdr.idFrom == reinterpret_cast<UINT_PTR>(&m_fileTree) || nmHdr.hwndFrom == m_fileTree)
            {
                return HandleFileTreeEvents(nmHdr, wParam, lParam);
            }
        }
        break;

        case WM_WORKSPACEGITMODE:
            m_fileTree.ApplyWorkspaceMode(static_cast<unsigned>(wParam), lParam != 0);
            return 0;
        case WM_GITSTATUSCHANGED:
            m_gitRefreshNeeded = true;
            return 0;
        case WM_ACTIVATEAPP:
            if (!wParam)
                AutoSaveCurrentTab();
            if (wParam)
            {
                m_gitRefreshNeeded = true;
                m_baselineTime = 0;
            }
            break;
        case WM_SETFOCUS: // lParam HWND that is losing focus.
        {
            SetFocus(m_editor);
            m_editor.Scintilla().SetFocus(true);
            // the update check can show a dialog. Doing this in the
            // WM_SetFocus handler causes problems due to the dialog
            // having its own message queue.
            // See issue #129 https://sourceforge.net/p/bowpad-sk/tickets/129/
            // To avoid these problems, set a timer instead. The timer
            // will fire after all messages related to the focus change have
            // been handled, and then it is safe to show a message box dialog.
            SetTimer(*this, TIMER_UPDATECHECK, 200, nullptr);
        }
        break;
        case WM_CLIPBOARDUPDATE:
            HandleClipboardUpdate();
            break;
        case WM_TIMER:
            if (wParam >= COMMAND_TIMER_ID_START)
                CCommandHandler::Instance().OnTimer(static_cast<UINT>(wParam));
            switch (wParam)
            {
                case UpdateCheck::timer:
                    m_updateCheck.poll(*this);
                    break;
                case schemePollTimer:
                    PollScheme();
                    break;
                case TIMER_SCHEME_COLOUR:
                {
                    KillTimer(*this, TIMER_SCHEME_COLOUR);
                    auto& editor = m_editor.Scintilla();
                    if (IsSchemeDocument())
                    {
                        auto text = Scheme::buffer(editor);
                        Scheme::Source source(text);
                        Scheme::colour(editor, &source, CTheme::Instance().IsDarkTheme());
                        SchemeNames();
                    }
                    break;
                }
                case TIMER_DRAFTS:
                    for (auto it = m_pendingDrafts.begin(); it != m_pendingDrafts.end();)
                    {
                        if (SnapshotDraft(*it))
                            it = m_pendingDrafts.erase(it);
                        else
                            ++it;
                    }
                    if (m_pendingDrafts.empty())
                        KillTimer(*this, TIMER_DRAFTS);
                    break;
                case TIMER_GITSTATUS:
                    RefreshGitStatus();
                    RefreshGitOverlay();
                    break;
                case TIMER_UPDATECHECK:
                    KillTimer(*this, TIMER_UPDATECHECK);
                    CheckForOutsideChanges();
                    break;
                case TIMER_SELCHANGE:
                    KillTimer(*this, TIMER_SELCHANGE);
                    m_editor.MarkSelectedWord(false, false);
                    break;
                case TIMER_CHECKLINES:
                {
                    KillTimer(*this, TIMER_CHECKLINES);

                    auto activeLexer = static_cast<int>(m_editor.Scintilla().Lexer());
                    auto lexerData   = CLexStyles::Instance().GetLexerDataForLexer(activeLexer);
                    if (!lexerData.annotations.empty())
                    {
                        sptr_t lineSize = 1024;
                        auto   pLine    = std::make_unique<char[]>(lineSize);

                        auto   eolBytes = 1;
                        switch (m_editor.Scintilla().EOLMode())
                        {
                            case Scintilla::EndOfLine::CrLf:
                                eolBytes = 2;
                                break;
                            default:
                                eolBytes = 1;
                                break;
                        }
                        auto firstVisibleDocLine = m_editor.Scintilla().DocLineFromVisible(m_editor.Scintilla().FirstVisibleLine());
                        auto lastVisibleDocLine  = m_editor.Scintilla().DocLineFromVisible(m_editor.Scintilla().FirstVisibleLine() + m_editor.Scintilla().LinesOnScreen());
                        auto startLine           = firstVisibleDocLine;
                        auto endLine             = lastVisibleDocLine;
                        // adjust startLine and endLine to exclude the range m_annotationsLastStartLine to m_annotationsLastEndLine
                        if (m_annotationsLastEndLine > startLine && m_annotationsLastEndLine < endLine)
                            startLine = m_annotationsLastEndLine;
                        if (m_annotationsLastStartLine > startLine && m_annotationsLastStartLine < endLine)
                            endLine = m_annotationsLastStartLine;
                        for (sptr_t line = startLine; line <= endLine; ++line)
                        {
                            if (m_editor.Scintilla().MarkerGet(line) & (1 << Review::noteMarker)) continue;
                            auto curLineSize = m_editor.Scintilla().GetLine(line, nullptr);
                            if (curLineSize <= eolBytes)
                                continue;
                            if (curLineSize > lineSize)
                            {
                                lineSize = curLineSize + 1024;
                                pLine    = std::make_unique<char[]>(lineSize);
                            }
                            m_editor.Scintilla().GetLine(line, pLine.get());
                            pLine[curLineSize - eolBytes] = 0;
                            if ( curLineSize - eolBytes - 1 > 0 && (pLine[curLineSize - eolBytes - 1] == '\r' || pLine[curLineSize - eolBytes - 1] == '\n'))
                            {
                                pLine[curLineSize - eolBytes - 1] = 0;
                                --curLineSize;
                            }
                            std::string_view sLine(pLine.get(), curLineSize - eolBytes);
                            bool             textSet = false;
                            for (const auto& [sRegex, annotation] : lexerData.annotations)
                            {
                                try
                                {
                                    const std::regex rx(sRegex, std::regex_constants::icase);
                                    if (!std::regex_match(sLine.begin(), sLine.end(), rx))
                                        continue;
                                    m_editor.Scintilla().EOLAnnotationSetText(line, annotation.c_str());
                                    m_editor.Scintilla().EOLAnnotationSetStyle(line, STYLE_FOLDDISPLAYTEXT);
                                    textSet = true;
                                    break;
                                }
                                catch (const std::regex_error&)
                                {
                                    continue;
                                }
                            }
                            if (!textSet)
                                m_editor.Scintilla().EOLAnnotationSetText(line, nullptr);
                        }
                        m_annotationsLastStartLine = startLine;
                        m_annotationsLastEndLine = endLine;
                    }
                }
                break;
                case TIMER_DWELLEND:
                {
                    KillTimer(*this, TIMER_DWELLEND);

                    if (!m_keyboardPreview && !m_deletedCodePreview.active(m_editor.Scintilla()) && m_editor.Scintilla().CallTipActive())
                    {
                        EnumThreadWindows(
                            GetCurrentThreadId(),
                            [](HWND hWnd, LPARAM lParam) -> BOOL {
                                wchar_t szClassName[100]{};
                                GetClassName(hWnd, szClassName, _countof(szClassName));
                                if (wcscmp(szClassName, L"CallTip") == 0)
                                {
                                    auto  msgPos = GetMessagePos();
                                    POINT pt     = {GET_X_LPARAM(msgPos), GET_Y_LPARAM(msgPos)};
                                    RECT  rc{};
                                    GetWindowRect(hWnd, &rc);
                                    if (!PtInRect(&rc, pt))
                                    {
                                        auto pThis = reinterpret_cast<CMainWindow*>(lParam);
                                        pThis->m_editor.Scintilla().CallTipCancel();
                                    }
                                    return FALSE;
                                }
                                return TRUE;
                            },
                            reinterpret_cast<LPARAM>(this));
                    }
                    auto  msgPos = GetMessagePos();
                    POINT pt     = {GET_X_LPARAM(msgPos), GET_Y_LPARAM(msgPos)};
                    RECT  rc{};
                    GetWindowRect(m_custToolTip, &rc);
                    if (!PtInRect(&rc, pt) || !IsWindowVisible(m_custToolTip))
                    {
                        if (IsWindowVisible(m_custToolTip))
                            m_dwellStartPos = -1;
                        m_custToolTip.HideTip();
                    }
                    if (IsWindowVisible(m_custToolTip) || (!m_keyboardPreview && !m_deletedCodePreview.active(m_editor.Scintilla()) && m_editor.Scintilla().CallTipActive()))
                        SetTimer(*this, TIMER_DWELLEND, 300, nullptr);
                }
                break;
                default:
                    break;
            }
            break;
        case WM_DESTROY:
            EndBlame();
            m_gitStopping = true;
            findReplaceFinish();
            regexCaptureFinish();
            g_pFramework->Destroy();
            PostQuitMessage(0);
            break;
        case WM_QUERYENDSESSION:
            if (m_saving || m_closing) return FALSE;
            for (int i = 0; i < m_tabBar.GetItemCount(); ++i)
                if (!SnapshotDraft(m_tabBar.GetIDFromIndex(i))) return FALSE;
            CCommandHandler::Instance().OnClose();
            CIniSettings::Instance().Save();
            return TRUE;
        case WM_CLOSE:
            if (m_saving || m_closing || !IsWindowEnabled(*this)) return 0;
            // Close all tabs, don't leave any open even a blank one.
            if (CloseAllTabs(true))
            {
                std::wstring winPosKey = L"MainWindow_" + GetMonitorSetupHash();
                CIniSettings::Instance().SaveWindowPos(winPosKey.c_str(), *this);
                DestroyWindow(m_hwnd);
            }
            break;
        case WM_STATUSBAR_MSG:
            HandleStatusBar(wParam, lParam);
            break;
        case WM_ENTERMENULOOP:
            m_inMenuLoop = true;
            break;
        case WM_EXITMENULOOP:
            m_inMenuLoop = false;
            break;
        case WM_SETCURSOR:
        {
            // Because the tab bar does not set the cursor if the mouse pointer
            // is over its 'extended' area (the area where no tab buttons are shown
            // on the right side up to the point where the scroll buttons would appear),
            // we have to set the cursor for that area here to an arrow.
            // The tab control resizes itself to the width of the area of the buttons!
            DWORD pos = GetMessagePos();
            POINT pt  = {GET_X_LPARAM(pos), GET_Y_LPARAM(pos)};
            RECT  tabRc{};
            TabCtrl_GetItemRect(m_tabBar, 0, &tabRc);
            MapWindowPoints(m_tabBar, nullptr, reinterpret_cast<LPPOINT>(&tabRc), 2);
            tabRc.top -= 3; // adjust for margin
            if ((pt.y <= tabRc.bottom) && (pt.y >= tabRc.top))
            {
                SetCursor(LoadCursor(nullptr, static_cast<LPTSTR>(IDC_ARROW)));
                return TRUE;
            }
            // Pass the message onto the system so the cursor adapts
            // such as changing to the appropriate sizing cursor when
            // over the window border.
            return DefWindowProc(hwnd, uMsg, wParam, lParam);
        }
        case WM_CANHIDECURSOR:
        {
            BOOL* result = reinterpret_cast<BOOL*>(lParam);
            *result      = m_inMenuLoop ? FALSE : TRUE;
        }
        break;
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL:
        {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            RECT  rc;
            GetWindowRect(m_tabBar, &rc);
            RECT tabRc{};
            TabCtrl_GetItemRect(m_tabBar, 0, &tabRc);
            MapWindowPoints(m_tabBar, nullptr, reinterpret_cast<LPPOINT>(&tabRc), 2);
            rc.bottom = tabRc.bottom;
            if (PtInRect(&rc, pt))
            {
                if (SendMessage(m_tabBar, uMsg, wParam, lParam))
                    return 0;
            }
            GetWindowRect(m_fileTree, &rc);
            if (PtInRect(&rc, pt))
            {
                if (SendMessage(m_fileTree, uMsg, wParam, lParam))
                    return 0;
            }
            return DefWindowProc(hwnd, uMsg, wParam, lParam);
        }
        case WM_SETTINGCHANGE:
        case WM_SYSCOLORCHANGE:
        case WM_DPICHANGED:
            SendMessage(m_editor, uMsg, wParam, lParam);
            CDPIAware::Instance().Invalidate();
            CTheme::Instance().OnSysColorChanged();
            SetTheme(CTheme::Instance().IsDarkTheme());
            if (uMsg == WM_DPICHANGED)
            {
                RECT rc;
                GetWindowRect(*this, &rc);
                const RECT* rect = reinterpret_cast<RECT*>(lParam);
                SetWindowPos(*this, nullptr, rect->left, rect->top, rect->right - rect->left, rect->bottom - rect->top, SWP_NOZORDER | SWP_NOACTIVATE);
            }
            break;
        case WM_LBUTTONDBLCLK:
        {
            RECT rc{}, tabRc{};
            GetWindowRect(m_tabBar, &rc);
            TabCtrl_GetItemRect(m_tabBar, m_tabBar.GetItemCount() - 1LL, &tabRc);
            MapWindowPoints(m_tabBar, nullptr, reinterpret_cast<LPPOINT>(&tabRc), 2);
            if (tabRc.right > rc.right)
                break;
            rc.bottom = tabRc.bottom;
            rc.left   = tabRc.right;
            POINT pt{};
            pt.x = GET_X_LPARAM(lParam);
            pt.y = GET_Y_LPARAM(lParam);
            MapWindowPoints(*this, nullptr, &pt, 1);

            if (PtInRect(&rc, pt))
                OpenNewTab();
        }
        break;
        case WM_SCICHAR:
        {
            auto ret = m_autoCompleter.HandleChar(wParam, lParam);
            return ret ? 1 : 0;
        }
        default:
            return DefWindowProc(hwnd, uMsg, wParam, lParam);
    }

    return 0;
}

bool CMainWindow::Initialize()
{
    m_fileTree.Init(hResource, *this);
    m_reviewButton = CreateWindowExW(0, WC_BUTTONW, L"Review Tools", WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, *this, reinterpret_cast<HMENU>(static_cast<INT_PTR>(cmdReviewTools)), hResource, nullptr);
    m_markReviewedButton = CreateWindowExW(0, WC_BUTTONW, L"\u2713", WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, *this, reinterpret_cast<HMENU>(static_cast<INT_PTR>(cmdMarkReviewed)), hResource, nullptr);
    m_ribbonToggle = CreateWindowExW(0, WC_BUTTONW, L"Ribbon", WS_CHILD | WS_TABSTOP | BS_CHECKBOX,
        0, 0, 0, 0, *this, nullptr, hResource, nullptr);
    for (auto button : {m_reviewButton, m_markReviewedButton, m_ribbonToggle})
        SendMessage(button, WM_SETFONT, SendMessage(m_fileTree, WM_GETFONT, 0, 0), 0);
    m_workspaceHeaders = CreateWindowExW(0, WC_TREEVIEWW, L"Workspaces",
        WS_CHILD | WS_TABSTOP | TVS_FULLROWSELECT | TVS_NOHSCROLL | TVS_INFOTIP | TVS_SHOWSELALWAYS,
        0, 0, 0, 0, *this, nullptr, hResource, nullptr);
    CCommandHandler::Instance().AddCommand(&m_fileTree);
    CCommandHandler::Instance().AddCommand(cmdNew);
    CCommandHandler::Instance().AddCommand(cmdClose);
    CCommandHandler::Instance().AddCommand(cmdCloseAll);
    CCommandHandler::Instance().AddCommand(cmdCloseAllButThis);
    CCommandHandler::Instance().AddCommand(cmdCopyPath);
    CCommandHandler::Instance().AddCommand(cmdCopyName);
    CCommandHandler::Instance().AddCommand(cmdCopyDir);
    CCommandHandler::Instance().AddCommand(cmdExplore);
    CCommandHandler::Instance().AddCommand(cmdExploreProperties);
    CCommandHandler::Instance().AddCommand(cmdPasteHistory);
    CCommandHandler::Instance().AddCommand(cmdTabListDropdownMenu);
    CCommandHandler::Instance().AddCommand(cmdAbout);
    CCommandHandler::Instance().AddCommand(cmdOnlineHelp);
    CCommandHandler::Instance().AddCommand(cmdSettings);
    CCommandHandler::Instance().AddCommand(cmdSchemeConsole);
    CCommandHandler::Instance().AddCommand(cmdSchemeEvaluate);
    CCommandHandler::Instance().AddCommand(cmdSchemeDocument);
    CCommandHandler::Instance().AddCommand(cmdSchemeInline);
    CCommandHandler::Instance().AddCommand(cmdSchemeRun);
    CCommandHandler::Instance().AddCommand(cmdSchemeExpand);
    CCommandHandler::Instance().AddCommand(cmdSchemePrevious);
    CCommandHandler::Instance().AddCommand(cmdSchemeNext);
    CCommandHandler::Instance().AddCommand(cmdSchemeCallers);
    CCommandHandler::Instance().AddCommand(cmdSchemeInstall);
    CCommandHandler::Instance().AddCommand(cmdSchemeInterpreter);
    CCommandHandler::Instance().AddCommand(cmdReviewTools);
    CCommandHandler::Instance().AddCommand(cmdSaveCheckpoint);
    CCommandHandler::Instance().AddCommand(cmdMarkReviewed);
    CCommandHandler::Instance().AddCommand(cmdHideReviewed);
    CCommandHandler::Instance().AddCommand(cmdReviewNote);
    CCommandHandler::Instance().AddCommand(cmdCopyReview);
    CCommandHandler::Instance().AddCommand(cmdSignatureChanges);
    CCommandHandler::Instance().AddCommand(cmdChangedFunctions);
    CCommandHandler::Instance().AddCommand(cmdRevertChange);

    m_editor.Init(hResource, *this);
    DragAcceptFiles(m_editor, TRUE);
    SendMessage(m_editor, WM_SETREDRAW, FALSE, 0);
    OnOutOfScope(SendMessage(m_editor, WM_SETREDRAW, TRUE, 0));
    m_autoCompleter.Init();
    m_statusBar.Init(*this, true);
    m_statusBar.SetHandlerFunc([](COLORREF clr) -> COLORREF {
        return CTheme::Instance().GetThemeColor(clr);
    });
    m_fileTree.gitMarks = &m_gitMarks;
    m_tabBar.gitMarkForTab = [this](int index) {
        auto id = m_tabBar.GetIDFromIndex(index);
        if (m_docManager.HasDocumentID(id))
        {
            auto it = m_gitMarks.find(m_docManager.GetDocumentFromID(id).m_path);
            if (it != m_gitMarks.end())
                return it->second;
        }
        return GitMark{};
    };
    m_tabBar.Init(hResource, *this);
    SetTimer(*this, TIMER_GITSTATUS, 450, nullptr);
    m_tablistBtn.Init(hResource, *this, reinterpret_cast<HMENU>(cmdTabListDropdownMenu));
    m_tablistBtn.SetText(L"\u25BC");
    m_newTabBtn.Init(hResource, *this, reinterpret_cast<HMENU>(cmdNew));
    if (IsWindows10OrGreater())
        m_newTabBtn.SetText(L"\u2795");
    else
        m_newTabBtn.SetText(L"+");
    m_closeTabBtn.Init(hResource, *this, reinterpret_cast<HMENU>(cmdClose));
    if (IsWindows10OrGreater())
        m_closeTabBtn.SetText(L"\u274C");
    else
        m_closeTabBtn.SetText(L"X");
    m_closeTabBtn.SetTextColor(RGB(255, 0, 0));
    m_progressBar.Init(hResource, *this);
    static ResString rsClickToCopy(g_hRes, IDS_CLICKTOCOPYTOCLIPBOARD);
    m_custToolTip.Init(m_editor, *this, rsClickToCopy);
    // Note DestroyIcon not technically needed here but we may as well leave in
    // in case someone changes things to load a non static resource.
    HIMAGELIST hImgList = ImageList_Create(13, 13, ILC_COLOR32 | ILC_MASK, 0, 3);
    m_tabBarImageList.reset(hImgList);
    HICON hIcon = ::LoadIcon(hResource, MAKEINTRESOURCE(IDI_SAVED_ICON));
    assert(hIcon != nullptr);
    ImageList_AddIcon(hImgList, hIcon);
    DestroyIcon(hIcon);
    hIcon = ::LoadIcon(hResource, MAKEINTRESOURCE(IDI_UNSAVED_ICON));
    assert(hIcon != nullptr);
    ImageList_AddIcon(hImgList, hIcon);
    DestroyIcon(hIcon);
    hIcon = ::LoadIcon(hResource, MAKEINTRESOURCE(IDI_READONLY_ICON));
    assert(hIcon != nullptr);
    ImageList_AddIcon(hImgList, hIcon);
    DestroyIcon(hIcon);
    m_tabBar.SetImageList(hImgList);

    m_showGitChanges = CIniSettings::Instance().GetInt64(L"View", L"ShowGitChanges", 1) != 0;
    if (!CreateRibbon())
        return false;

    if (!SetRibbonVisible(CIniSettings::Instance().GetInt64(L"View", L"ShowRibbon", 1) != 0))
        Button_SetCheck(m_ribbonToggle, BST_CHECKED);

    // Tell UAC that lower integrity processes are allowed to send WM_COPYDATA messages to this process (or window)
    HMODULE hDll = GetModuleHandle(TEXT("user32.dll"));
    if (hDll)
    {
        // first try ChangeWindowMessageFilterEx, if it's not available (i.e., running on Vista), then
        // try ChangeWindowMessageFilter.
        using MESSAGEFILTERFUNCEX             = BOOL(WINAPI*)(HWND hWnd, UINT message, DWORD action, VOID * pChangeFilterStruct);
        MESSAGEFILTERFUNCEX func              = reinterpret_cast<MESSAGEFILTERFUNCEX>(GetProcAddress(hDll, "ChangeWindowMessageFilterEx"));

        constexpr UINT      WM_COPYGLOBALDATA = 0x0049;
        if (func)
        {
            // note:
            // this enabled dropping files from e.g. explorer, but only
            // on the main window, status bar, tab bar and the file tree.
            // it does NOT work on the scintilla window because scintilla
            // calls RegisterDragDrop() - and OLE drag'n'drop does not work
            // between different elevation levels! Unfortunately, once
            // a window calls RegisterDragDrop() the WM_DROPFILES message also
            // won't work anymore...
            func(*this, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
            func(*this, WM_COPYGLOBALDATA, MSGFLT_ALLOW, nullptr);
            func(*this, WM_DROPFILES, MSGFLT_ALLOW, nullptr);
        }
        else
        {
            ChangeWindowMessageFilter(WM_COPYDATA, MSGFLT_ADD);
            ChangeWindowMessageFilter(WM_COPYGLOBALDATA, MSGFLT_ADD);
            ChangeWindowMessageFilter(WM_DROPFILES, MSGFLT_ADD);
        }
    }

    GetRibbonColors(m_normalThemeText, m_normalThemeBack, m_normalThemeHigh);
    SetTheme(CTheme::Instance().IsDarkTheme());
    CTheme::Instance().RegisterThemeChangeCallback(
        [this]() {
            SetTheme(CTheme::Instance().IsDarkTheme());
        });

    CCommandHandler::Instance().Init(this);
    CKeyboardShortcutHandler::Instance().UpdateTooltips();
    g_pFramework->FlushPendingInvalidations();
    AddClipboardFormatListener(*this);
    return true;
}

bool CMainWindow::SetRibbonVisible(bool visible)
{
    IPropertyStorePtr store;
    PROPVARIANT value{};
    if (!m_pRibbon || FAILED(m_pRibbon->QueryInterface(&store)) ||
        FAILED(UIInitPropertyFromBoolean(UI_PKEY_Viewable, visible, &value)) ||
        FAILED(store->SetValue(UI_PKEY_Viewable, value)) || FAILED(store->Commit()))
        return false;

    Button_SetCheck(m_ribbonToggle, visible ? BST_CHECKED : BST_UNCHECKED);
    return true;
}

bool CMainWindow::CreateRibbon()
{
    assert(!g_pFramework); // Not supporting re-initializing.
    // Here we instantiate the Ribbon framework object.
    HRESULT hr = CoCreateInstance(CLSID_UIRibbonFramework, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&g_pFramework));
    if (CAppUtils::FailedShowMessage(hr))
        return false;

    hr = g_pFramework->Initialize(*this, this);
    if (CAppUtils::FailedShowMessage(hr))
        return false;

    // Finally, we load the binary markup.  This will initiate callbacks to the IUIApplication object
    // that was provided to the framework earlier, allowing command handlers to be bound to individual
    // commands.
    // Language packs also contain BowPad's older ribbon layout.
    // Use RevPad's layout and take translated text from the language pack.
    m_ribbonEditHook = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_SHOW, nullptr, OnRibbonWindowEvent,
                                       GetCurrentProcessId(), GetCurrentThreadId(), WINEVENT_OUTOFCONTEXT);
    hr = g_pFramework->LoadUI(g_hInst, L"REVPAD_RIBBON");
    if (CAppUtils::FailedShowMessage(hr))
        return false;
    if (g_hRes != g_hInst)
    {
        const auto& symbols = CKeyboardShortcutHandler::Instance().GetResourceData();
        static const std::pair<std::wstring_view, PROPERTYKEY> properties[] = {
            {L"_LabelTitle_RESID", UI_PKEY_Label},
            {L"_LabelDescription_RESID", UI_PKEY_LabelDescription},
            {L"_TooltipTitle_RESID", UI_PKEY_TooltipTitle},
            {L"_TooltipDescription_RESID", UI_PKEY_TooltipDescription},
            {L"_Keytip_RESID", UI_PKEY_Keytip},
        };
        for (const auto& [name, resourceId] : symbols)
        {
            for (const auto& [suffix, key] : properties)
            {
                if (!name.ends_with(suffix))
                    continue;
                auto command = symbols.find(name.substr(0, name.size() - suffix.size()));
                if (command == symbols.end())
                    continue;
                auto label = LoadResourceWString(g_hRes, resourceId);
                if (label.empty())
                    continue;
                m_ribbonTranslations[command->second].emplace_back(key, std::move(label));
                g_pFramework->InvalidateUICommand(command->second, UI_INVALIDATIONS_PROPERTY, &key);
            }
        }
        g_pFramework->FlushPendingInvalidations();
    }
    return true;
}

void CMainWindow::SetRibbonColors(COLORREF text, COLORREF background, COLORREF highlight)
{
    IPropertyStorePtr spPropertyStore;

    // g_pFramework is a pointer to the IUIFramework interface that is assigned
    // when the Ribbon is initialized.
    if (SUCCEEDED(g_pFramework->QueryInterface(&spPropertyStore)))
    {
        PROPVARIANT propVarBackground{};
        PROPVARIANT propVarHighlight{};
        PROPVARIANT propVarText{};

        // UI_HSBCOLOR is a type defined in UIRibbon.h that is composed of
        // three component values: hue, saturation and brightness, respectively.
        BYTE        h, s, b;
        GDIHelpers::RGBToHSB(text, h, s, b);
        UI_HSBCOLOR textColor = UI_HSB(h, s, b);
        GDIHelpers::RGBToHSB(background, h, s, b);
        UI_HSBCOLOR backgroundColor = UI_HSB(h, s, b);
        GDIHelpers::RGBToHSB(highlight, h, s, b);
        UI_HSBCOLOR highlightColor = UI_HSB(h, s, b);

        InitPropVariantFromUInt32(backgroundColor, &propVarBackground);
        InitPropVariantFromUInt32(highlightColor, &propVarHighlight);
        InitPropVariantFromUInt32(textColor, &propVarText);

        spPropertyStore->SetValue(UI_PKEY_GlobalBackgroundColor, propVarBackground);
        spPropertyStore->SetValue(UI_PKEY_GlobalHighlightColor, propVarHighlight);
        spPropertyStore->SetValue(UI_PKEY_GlobalTextColor, propVarText);

        spPropertyStore->Commit();
    }
}

void CMainWindow::SetRibbonColorsHSB(UI_HSBCOLOR text, UI_HSBCOLOR background, UI_HSBCOLOR highlight)
{
    IPropertyStorePtr spPropertyStore;

    APPVERIFY(g_pFramework != nullptr);
    // g_pFramework is a pointer to the IUIFramework interface that is assigned
    // when the Ribbon is initialized.
    HRESULT hr = g_pFramework->QueryInterface(&spPropertyStore);
    if (SUCCEEDED(hr))
    {
        PROPVARIANT propVarBackground;
        PROPVARIANT propVarHighlight;
        PROPVARIANT propVarText;

        InitPropVariantFromUInt32(background, &propVarBackground);
        InitPropVariantFromUInt32(highlight, &propVarHighlight);
        InitPropVariantFromUInt32(text, &propVarText);

        spPropertyStore->SetValue(UI_PKEY_GlobalBackgroundColor, propVarBackground);
        spPropertyStore->SetValue(UI_PKEY_GlobalHighlightColor, propVarHighlight);
        spPropertyStore->SetValue(UI_PKEY_GlobalTextColor, propVarText);

        spPropertyStore->Commit();
    }
}

void CMainWindow::GetRibbonColors(UI_HSBCOLOR& text, UI_HSBCOLOR& background, UI_HSBCOLOR& highlight)
{
    IPropertyStorePtr spPropertyStore;

    // g_pFramework is a pointer to the IUIFramework interface that is assigned
    // when the Ribbon is initialized.
    HRESULT           hr = g_pFramework->QueryInterface(&spPropertyStore);
    if (SUCCEEDED(hr))
    {
        PROPVARIANT propVarBackground;
        PROPVARIANT propVarHighlight;
        PROPVARIANT propVarText;

        spPropertyStore->GetValue(UI_PKEY_GlobalBackgroundColor, &propVarBackground);
        spPropertyStore->GetValue(UI_PKEY_GlobalHighlightColor, &propVarHighlight);
        spPropertyStore->GetValue(UI_PKEY_GlobalTextColor, &propVarText);

        text       = propVarText.uintVal;
        background = propVarBackground.uintVal;
        highlight  = propVarHighlight.uintVal;
    }
}

// Implementation helper only,
// use CTheme::Instance::SetDarkTheme to actually set the theme.
#ifndef UI_PKEY_DarkModeRibbon
// ReSharper disable once CppInconsistentNaming
DEFINE_UIPROPERTYKEY(UI_PKEY_DarkModeRibbon, VT_BOOL, 2004);
// ReSharper disable once CppInconsistentNaming
DEFINE_UIPROPERTYKEY(UI_PKEY_ApplicationButtonColor, VT_UI4, 2003);
#endif
void CMainWindow::SetTheme(bool dark)
{
    // as of the windows 10 update 1809, the background color
    // of the ribbon does not change anymore!
    // But, through reverse engineering I found the UI_PKEY_DarkModeRibbon
    // property, which we can use instead.
    bool                      bCanChangeBackground = true;
    auto                      version              = CPathUtils::GetVersionFromFile(L"uiribbon.dll");
    std::vector<std::wstring> tokens;
    stringtok(tokens, version, false, L".");
    if (tokens.size() == 4)
    {
        constexpr int windows10Build1809 = 17763;
        int major, build;
        if (CAppUtils::TryParse(tokens[0].c_str(), major) && CAppUtils::TryParse(tokens[2].c_str(), build) &&
            major == 10 && build >= windows10Build1809)
            bCanChangeBackground = false;
    }

    Win10Colors::AccentColor accentColor;
    if (SUCCEEDED(Win10Colors::GetAccentColor(accentColor)))
    {
        BYTE h = 0, s = 0, b = 0;
        GDIHelpers::RGBToHSB(accentColor.accent, h, s, b);
        UI_HSBCOLOR       aColor = UI_HSB(h, s, b);

        IPropertyStorePtr spPropertyStore;
        HRESULT           hr = g_pFramework->QueryInterface(&spPropertyStore);
        if (SUCCEEDED(hr))
        {
            PROPVARIANT propVarAccentColor;
            InitPropVariantFromUInt32(aColor, &propVarAccentColor);
            spPropertyStore->SetValue(UI_PKEY_ApplicationButtonColor, propVarAccentColor);
            spPropertyStore->Commit();
        }
    }

    if (dark)
    {
        if (bCanChangeBackground)
            SetRibbonColorsHSB(UI_HSB(0, 0, 255), UI_HSB(160, 0, 0), UI_HSB(160, 44, 0));
        else
        {
            IPropertyStorePtr spPropertyStore;
            HRESULT           hr = g_pFramework->QueryInterface(&spPropertyStore);
            if (SUCCEEDED(hr))
            {
                DarkModeHelper::Instance().AllowDarkModeForWindow(*this, TRUE);
                PROPVARIANT propVarDarkMode;
                InitPropVariantFromBoolean(1, &propVarDarkMode);
                spPropertyStore->SetValue(UI_PKEY_DarkModeRibbon, propVarDarkMode);
                spPropertyStore->Commit();
            }
        }

        DarkModeHelper::Instance().AllowDarkModeForApp(TRUE);

        auto darkModeForWindow = [](HWND hWnd) {
            DarkModeHelper::Instance().AllowDarkModeForWindow(hWnd, TRUE);
            SetWindowTheme(hWnd, L"Explorer", nullptr);
        };

        SetClassLongPtr(m_hwnd, GCLP_HBRBACKGROUND, reinterpret_cast<LONG_PTR>(GetStockObject(BLACK_BRUSH)));
        SetClassLongPtr(m_tabBar, GCLP_HBRBACKGROUND, reinterpret_cast<LONG_PTR>(GetStockObject(BLACK_BRUSH)));
        darkModeForWindow(m_hwnd);
        darkModeForWindow(m_statusBar);
        darkModeForWindow(m_tabBar);
        darkModeForWindow(m_fileTree);
        darkModeForWindow(m_workspaceHeaders);
        darkModeForWindow(m_tablistBtn);
        darkModeForWindow(m_newTabBtn);
        darkModeForWindow(m_closeTabBtn);
        darkModeForWindow(m_editor);

        BOOL                                        darkFlag = TRUE;
        DarkModeHelper::WINDOWCOMPOSITIONATTRIBDATA data     = {DarkModeHelper::WCA_USEDARKMODECOLORS, &darkFlag, sizeof(darkFlag)};
        DarkModeHelper::Instance().SetWindowCompositionAttribute(*this, &data);
        DarkModeHelper::Instance().FlushMenuThemes();
        DarkModeHelper::Instance().RefreshImmersiveColorPolicyState();
    }
    else
    {
        SetRibbonColorsHSB(m_normalThemeText, m_normalThemeBack, m_normalThemeHigh);
        if (!bCanChangeBackground)
        {
            DarkModeHelper::Instance().AllowDarkModeForWindow(*this, FALSE);
            IPropertyStorePtr spPropertyStore;
            HRESULT           hr = g_pFramework->QueryInterface(&spPropertyStore);
            if (SUCCEEDED(hr))
            {
                PROPVARIANT propVarDarkMode;
                InitPropVariantFromBoolean(false, &propVarDarkMode);
                spPropertyStore->SetValue(UI_PKEY_DarkModeRibbon, propVarDarkMode);
                spPropertyStore->Commit();
            }
        }

        auto normalModeForWindow = [](HWND hWnd) {
            DarkModeHelper::Instance().AllowDarkModeForWindow(hWnd, FALSE);
            SetWindowTheme(hWnd, L"Explorer", nullptr);
        };

        SetClassLongPtr(m_hwnd, GCLP_HBRBACKGROUND, reinterpret_cast<LONG_PTR>(GetSysColorBrush(COLOR_3DFACE)));
        SetClassLongPtr(m_tabBar, GCLP_HBRBACKGROUND, reinterpret_cast<LONG_PTR>(GetSysColorBrush(COLOR_3DFACE)));
        normalModeForWindow(m_hwnd);
        normalModeForWindow(m_statusBar);
        normalModeForWindow(m_tabBar);
        normalModeForWindow(m_fileTree);
        normalModeForWindow(m_workspaceHeaders);
        normalModeForWindow(m_tablistBtn);
        normalModeForWindow(m_newTabBtn);
        normalModeForWindow(m_closeTabBtn);
        normalModeForWindow(m_editor);

        BOOL                                        darkFlag = FALSE;
        DarkModeHelper::WINDOWCOMPOSITIONATTRIBDATA data     = {DarkModeHelper::WCA_USEDARKMODECOLORS, &darkFlag, sizeof(darkFlag)};
        DarkModeHelper::Instance().SetWindowCompositionAttribute(*this, &data);
        DarkModeHelper::Instance().FlushMenuThemes();
        DarkModeHelper::Instance().AllowDarkModeForApp(FALSE);
        DarkModeHelper::Instance().RefreshImmersiveColorPolicyState();
    }
    CTheme::SetThemeForControl(m_ribbonToggle, dark);
    TreeView_SetBkColor(m_workspaceHeaders, CTheme::Instance().GetThemeColor(GetSysColor(COLOR_WINDOW)));
    TreeView_SetTextColor(m_workspaceHeaders, CTheme::Instance().GetThemeColor(GetSysColor(COLOR_WINDOWTEXT)));
    auto activeTabId = m_tabBar.GetCurrentTabId();
    if (activeTabId.IsValid())
    {
        m_editor.Scintilla().ClearDocumentStyle();
        m_editor.Scintilla().Colourise(0, m_editor.Scintilla().PositionFromLine(m_editor.Scintilla().LinesOnScreen() + 1));
        const auto& doc = m_docManager.GetDocumentFromID(activeTabId);
        m_editor.SetupLexerForLang(doc.GetLanguage());
        RefreshAnnotations();
    }
    DarkModeHelper::Instance().RefreshTitleBarThemeColor(*this, dark);
    EnumChildWindows(*this, ThemeRibbonEdit, 0);
    CCommandHandler::Instance().OnThemeChanged(dark);
    RedrawWindow(*this, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE | RDW_ERASE | RDW_INTERNALPAINT | RDW_ALLCHILDREN | RDW_UPDATENOW | RDW_ERASENOW);
    RECT rc{0};
    GetWindowRect(*this, &rc);
    SetWindowPos(*this, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top - 1, SWP_DRAWFRAME | SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOOWNERZORDER | SWP_NOZORDER);
    SetWindowPos(*this, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_DRAWFRAME | SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOOWNERZORDER | SWP_NOZORDER);
}
