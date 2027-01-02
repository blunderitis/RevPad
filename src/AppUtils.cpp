// Part of RevPad, derived from BowPad.
//
// Copyright (C) 2013-2014, 2016-2017, 2020-2021 - Stefan Kueng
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
#include <cerrno>
#include <cwchar>
#include <cwctype>
#include <limits>
#include "AppUtils.h"
#include "RevPad.h"
#include "StringUtils.h"
#include "PathUtils.h"
#include "UpdateCheck.h"
#include "OnOutOfScope.h"
#include <thread>
#include <urlmon.h>
#include <wrl/client.h>
#include "UnicodeUtils.h"
#include "SmartHandle.h"
#include "ProgressDlg.h"
#include "PropertySet.h"
#include "ResString.h"
#include "DownloadFile.h"
#include "version.h"

#include <memory>
#include <time.h>
#include <ctime>
#include <fstream>
#include <DbgHelp.h>

#pragma warning(push)
#pragma warning(disable : 4458) // declaration of 'xxx' hides class member
#include <gdiplus.h>
#pragma warning(pop)

#pragma comment(lib, "Urlmon.lib")
#pragma comment(lib, "Shell32.lib")
#pragma comment(lib, "DbgHelp.lib")

CAppUtils::CAppUtils()
{
}


CAppUtils::~CAppUtils()
{
}

std::wstring CAppUtils::GetProgramFilesX86Folder()
{
    std::wstring programFiles;
    PWSTR p = nullptr;
    HRESULT hr = SHGetKnownFolderPath(FOLDERID_ProgramFilesX86, 0, nullptr, &p);
    if (SUCCEEDED(hr))
    {
        programFiles = p;
        CoTaskMemFree(p);
    }
    return programFiles;
}


// A portable copy can run alongside an MSI installation.
static bool IsRevPadInstalledHere()
{
    constexpr auto key = L"Software\\RevPad";
    DWORD bytes = 0;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key, L"InstallDir", RRF_RT_REG_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS ||
        !bytes || bytes % sizeof(wchar_t)) return false;
    std::wstring directory(bytes / sizeof(wchar_t), L'\0');
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key, L"InstallDir", RRF_RT_REG_SZ, nullptr, directory.data(), &bytes) != ERROR_SUCCESS)
        return false;
    const auto* folder = directory.c_str();
    auto installed = CPathUtils::Append(folder, L"RevPad.exe");
    return _wcsicmp(installed.c_str(), CPathUtils::GetLongPathname(CPathUtils::GetModulePath()).c_str()) == 0;
}

std::wstring CAppUtils::GetDataPath(HMODULE hMod)
{
    static std::wstring dataPath;
    if (dataPath.empty())
    {
        if (!IsRevPadInstalledHere())
        {
            dataPath = CPathUtils::GetLongPathname(CPathUtils::GetModuleDir(hMod));
        }
        else
        {
            PWSTR outPath = nullptr;
            if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_CREATE, nullptr, &outPath)))
            {
                dataPath = outPath;
                CoTaskMemFree(outPath);
                auto previous = dataPath + L"\\FastPad";
                dataPath += L"\\RevPad";
                // Keep using an existing installed profile across the rename.
                if (!PathIsDirectoryW(dataPath.c_str()) && PathIsDirectoryW(previous.c_str()))
                    dataPath = previous;
                dataPath = CPathUtils::GetLongPathname(dataPath);
                CreateDirectory(dataPath.c_str(), nullptr);
            }
        }
    }
    return dataPath;
}

std::wstring CAppUtils::GetLanguagePackPath(const std::wstring& locale)
{
    const auto directory = GetDataPath();
    const auto filename = directory + L"\\RevPad_" + locale + L".lang";
    if (HasSameMajorVersion(filename))
        return filename;

    const auto fastPad = directory + L"\\FastPad_" + locale + L".lang";
    if (HasSameMajorVersion(fastPad))
        return fastPad;

    // Earlier releases used the upstream filenames.
    const auto previous = directory + L"\\BowPad_" + locale + L".lang";
    return HasSameMajorVersion(previous) ? previous : filename;
}

