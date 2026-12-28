// dllmain.cpp : Defines the entry point for the DLL application.
#include "stdafx.h"

#include <comutil.h>
#include <wrl/module.h>
#include <wrl/implements.h>
#include <wrl/client.h>
#include <shobjidl_core.h>
#include <wil\resource.h>
#include <shellapi.h>
#include <Shlobj.h>
#include <string>
#include <vector>
#include <sstream>
#include <algorithm>
#include <cwctype>
#include <thread>
#include <Shlwapi.h>
#include "../../ext/sktoolslib/PathUtils.h"
#include "../../ext/sktoolslib/StringUtils.h"
#include "../../ext/sktoolslib/Registry.h"

#pragma comment(lib, "Shell32.lib")
#pragma comment(lib, "comsupp.lib")

using namespace Microsoft::WRL;


HMODULE       hDll = nullptr;

BOOL APIENTRY DllMain(HMODULE hModule,
                      DWORD   ulReasonForCall,
                      LPVOID /*lpReserved*/)
{
    hDll = hModule;
    switch (ulReasonForCall)
    {
        case DLL_PROCESS_ATTACH:
            break;
        case DLL_THREAD_ATTACH:
        case DLL_THREAD_DETACH:
        case DLL_PROCESS_DETACH:
            break;
    }
    return TRUE;
}

class ExplorerCommandBase : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IExplorerCommand, IObjectWithSite>
{
public:
    virtual const wchar_t* Title(IShellItemArray* items) = 0;
    virtual EXPCMDFLAGS    Flags() { return ECF_DEFAULT; }
    virtual EXPCMDSTATE    State(_In_opt_ IShellItemArray* selection) { return ECS_ENABLED; }

    // IExplorerCommand
    IFACEMETHODIMP         GetTitle(_In_opt_ IShellItemArray* items, _Outptr_result_nullonfailure_ PWSTR* name) override
    {
        *name      = nullptr;
        auto title = wil::make_cotaskmem_string_nothrow(Title(items));
        RETURN_IF_NULL_ALLOC(title);
        *name = title.release();
        return S_OK;
    }
    IFACEMETHODIMP GetIcon(_In_opt_ IShellItemArray*, _Outptr_result_nullonfailure_ PWSTR* icon) override
    {
        *icon = nullptr;
        return E_NOTIMPL;
    }
    IFACEMETHODIMP GetToolTip(_In_opt_ IShellItemArray*, _Outptr_result_nullonfailure_ PWSTR* infoTip) override
    {
        *infoTip = nullptr;
        return E_NOTIMPL;
    }
    IFACEMETHODIMP GetCanonicalName(_Out_ GUID* guidCommandName) override
    {
        *guidCommandName = GUID_NULL;
        return S_OK;
    }
    IFACEMETHODIMP GetState(_In_opt_ IShellItemArray* selection, _In_ BOOL okToBeSlow, _Out_ EXPCMDSTATE* cmdState) override
    {
        *cmdState = State(selection);
        return S_OK;
    }
    IFACEMETHODIMP Invoke(_In_opt_ IShellItemArray* selection, _In_opt_ IBindCtx*) noexcept override
    try
    {
        HWND parent = nullptr;
        if (m_site)
        {
            ComPtr<IOleWindow> oleWindow;
            RETURN_IF_FAILED(m_site.As(&oleWindow));
            RETURN_IF_FAILED(oleWindow->GetWindow(&parent));
        }

        std::wostringstream title;
        title << Title(selection);

        if (selection)
        {
            DWORD count;
            RETURN_IF_FAILED(selection->GetCount(&count));
            title << L" (" << count << L" selected items)";
        }
        else
        {
            title << L"(no selected items)";
        }

        MessageBox(parent, title.str().c_str(), L"TestCommand", MB_OK);
        return S_OK;
    }
    CATCH_RETURN();

    IFACEMETHODIMP GetFlags(_Out_ EXPCMDFLAGS* flags) override
    {
        *flags = Flags();
        return S_OK;
    }
    IFACEMETHODIMP EnumSubCommands(_COM_Outptr_ IEnumExplorerCommand** enumCommands) override
    {
        *enumCommands = nullptr;
        return E_NOTIMPL;
    }

    // IObjectWithSite
    IFACEMETHODIMP SetSite(_In_ IUnknown* site) noexcept override
    {
        m_site = site;
        return S_OK;
    }
    IFACEMETHODIMP GetSite(_In_ REFIID riid, _COM_Outptr_ void** site) noexcept override { return m_site.CopyTo(riid, site); }

protected:
    ComPtr<IUnknown> m_site;
};

class __declspec(uuid("2369AF45-B695-4DEA-8E6B-E26BBE87962B")) RevPadExplorerCommandHandler final : public ExplorerCommandBase
{
public:
    const wchar_t* Title(IShellItemArray* items) override
    {
        bool isFile = false;
        if (items)
        {
            DWORD fileCount = 0;
            if (SUCCEEDED(items->GetCount(&fileCount)))
            {
                for (DWORD i = 0; i < fileCount; i++)
                {
                    ComPtr<IShellItem> shellItem;
                    if (FAILED(items->GetItemAt(i, &shellItem)) || !shellItem) continue;
                    DWORD attribs = 0;
                    if (FAILED(shellItem->GetAttributes(SFGAO_FOLDER, &attribs))) continue;
                    if ((attribs & SFGAO_FOLDER) == 0)
                    {
                        isFile = true;
                        break;
                    }
                }
            }
        }
        if (isFile)
            return L"Edit with RevPad";
        return L"Open Folder with RevPad";
    }

