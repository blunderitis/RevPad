// Part of RevPad, derived from BowPad.
//
// Copyright (C) 2021 - Stefan Kueng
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

/* BIG FAT WARNING: Do not use any functions which require the C-Runtime library
   in this custom action dll! The runtimes might not be installed yet!
*/

#include <windows.h>
#include <msi.h>
#include <memory>
#include <msiquery.h>
#include <shlwapi.h>

#include <winrt/Windows.Management.Deployment.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.ApplicationModel.h>

#pragma comment(lib, "windowsapp.lib")

using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::Management::Deployment;

BOOL APIENTRY DllMain(HANDLE /*hModule*/,
                      DWORD /*ul_reason_for_call*/,
                      LPVOID /*lpReserved*/
)
{
    return TRUE;
}

UINT __stdcall MsgBox(MSIHANDLE /*hModule*/)
{
    MessageBox(nullptr, L"CustomAction \"MsgBox\" running", L"Installer", MB_ICONINFORMATION);
    return ERROR_SUCCESS;
}

static std::unique_ptr<wchar_t[]> ReadProperty(MSIHANDLE module, const wchar_t* name)
{
    DWORD length = 0;
    wchar_t empty[] = L"";
    if (MsiGetPropertyW(module, name, empty, &length) != ERROR_MORE_DATA || !length || length == MAXDWORD)
        return {};
    ++length;
    auto value = std::make_unique<wchar_t[]>(length);
    if (MsiGetPropertyW(module, name, value.get(), &length) != ERROR_SUCCESS || !length)
        return {};
    return value;
}

UINT __stdcall RegisterSparsePackage(MSIHANDLE hModule)
{
    auto sparseExtPath = ReadProperty(hModule, L"INSTALLDIR");
    auto sparsePackageFile = ReadProperty(hModule, L"SPARSEPACKAGEFILE");
    if (!sparseExtPath || !sparsePackageFile) return ERROR_INSTALL_FAILURE;

    std::wstring sSparsePackagePath = sparseExtPath.get();
    sSparsePackagePath += L"\\";
    sSparsePackagePath += sparsePackageFile.get();

    PackageManager    manager;
    AddPackageOptions options;
    Uri               externalUri(sparseExtPath.get());
    Uri               packageUri(sSparsePackagePath.c_str());
    options.ExternalLocationUri(externalUri);
    auto deploymentOperation = manager.AddPackageByUriAsync(packageUri, options);

    auto deployResult        = deploymentOperation.get();

    if (!SUCCEEDED(deployResult.ExtendedErrorCode()))
    {
        // Deployment failed
        PMSIHANDLE   hRecord = MsiCreateRecord(0);
        std::wstring error   = L"AddPackageByUriAsync failed (Errorcode: ";
        error += std::to_wstring(deployResult.ExtendedErrorCode());
        error += L"):\n";
        error += deployResult.ErrorText();
        MsiRecordSetStringW(hRecord, 0, error.c_str());
        MsiProcessMessage(hModule, INSTALLMESSAGE_ERROR, hRecord);
    }
    return ERROR_SUCCESS;
}

UINT __stdcall UnregisterSparsePackage(MSIHANDLE hModule)
{
    auto sparsePackageName = ReadProperty(hModule, L"SPARSEPACKAGENAME");
    if (!sparsePackageName) return ERROR_INSTALL_FAILURE;

    PackageManager                                                    packageManager;
    Collections::IIterable<winrt::Windows::ApplicationModel::Package> packages;
    try
    {
        packages = packageManager.FindPackagesForUser(L"");
    }
    catch (winrt::hresult_error const& ex)
    {
        PMSIHANDLE   hRecord = MsiCreateRecord(0);
        std::wstring error   = L"FindPackagesForUser failed (Errorcode: ";
        error += std::to_wstring(ex.code().value);
        error += L"):\n";
        error += ex.message();
        MsiRecordSetStringW(hRecord, 0, error.c_str());
        MsiProcessMessage(hModule, INSTALLMESSAGE_ERROR, hRecord);
        return ERROR_INSTALL_FAILURE;
    }

    for (const auto& package : packages)
    {
        if (package.Id().Name() != sparsePackageName.get())
            continue;

        winrt::hstring fullName            = package.Id().FullName();
        auto           deploymentOperation = packageManager.RemovePackageAsync(fullName, RemovalOptions::None);
        auto           deployResult        = deploymentOperation.get();
        if (SUCCEEDED(deployResult.ExtendedErrorCode()))
            break;

        // Undeployment failed
        PMSIHANDLE   hRecord = MsiCreateRecord(0);
        std::wstring error   = L"RemovePackageAsync failed (Errorcode: ";
        error += std::to_wstring(deployResult.ExtendedErrorCode());
        error += L"):\n";
        error += deployResult.ErrorText();
        MsiRecordSetStringW(hRecord, 0, error.c_str());
        MsiProcessMessage(hModule, INSTALLMESSAGE_ERROR, hRecord);
    }

    return ERROR_SUCCESS;
}