std::wstring CAppUtils::GetSessionID()
{
    std::wstring t;
    CAutoGeneralHandle token;
    BOOL result = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, token.GetPointer());
    if(result)
    {
        DWORD len = 0;
        GetTokenInformation(token, TokenStatistics, nullptr, 0, &len);
        if (len >= sizeof (TOKEN_STATISTICS))
        {
            auto data = std::make_unique<BYTE[]>(len);
            GetTokenInformation(token, TokenStatistics, data.get(), len, &len);
            LUID uid = reinterpret_cast<PTOKEN_STATISTICS>(data.get())->AuthenticationId;
            t        = CStringUtils::Format(L"-%08x%08x", uid.HighPart, uid.LowPart);
        }
    }
    return t;
}

bool CAppUtils::IsUpdateCheckDue()
{
    const auto& settings = CIniSettings::Instance();
    if (settings.GetInt64(L"updatecheck", L"auto", TRUE) == FALSE)
        return false;
    time_t last = settings.GetInt64(L"updatecheck", L"last", 0);
    double days = std::difftime(time(nullptr), last) / (60 * 60 * 24);
    return days >= 7.0 && IsRevPadInstalledHere();
}

namespace
{
std::optional<Updates::Package> fetchUpdate()
{
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return {};
    OnOutOfScope(CoUninitialize());
    constexpr auto url = L"https://github.com/blunderitis/RevPad/releases/latest/download/version.txt";
    Microsoft::WRL::ComPtr<IStream> stream;
    if (FAILED(URLOpenBlockingStreamW(nullptr, url, stream.GetAddressOf(), 0, nullptr)) || !stream) return {};
    char bytes[8193];
    ULONG used = 0;
    while (used < sizeof(bytes))
    {
        ULONG count = 0;
        if (FAILED(stream->Read(bytes + used, static_cast<ULONG>(sizeof(bytes)) - used, &count))) return {};
        if (!count) break;
        used += count;
    }
#if defined(_M_ARM64)
    constexpr size_t architecture = 2;
#elif defined(_WIN64)
    constexpr size_t architecture = 0;
#else
    constexpr size_t architecture = 1;
#endif
    return Updates::parse({bytes, used}, architecture);
}
}

bool UpdateCheck::start(HWND window, bool manual)
{
    if (result.valid() || (!manual && !CAppUtils::IsUpdateCheckDue())) return false;
    if (!SetTimer(window, timer, 150, nullptr)) return false;
    try
    {
        std::packaged_task<std::optional<Updates::Package>()> download(fetchUpdate);
        auto pending = download.get_future();
        std::thread(std::move(download)).detach();
        result = std::move(pending);
        requested = manual;
        return true;
    }
    catch (const std::exception&)
    {
        KillTimer(window, timer);
        return false;
    }
}