    EXPCMDSTATE State(_In_opt_ IShellItemArray* selection) override
    {
        if (m_site)
        {
            ComPtr<IOleWindow> oleWindow;
            m_site.As(&oleWindow);
            if (oleWindow)
            {
                // We don't want to show the menu on the classic context menu.
                // The classic menu provides an IOleWindow, but the main context
                // menu of the left treeview in explorer does too.
                // So we check the window class name: if it's "NamespaceTreeControl",
                // then we're dealing with the main context menu of the tree view.
                // If it's not, then we're dealing with the classic context menu
                // and there we hide this menu entry.
                HWND hWnd = nullptr;
                oleWindow->GetWindow(&hWnd);
                wchar_t szWndClassName[MAX_PATH] = {0};
                GetClassName(hWnd, szWndClassName, _countof(szWndClassName));
                if (wcscmp(szWndClassName, L"NamespaceTreeControl"))
                    return ECS_HIDDEN;
            }
        }
        if (selection)
        {
            DWORD fileCount = 0;
            RETURN_IF_FAILED(selection->GetCount(&fileCount));
            if (fileCount > 0)
                return ECS_ENABLED;
        }
        return ECS_ENABLED;
    }

    IFACEMETHODIMP GetIcon(_In_opt_ IShellItemArray*, _Outptr_result_nullonfailure_ PWSTR* icon) override
    {
        auto bpPath = CPathUtils::GetModuleDir(hDll);
        bpPath += L"\\RevPad.exe,-107";
        auto iconPath = wil::make_cotaskmem_string_nothrow(bpPath.c_str());
        RETURN_IF_NULL_ALLOC(iconPath);
        *icon = iconPath.release();
        return S_OK;
    }

    IFACEMETHODIMP Invoke(_In_opt_ IShellItemArray* selection, _In_opt_ IBindCtx* pCtx) noexcept override
    {
        try
        {
            auto bpPath = CPathUtils::GetModuleDir(hDll);
            bpPath += L"\\RevPad.exe";

            if (selection)
            {
                DWORD fileCount = 0;
                RETURN_IF_FAILED(selection->GetCount(&fileCount));
                for (DWORD i = 0; i < fileCount; i++)
                {
                    ComPtr<IShellItem> shellItem;
                    if (FAILED(selection->GetItemAt(i, &shellItem)) || !shellItem) continue;
                    LPWSTR itemName = nullptr;
                    if (FAILED(shellItem->GetDisplayName(SIGDN_FILESYSPATH, &itemName))) continue;
                    if (itemName)
                    {
                        std::wstring path = L"/path:\"";
                        path += itemName;
                        path += L"\"";
                        CoTaskMemFree(itemName);

                        // try to launch the exe with the explorer instance:
                        // this avoids that the exe is started with the identity of this dll,
                        // starting it as if it was started the normal way.
                        bool                     execSucceeded = false;
                        ComPtr<IServiceProvider> serviceProvider;
                        if (SUCCEEDED(m_site.As(&serviceProvider)))
                        {
                            ComPtr<IShellBrowser> shellBrowser;
                            if (SUCCEEDED(serviceProvider->QueryService(SID_SShellBrowser, IID_IShellBrowser, &shellBrowser)))
                            {
                                ComPtr<IShellView> shellView;
                                if (SUCCEEDED(shellBrowser->QueryActiveShellView(&shellView)))
                                {
                                    ComPtr<IDispatch> spdispView;
                                    if (SUCCEEDED(shellView->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&spdispView))))
                                    {
                                        ComPtr<IShellFolderViewDual> spFolderView;
                                        if (SUCCEEDED(spdispView.As(&spFolderView)))
                                        {
                                            ComPtr<IDispatch> spdispShell;
                                            if (SUCCEEDED(spFolderView->get_Application(&spdispShell)))
                                            {
                                                ComPtr<IShellDispatch2> spdispShell2;
                                                if (SUCCEEDED(spdispShell.As(&spdispShell2)))
                                                {
                                                    // without this, the launched app is not moved to the foreground
                                                    AllowSetForegroundWindow(ASFW_ANY);

                                                    if (SUCCEEDED(spdispShell2->ShellExecute(_bstr_t{bpPath.c_str()},
                                                                                             _variant_t{path.c_str()},
                                                                                             _variant_t{L""},
                                                                                             _variant_t{L"open"},
                                                                                             _variant_t{SW_NORMAL})))
                                                    {
                                                        execSucceeded = true;
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        if (!execSucceeded)
                        {
                            // just in case the shell execute with explorer failed
                            SHELLEXECUTEINFO shExecInfo = {sizeof(SHELLEXECUTEINFO)};

                            shExecInfo.hwnd             = nullptr;
                            shExecInfo.lpVerb           = L"open";
                            shExecInfo.lpFile           = bpPath.c_str();
                            shExecInfo.lpParameters     = path.c_str();
                            shExecInfo.nShow            = SW_NORMAL;
                            ShellExecuteEx(&shExecInfo);
                        }
                    }
                }
            }

            return S_OK;
        }
        CATCH_RETURN();
    }
};

CoCreatableClass(RevPadExplorerCommandHandler);

CoCreatableClassWrlCreatorMapInclude(RevPadExplorerCommandHandler);

STDAPI DllGetActivationFactory(_In_ HSTRING activatableClassId, _COM_Outptr_ IActivationFactory** factory)
{
    return Module<ModuleType::InProc>::GetModule().GetActivationFactory(activatableClassId, factory);
}

STDAPI DllCanUnloadNow()
{
    return Module<InProc>::GetModule().GetObjectCount() == 0 ? S_OK : S_FALSE;
}

STDAPI DllGetClassObject(_In_ REFCLSID rclsid, _In_ REFIID riid, _COM_Outptr_ void** instance)
{
    return Module<InProc>::GetModule().GetClassObject(rclsid, riid, instance);
}
