#include "stdafx.h"
#include "CmdCodeReview.h"
#include "MainWindow.h"
#include "../Review/Scanner.h"
#include "PathUtils.h"
#include "Theme.h"
#include <filesystem>

bool CCmdCodeReview::Execute()
{
    namespace fs = std::filesystem;
    fs::path root = GetFileTreePath();
    const bool inferProject = root.empty();
    if (root.empty() && HasActiveDocument())
        root = fs::path(GetActiveDocument().m_path).parent_path();
    if (root.empty())
    {
        MessageBoxW(GetHwnd(), L"Open a workspace folder or a saved source file.", L"Code Review", MB_OK);
        return false;
    }
    const fs::path editor = CPathUtils::GetModulePath();
    const auto helper = editor.parent_path() / L"RevPadReview.exe";
    std::wstring args = L"\"" + (root / L".").wstring() + L"\" " +
                              std::to_wstring(reinterpret_cast<UINT_PTR>(GetHwnd())) +
                              (CTheme::Instance().IsDarkTheme() ? L" dark" : L" light");
    const auto& comparison = m_pMainWindow->ReviewSession();
    if (id == cmdCodeReview && !inferProject && comparison.mode != Review::Mode::Working)
    {
        args += L" compare \"" + comparison.store.parent_path().parent_path().wstring() + L"\" " +
                std::to_wstring(static_cast<int>(comparison.mode)) + L" \"" + Wide(comparison.ref) + L"\"";
    }
    else if (id == cmdBuildProject || id == cmdRunTests || inferProject)
    {
        args += id == cmdRunTests ? L" test" : id == cmdBuildProject ? L" build" : L" review";
        if (inferProject) args += L"-file";
        if (HasActiveDocument() && !GetActiveDocument().m_path.empty())
            args += L" \"" + GetActiveDocument().m_path + L"\"";
    }
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(GetHwnd(), L"open", helper.c_str(), args.c_str(), editor.parent_path().c_str(), SW_SHOWNORMAL)) > 32)
        return true;
    MessageBoxW(GetHwnd(), L"RevPad could not start RevPadReview.exe from its installation folder.", L"Code Review", MB_ICONERROR);
    return false;
}
