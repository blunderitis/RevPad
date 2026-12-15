// Part of RevPad, derived from BowPad.
//
// Copyright (C) 2014-2018, 2020-2022 - Stefan Kueng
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
#include "CmdPluginsConfig.h"
#include "RevPad.h"
#include "AppUtils.h"
#include "UnicodeUtils.h"
#include "StringUtils.h"
#include "PathUtils.h"
#include "DownloadFile.h"
#include "TempFile.h"
#include "CommandHandler.h"
#include "Theme.h"
#include "ResString.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <thread>
#include <VersionHelpers.h>

// The upstream plugin catalog specifies a minimum BowPad major/minor version.
constexpr int BOWPAD_PLUGIN_COMPATIBILITY = 209;

constexpr int WM_INITPLUGINS = (WM_APP + 10);

namespace
{
    constexpr auto pluginUrl = L"https://raw.githubusercontent.com/stefankueng/BowPad/main/plugins/";

    std::vector<PluginInfo> readCatalog(std::istream& input)
    {
        std::map<std::wstring, PluginInfo> plugins;
        std::string name, version, minimum, description;
        while (std::getline(input, name) && std::getline(input, version) &&
               std::getline(input, minimum) && std::getline(input, description))
        {
            if (name.find('\0') != std::string::npos || version.find('\0') != std::string::npos ||
                minimum.find('\0') != std::string::npos)
                continue;
            PluginInfo info;
            info.name = CUnicodeUtils::StdGetUnicode(name);
            // The name is also used as a single directory name during removal.
            if (info.name.empty() || info.name.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos ||
                info.name.back() == L'.' || info.name.back() == L' ')
                continue;

            int minVersion = 0;
            if (!CAppUtils::TryParse(CUnicodeUtils::StdGetUnicode(version).c_str(), info.version) || info.version <= 0 ||
                !CAppUtils::TryParse(CUnicodeUtils::StdGetUnicode(minimum).c_str(), minVersion) ||
                minVersion < 0 || minVersion > BOWPAD_PLUGIN_COMPATIBILITY)
                continue;

            info.description = CUnicodeUtils::StdGetUnicode(description);
            SearchReplace(info.description, L"\\n", L"\r\n");
            plugins[info.name] = std::move(info);
        }
        std::vector<PluginInfo> result;
        result.reserve(plugins.size());
        for (auto& entry : plugins)
            result.push_back(std::move(entry.second));
        return result;
    }

    bool installPlugin(const std::filesystem::path& directory, const std::wstring& name)
    {
        std::error_code error;
        std::filesystem::create_directories(directory, error);
        if (error)
            return false;
        CDownloadFile downloader(L"RevPad", nullptr);
        auto archive = CTempFiles::Instance().GetTempFilePath(true, L".zip");
        return !archive.empty() && downloader.DownloadFile(pluginUrl + name + L".zip", archive) &&
               CPathUtils::Unzip2Folder(archive.c_str(), directory.c_str());
    }

    bool removePlugin(HWND owner, const std::filesystem::path& path)
    {
        IFileOperationPtr operation = nullptr;
        if (CAppUtils::FailedShowMessage(operation.CreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL)))
            return false;

        DWORD flags = FOF_ALLOWUNDO | FOF_NO_CONNECTED_ELEMENTS | FOF_NOCONFIRMATION | FOF_NORECURSION | FOF_SILENT | FOFX_SHOWELEVATIONPROMPT;
        if (IsWindows8OrGreater())
            flags |= FOFX_RECYCLEONDELETE | FOFX_ADDUNDORECORD;

        IShellItemPtr target = nullptr;
        if (CAppUtils::FailedShowMessage(operation->SetOperationFlags(flags)) ||
            CAppUtils::FailedShowMessage(operation->SetOwnerWindow(owner)) ||
            CAppUtils::FailedShowMessage(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&target))) ||
            CAppUtils::FailedShowMessage(operation->DeleteItem(target, nullptr)) ||
            CAppUtils::FailedShowMessage(operation->PerformOperations()))
            return false;

        BOOL aborted = FALSE;
        return !CAppUtils::FailedShowMessage(operation->GetAnyOperationsAborted(&aborted)) && !aborted;
    }
}

CPluginsConfigDlg::CPluginsConfigDlg(void* obj)
    : ICommand(obj)
{
}