void UpdateCheck::poll(HWND window)
{
    if (!result.valid() || result.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    KillTimer(window, timer);
    std::optional<Updates::Package> update;
    try
    {
        update = result.get();
    }
    catch (const std::exception&)
    {
        // Treat worker failures like a failed download.
    }
    if (requested)
        EnableWindow(GetDlgItem(window, IDC_UPDATECHECK), TRUE);
    else if (!CAppUtils::IsUpdateCheckDue())
        return; // A manual check completed or automatic checks were disabled.
    if (!update)
    {
        if (requested) MessageBoxW(window, L"Could not check for updates.", L"RevPad", MB_ICONWARNING);
        return;
    }
    CIniSettings::Instance().SetInt64(L"updatecheck", L"last", time(nullptr));
    if (update->version > Updates::Version{BP_VERMAJOR, BP_VERMINOR, BP_VERMICRO, BP_VERBUILD})
        CAppUtils::ShowUpdateAvailableDialog(window, *update);
    else if (requested)
    {
        ResString noUpdate(g_hRes, IDS_NOUPDATES);
        MessageBoxW(window, noUpdate, L"RevPad", MB_ICONINFORMATION);
    }
}

HRESULT CALLBACK CAppUtils::TDLinkClickCallback(HWND hWnd, UINT uNotification, WPARAM /*wParam*/, LPARAM lParam, LONG_PTR /*dwRefData*/)
{
    switch (uNotification)
    {
    case TDN_HYPERLINK_CLICKED:
        ShellExecute(hWnd, L"open", reinterpret_cast<LPCWSTR>(lParam), nullptr, nullptr, SW_SHOW);
        break;
    }

    return S_OK;
}

bool CAppUtils::DownloadUpdate(HWND hWnd, bool bInstall, const Updates::Package& update)
{
    const auto url = CUnicodeUtils::StdGetUnicode(update.url);
    const auto filename = CUnicodeUtils::StdGetUnicode(update.filename);
    PWSTR downloadPath = nullptr;
    HRESULT hr = SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &downloadPath);
    if (SUCCEEDED(hr))
    {
        std::wstring sDownloadFile = downloadPath;
        CoTaskMemFree(downloadPath);
        sDownloadFile += L"\\";
        sDownloadFile += filename;

        CProgressDlg progDlg;
        progDlg.SetTitle(L"RevPad Update");
        progDlg.SetLine(1, L"Downloading RevPad Update...");
        progDlg.ResetTimer();
        progDlg.SetTime();
        progDlg.ShowModal(hWnd);

        CDownloadFile fileDownloader(L"RevPad", &progDlg);

        if (fileDownloader.DownloadFile(url, sDownloadFile))
        {
            progDlg.Stop();
            if (bInstall)
            {
                ::SendMessage(hWnd, WM_CLOSE, 0, 0);
                if (!IsWindow(hWnd))
                    ::ShellExecute(nullptr, L"open", sDownloadFile.c_str(), nullptr, nullptr, SW_SHOW);
            }
            else
            {
                // open explorer with the downloaded file selected
                PCIDLIST_ABSOLUTE __unaligned pidl = ILCreateFromPath(sDownloadFile.c_str());
                if (pidl)
                {
                    SHOpenFolderAndSelectItems(pidl,0,nullptr,0);
                    CoTaskMemFree(static_cast<LPVOID>(const_cast<PIDLIST_ABSOLUTE>(pidl)));
                }

            }
        }
    }

    return SUCCEEDED(hr);
}

bool CAppUtils::ShowUpdateAvailableDialog(HWND hWnd, const Updates::Package& update)
{
    TASKDIALOGCONFIG tdc = { sizeof(TASKDIALOGCONFIG) };
    int nClickedBtn;
    BOOL bCheckboxChecked;
    TASKDIALOG_BUTTON aCustomButtons[] =
    {
        { 1000, MAKEINTRESOURCE(IDS_UPDATEAVAILABLE_DOWNLOAD_INSTALL_BTN_TEXT) },
        { 1001, MAKEINTRESOURCE(IDS_UPDATEAVAILABLE_DOWNLOAD_BTN_TEXT) },
        { 1002, MAKEINTRESOURCE(IDS_UPDATEAVAILABLE_DONT_DOWNLOAD_BTN_TEXT) }
    };

    tdc.hwndParent = hWnd;
    tdc.hInstance = g_hRes;
    tdc.dwFlags = TDF_USE_COMMAND_LINKS | TDF_ENABLE_HYPERLINKS | TDF_POSITION_RELATIVE_TO_WINDOW | TDF_SIZE_TO_CONTENT | TDF_ALLOW_DIALOG_CANCELLATION;
    tdc.pButtons = aCustomButtons;
    tdc.cButtons = _countof(aCustomButtons);
    tdc.pszWindowTitle = MAKEINTRESOURCE(IDS_UPDATEAVAILABLE_TASKDLG_TITLE);
    tdc.pszMainIcon = MAKEINTRESOURCE(IDI_BOWPAD);
    tdc.pszMainInstruction = MAKEINTRESOURCE(IDS_UPDATEAVAILABLE_TASKDLG_HEADER);
    tdc.nDefaultButton = 1002;
    tdc.pszVerificationText = MAKEINTRESOURCE(IDS_UPDATEAVAILABLE_TASKDLG_CHKBOX_TEXT);
    tdc.pszFooter = MAKEINTRESOURCE(IDS_UPDATEAVAILABLE_TASKDLG_FOOTER);
    tdc.pszFooterIcon =  TD_INFORMATION_ICON;
    tdc.pfCallback = CAppUtils::TDLinkClickCallback;

    HRESULT hr = TaskDialogIndirect(&tdc, &nClickedBtn, nullptr, &bCheckboxChecked);
    if (SUCCEEDED(hr))
    {
        if ((nClickedBtn == 1000)||(nClickedBtn == 1001))
        {
            CAppUtils::DownloadUpdate(hWnd, nClickedBtn==1000, update);
        }
        if (bCheckboxChecked)
            CIniSettings::Instance().SetInt64(L"updatecheck", L"auto", FALSE);
        return true;
    }
    return false;
}

bool CAppUtils::HasSameMajorVersion( const std::wstring& path )
{
    std::wstring sVer = CPathUtils::GetVersionFromFile(path);
    // cut off the build version
    if (auto dot = sVer.rfind(L'.'); dot != sVer.npos)
        sVer.resize(dot);
    // The distributed, resource-only language packs are pinned to 1.5.0.
    std::wstring appVersion = TEXT(STRPRODUCTVER);
    if (auto dot = appVersion.rfind(L'.'); dot != appVersion.npos)
        appVersion.resize(dot);
    if (sVer == appVersion || sVer == L"1.5.0" || sVer == L"2.9.6")
    {
        // ensure the bitness matches as well
        CAutoFile hFile = CreateFile(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hFile)
        {
            CAutoFile hFileMapping = CreateFileMapping(hFile, nullptr, PAGE_READONLY, 0, 0, nullptr);
            if (hFileMapping)
            {
                void* imagePtr = MapViewOfFile(hFileMapping, FILE_MAP_READ, 0, 0, 0);
                if (imagePtr)
                {
                    PIMAGE_NT_HEADERS headersPtr = ImageNtHeader(imagePtr);
                    const auto machine = headersPtr ? headersPtr->FileHeader.Machine : IMAGE_FILE_MACHINE_UNKNOWN;
                    UnmapViewOfFile(imagePtr);
#if defined(_M_ARM64)
                    return machine == IMAGE_FILE_MACHINE_ARM64;
#elif defined(_WIN64)
                    return machine == IMAGE_FILE_MACHINE_AMD64;
#else
                    return machine == IMAGE_FILE_MACHINE_I386;
#endif
                }
            }
        }
    }
    return false;
}

bool CAppUtils::FailedShowMessage(HRESULT hr)
{
    if (FAILED(hr))
    {
        _com_error err(hr);
        if (CIniSettings::Instance().GetInt64(L"Debug", L"usemessagebox", 0))
        {
            MessageBox(nullptr, L"RevPad", err.ErrorMessage(), MB_ICONERROR);
        }
        else
        {
            CTraceToOutputDebugString::Instance()(L"BowPad : ");
            CTraceToOutputDebugString::Instance()(err.ErrorMessage());
            CTraceToOutputDebugString::Instance()(L"\n");
        }
        return true;
    }
    return false;
}

HRESULT CAppUtils::AddStringItem(IUICollectionPtr& collection, LPCWSTR text, int cat, IUIImagePtr pImg)
{
    CPropertySet* pItem=nullptr;
    HRESULT       hr = CPropertySet::CreateInstance(&pItem);
    if (FailedShowMessage(hr))
        return hr;
    pItem->InitializeItemProperties(pImg, text, cat);

    // Add the newly-created property set to the collection supplied by the framework.
    hr = collection->Add(pItem);
    FailedShowMessage(hr);
    pItem->Release();
    return hr;
}

HRESULT CAppUtils::AddCommandItem(IUICollectionPtr& collection, int cat, int commandId, UI_COMMANDTYPE commandType)
{
    CPropertySet* pItem=nullptr;
    HRESULT       hr = CPropertySet::CreateInstance(&pItem);
    if (FailedShowMessage(hr))
        return hr;

    pItem->InitializeCommandProperties(cat, commandId, commandType);

    // Add the newly-created property set to the collection supplied by the framework.
    hr = collection->Add(pItem);
    FailedShowMessage(hr);
    pItem->Release();
    return hr;
}