LRESULT CPluginsConfigDlg::DlgFunc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            InitDialog(hwndDlg, IDI_BOWPAD);
            CTheme::Instance().SetThemeForDialog(*this, CTheme::Instance().IsDarkTheme());

            m_resizer.Init(hwndDlg);
            m_resizer.UseSizeGrip(!CTheme::Instance().IsDarkTheme());
            m_resizer.AddControl(hwndDlg, IDC_PLUGINGROUP, RESIZER_TOPLEFTBOTTOMRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_PLUGINSLIST, RESIZER_TOPLEFTBOTTOMRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_DESC, RESIZER_BOTTOMLEFTRIGHT);
            m_resizer.AddControl(hwndDlg, IDC_INFO, RESIZER_BOTTOMLEFTRIGHT);
            m_resizer.AddControl(hwndDlg, IDOK, RESIZER_BOTTOMRIGHT);

            SetWindowTheme(GetDlgItem(*this, IDC_PLUGINSLIST), L"Explorer", nullptr);

            // Closing the dialog can abandon the future while WinINet finishes.
            // Neither the worker nor the posted message owns any dialog state.
            try
            {
                std::packaged_task<std::vector<PluginInfo>()> load([path = CTempFiles::Instance().GetTempFilePath(true)] {
                    CDownloadFile downloader(L"RevPad", nullptr);
                    if (path.empty() || !downloader.DownloadFile(std::wstring(pluginUrl) + L"plugins.txt", path))
                        return std::vector<PluginInfo>{};
                    std::ifstream input{std::filesystem::path(path)};
                    return readCatalog(input);
                });
                m_catalog = load.get_future();
                std::thread([hwndDlg, load = std::move(load)]() mutable {
                    load();
                    PostMessage(hwndDlg, WM_INITPLUGINS, 0, 0);
                }).detach();
            }
            catch (const std::system_error&)
            {
                m_threadEnded = true;
                InitPluginsList();
            }
            return FALSE;
        }
        case WM_INITPLUGINS:
        {
            if (!m_catalog.valid() || m_catalog.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                break;
            try
            {
                m_plugins = m_catalog.get();
                for (auto& info : m_plugins)
                    info.installedVersion = CCommandHandler::Instance().GetPluginVersion(info.name);
            }
            catch (const std::exception&)
            {
                m_plugins.clear();
            }
            m_threadEnded = true;
            InitPluginsList();
            break;
        }
        case WM_SIZE:
            m_resizer.DoResize(LOWORD(lParam), HIWORD(lParam));
            break;
        case WM_GETMINMAXINFO:
        {
            MINMAXINFO* mmi       = reinterpret_cast<MINMAXINFO*>(lParam);
            mmi->ptMinTrackSize.x = m_resizer.GetDlgRectScreen()->right;
            mmi->ptMinTrackSize.y = m_resizer.GetDlgRectScreen()->bottom;
            return 0;
        }
        case WM_COMMAND:
            return DoCommand(LOWORD(wParam), HIWORD(wParam));
        case WM_NOTIFY:
            switch (wParam)
            {
                case IDC_PLUGINSLIST:
                    return DoListNotify(reinterpret_cast<LPNMITEMACTIVATE>(lParam));
            }
            return FALSE;
    }
    return FALSE;
}

LRESULT CPluginsConfigDlg::DoCommand(int id, int /*msg*/)
{
    switch (id)
    {
        case IDOK:
        {
            const auto dataPath = CAppUtils::GetDataPath();
            HWND hListCtrl = GetDlgItem(*this, IDC_PLUGINSLIST);
            const int count = ListView_GetItemCount(hListCtrl);
            if (dataPath.empty() || count != static_cast<int>(m_plugins.size()))
                return 1;

            const auto directory = std::filesystem::path(dataPath) / L"plugins";
            bool bChanged = false;
            for (int index = 0; index < count; ++index)
            {
                const auto& info = m_plugins[index];
                if (!ListView_GetCheckState(hListCtrl, index))
                {
                    if (info.installedVersion > 0 && removePlugin(GetHwnd(), directory / info.name))
                        bChanged = true;
                    continue;
                }
                if (info.version <= info.installedVersion)
                    continue;
                if (installPlugin(directory, info.name))
                    bChanged = true;
                else
                {
                    ResString failed(g_hRes, IDS_PLUGINS_INSTALLFAILED);
                    auto message = CStringUtils::Format(static_cast<LPCWSTR>(failed), info.name.c_str());
                    MessageBox(GetHwnd(), message.c_str(), L"RevPad", MB_ICONINFORMATION);
                }
            }
            if (bChanged)
            {
                ResString rRestartRequired(g_hRes, IDS_PLUGINS_RESTARTREQUIRED);
                MessageBox(GetHwnd(), static_cast<LPCWSTR>(rRestartRequired), L"RevPad", MB_ICONINFORMATION);
            }
        }
            [[fallthrough]];
        case IDCANCEL:
            EndDialog(*this, id);
            break;
    }
    return 1;
}