HRESULT CAppUtils::AddCategory(IUICollectionPtr& coll, int catId, int catNameResId)
{
    // TODO! Use a RAII type to manage life time of the category objects.
    // Note Categories appear in the list in the order of their creation.
    CPropertySet* cat=nullptr;
    HRESULT hr = CPropertySet::CreateInstance(&cat);
    if (CAppUtils::FailedShowMessage(hr))
        return hr;

    ResString catName(g_hRes, catNameResId);
    cat->InitializeCategoryProperties(catName, catId);
    hr = coll->Add(cat);
    cat->Release();
    return hr;
}

HRESULT CAppUtils::AddResStringItem(IUICollectionPtr& collection, int resId, int cat, IUIImagePtr pImg)
{
    ResString rs(g_hRes, resId);
    return AddStringItem(collection, rs, cat, pImg);
}

bool CAppUtils::ShowDropDownList(HWND hWnd, LPCWSTR ctrlName)
{
    // open the dropdown gallery using windows automation
    IUIAutomationPtr pAutomation;
     HRESULT hr = CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IUIAutomation), reinterpret_cast<void**>(&pAutomation));
    if (CAppUtils::FailedShowMessage(hr))
        return false;
    // get the top element of this app window
    IUIAutomationElementPtr pParent;
    hr = pAutomation->ElementFromHandle(hWnd, &pParent);
    if (CAppUtils::FailedShowMessage(hr))
        return false;
    // set up conditions to find the control
    // first condition is the name
    // second condition is the accessibility role id, which is 0x38 for a dropdown control
    // the second condition is required since there's also a normal button with the same name:
    // the default button of the dropdown gallery
    IUIAutomationConditionPtr pCondition;
    VARIANT varProp;
    varProp.vt = VT_BSTR;
    varProp.bstrVal = SysAllocString(ctrlName);
    hr = pAutomation->CreatePropertyCondition(UIA_NamePropertyId, varProp, &pCondition);
    if (CAppUtils::FailedShowMessage(hr))
        return false;
    varProp.vt = VT_INT;
    varProp.intVal = 0x38;
    IUIAutomationConditionPtr pCondition2;
    hr = pAutomation->CreatePropertyCondition(UIA_LegacyIAccessibleRolePropertyId, varProp, &pCondition2);
    if (CAppUtils::FailedShowMessage(hr))
        return false;
    // both conditions must be true
    IUIAutomationConditionPtr pCondition3;
    hr = pAutomation->CreateAndCondition(pCondition, pCondition2, &pCondition3);
    if (CAppUtils::FailedShowMessage(hr))
        return false;
    // now try to find the control
    IUIAutomationElementPtr pFound;
    hr = pParent->FindFirst(TreeScope_Descendants, pCondition3, &pFound);
    if (CAppUtils::FailedShowMessage(hr))
        return false;
    if (!pFound)
        return false;

    // the invoke pattern of the control so we can invoke it
    IUIAutomationInvokePatternPtr pInvoke;
    hr = pFound->GetCurrentPatternAs(UIA_InvokePatternId, __uuidof(IUIAutomationInvokePattern),
        reinterpret_cast<void**>(&pInvoke));
    if (CAppUtils::FailedShowMessage(hr))
        return false;
    // finally, invoke the command which drops down the gallery
    pInvoke->Invoke();
    pFound->SetFocus();
    return true;
}

HRESULT CAppUtils::CreateImage(LPCWSTR resName, IUIImagePtr& pOutImg, int width/* = 0*/, int height/* = 0*/)
{
    pOutImg = nullptr;
    // Create an IUIImage from a resource id.
    IUIImagePtr           pImg;
    IUIImageFromBitmapPtr pifbFactory;
    HRESULT               hr = CoCreateInstance(CLSID_UIRibbonImageFromBitmapFactory, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pifbFactory));
    if (SUCCEEDED(hr))
    {
        // Load the bitmap from the resource file.
        auto hbm = static_cast<HBITMAP>(LoadImage(GetModuleHandle(nullptr), resName, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION));
        if (hbm)
        {
            // Use the factory implemented by the framework to produce an IUIImage.
            hr = pifbFactory->CreateImage(hbm, UI_OWNERSHIP_TRANSFER, &pImg);
            if (FAILED(hr))
            {
                DeleteObject(hbm);
                pImg = nullptr;
            }
            else
            {
                pOutImg = pImg;
            }
        }
        else
        {
            hr = E_FAIL;
            // before giving up, try loading the image resource with GDI+
            DWORD resLen = 0;
            auto resourceData = GetResourceData(L"IMAGE", LOWORD(resName), resLen);

            if (resLen)
            {
                auto hBuffer = ::GlobalAlloc(GMEM_MOVEABLE, resLen);
                if (hBuffer)
                {
                    void* pBuffer = ::GlobalLock(hBuffer);
                    if (pBuffer)
                    {
                        CopyMemory(pBuffer, resourceData, resLen);

                        IStream* pStream = nullptr;
                        if (::CreateStreamOnHGlobal(hBuffer, FALSE, &pStream) == S_OK)
                        {
                            auto pBitmap = Gdiplus::Bitmap::FromStream(pStream);
                            pStream->Release();
                            if (pBitmap)
                            {
                                if (pBitmap->GetLastStatus() == Gdiplus::Ok)
                                {
                                    if (width || height)
                                    {
                                        auto resized = new Gdiplus::Bitmap(width, height);
                                        auto g = Gdiplus::Graphics::FromImage(resized);
                                        g->SetInterpolationMode(Gdiplus::InterpolationModeNearestNeighbor);
                                        g->Clear(Gdiplus::Color::Transparent);
                                        g->DrawImage(pBitmap, Gdiplus::Rect(0, 0, width, height));
                                        delete pBitmap;
                                        pBitmap = resized;
                                    }
                                    pBitmap->GetHBITMAP(Gdiplus::Color(0xFFFFFFFF), &hbm);
                                    hr = pifbFactory->CreateImage(hbm, UI_OWNERSHIP_TRANSFER, &pImg);
                                    if (SUCCEEDED(hr))
                                        pOutImg = pImg;
                                    else
                                        ::DeleteObject(hbm);
                                }

                                delete pBitmap;
                            }
                        }
                        ::GlobalUnlock(hBuffer);
                    }
                    ::GlobalFree(hBuffer);
                }
            }
        }
    }
    return hr;
}

namespace
{
template<class Number>
bool parseNumber(const wchar_t* text, Number& result, bool emptyOk, Number fallback, int base)
{
    result = fallback;
    if (!text || !*text)
        return emptyOk;
    wchar_t* end = nullptr;
    errno = 0;
    const auto value = std::wcstoll(text, &end, base);
    if (end == text || errno == ERANGE || value < (std::numeric_limits<Number>::min)() ||
        value > (std::numeric_limits<Number>::max)())
        return false;
    while (std::iswspace(*end))
        ++end;
    if (*end)
        return false;
    result = static_cast<Number>(value);
    return true;
}
}

bool CAppUtils::TryParse(const wchar_t* s, int& result, bool emptyOk, int def, int base)
{
    return parseNumber(s, result, emptyOk, def, base);
}

bool CAppUtils::TryParse(const wchar_t* s, unsigned long& result, bool emptyOk, unsigned long def, int base)
{
    return parseNumber(s, result, emptyOk, def, base);
}

const char* CAppUtils::GetResourceData(const wchar_t * resName, int id, DWORD& resLen)
{
    resLen = 0;
    auto hResource = FindResource(nullptr, MAKEINTRESOURCE(id), resName);
    if (!hResource)
        return nullptr;
    auto hResourceLoaded = LoadResource(nullptr, hResource);
    if (!hResourceLoaded)
        return nullptr;
    auto lpResLock = static_cast<const char*>(LockResource(hResourceLoaded));
    resLen         = SizeofResource(nullptr, hResource);
    return lpResLock;
}