LRESULT CPluginsConfigDlg::DoListNotify(LPNMITEMACTIVATE lpNMItemActivate)
{
    switch (lpNMItemActivate->hdr.code)
    {
        case NM_CLICK:
        {
            if (lpNMItemActivate->iItem < 0 || lpNMItemActivate->iItem >= static_cast<int>(m_plugins.size()))
            {
                SetDlgItemText(*this, IDC_DESC, L"");
                return 0;
            }
            const auto& info = m_plugins[lpNMItemActivate->iItem];
            SetDlgItemText(*this, IDC_DESC, info.description.c_str());
        }
        break;
        case LVN_GETEMPTYMARKUP:
        {
            NMLVEMPTYMARKUP* lpNMEmptyMarkup = reinterpret_cast<NMLVEMPTYMARKUP*>(lpNMItemActivate);
            lpNMEmptyMarkup->dwFlags         = EMF_CENTERED;
            ResString rThreadIsRunning(g_hRes, IDS_FETCHING_PLUGINS_LIST);
            ResString rEmpty(g_hRes, IDS_NO_PLUGINS_AVAILABLE);
            wcscpy_s(lpNMEmptyMarkup->szMarkup, m_threadEnded ? rEmpty : rThreadIsRunning);
            return TRUE;
        }
        default:
            break;
    }
    return 0;
}

void CPluginsConfigDlg::InitPluginsList()
{
    HWND  hListControl = GetDlgItem(*this, IDC_PLUGINSLIST);
    DWORD exStyle      = LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP | LVS_EX_FULLROWSELECT | LVS_EX_CHECKBOXES;
    SendMessage(hListControl, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(hListControl);

    int c = Header_GetItemCount(ListView_GetHeader(hListControl)) - 1;
    while (c >= 0)
        ListView_DeleteColumn(hListControl, c--);

    ListView_SetExtendedListViewStyle(hListControl, exStyle);

    ResString sName(g_hRes, IDS_PLUGINLIST_NAME);
    ResString sVersion(g_hRes, IDS_PLUGINLIST_VERSION);
    ResString sInstVersion(g_hRes, IDS_PLUGINLIST_INSTVERSION);

    LVCOLUMN  lvc = {0};
    lvc.mask      = LVCF_TEXT | LVCF_FMT;
    lvc.fmt       = LVCFMT_LEFT;
    lvc.cx        = -1;
    lvc.pszText   = const_cast<LPWSTR>(static_cast<LPCWSTR>(sName));
    ListView_InsertColumn(hListControl, 0, &lvc);
    lvc.pszText = const_cast<LPWSTR>(static_cast<LPCWSTR>(sVersion));
    lvc.fmt     = LVCFMT_RIGHT;
    ListView_InsertColumn(hListControl, 1, &lvc);
    lvc.fmt     = LVCFMT_LEFT;
    lvc.pszText = const_cast<LPWSTR>(static_cast<LPCWSTR>(sInstVersion));
    ListView_InsertColumn(hListControl, 2, &lvc);

    auto versionText = [](int version) {
        constexpr int majorUnit = 100;
        return CStringUtils::Format(L"%d.%d", version / majorUnit, version % majorUnit);
    };
    int index = 0;
    for (auto& info : m_plugins)
    {
        LVITEM item  = {0};
        item.iItem   = index;
        item.mask    = LVIF_TEXT;
        item.pszText = info.name.data();
        if (ListView_InsertItem(hListControl, &item) != index)
        {
            EnableWindow(GetDlgItem(*this, IDOK), FALSE);
            break;
        }
        auto version = versionText(info.version);
        auto installed = versionText(info.installedVersion);
        ListView_SetItemText(hListControl, index, 1, version.data());
        ListView_SetItemText(hListControl, index, 2, installed.data());
        ListView_SetCheckState(hListControl, index, info.installedVersion > 0);
        ++index;
    }

    ListView_SetColumnWidth(hListControl, 0, LVSCW_AUTOSIZE_USEHEADER);
    ListView_SetColumnWidth(hListControl, 1, LVSCW_AUTOSIZE_USEHEADER);
    ListView_SetColumnWidth(hListControl, 2, LVSCW_AUTOSIZE_USEHEADER);

    SetWindowTheme(hListControl, L"Explorer", nullptr);

    SendMessage(hListControl, WM_SETREDRAW, TRUE, 0);
}

bool CCmdPluginsConfig::Execute()
{
    CPluginsConfigDlg dlg(m_pMainWindow);
    dlg.DoModal(g_hRes, IDD_PLUGINSCONFIGDLG, GetHwnd());

    return true;
}
