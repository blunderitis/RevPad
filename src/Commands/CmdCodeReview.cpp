#include "stdafx.h"
#include "CmdCodeReview.h"
#include "MainWindow.h"
#include "../Review/Scanner.h"
#include "../Review/Editor.h"
#include "PathUtils.h"
#include "Theme.h"
#include <filesystem>

bool CCmdCodeReview::Execute()
{
    namespace fs = std::filesystem;
    if (HasActiveDocument() && GetActiveDocument().GetLanguage() == "Scheme")
    {
        m_pMainWindow->SchemeCommand(id);
        return true;
    }
    fs::path root = GetFileTreePath();
    const bool inferProject = root.empty();
    if (root.empty() && HasActiveDocument())
        root = fs::path(GetActiveDocument().m_path).parent_path();
    if (root.empty())
    {
        MessageBoxW(GetHwnd(), L"Open a workspace folder or a saved source file.", L"Code Review", MB_OK);
        return false;
    }
    std::string testName;
    if (id == cmdRunTestAtCaret)
    {
        if (HasActiveDocument() && !GetActiveDocument().m_bIsDirty)
            testName = Review::testAtCaret(Scintilla(), GetActiveDocument().m_path);
        if (testName.empty())
        {
            MessageBoxW(GetHwnd(), L"Save the file and place the caret inside a Rust or Go test.", L"Run Test at Caret", MB_OK);
            return false;
        }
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
    else if (id == cmdBuildProject || id == cmdRunTests || !testName.empty() || inferProject)
    {
        args += id == cmdRunTests || !testName.empty() ? L" test" : id == cmdBuildProject ? L" build" : L" review";
        if (inferProject) args += L"-file";
        if (HasActiveDocument() && !GetActiveDocument().m_path.empty())
            args += L" \"" + GetActiveDocument().m_path + L"\"";
        if (!testName.empty()) args += L" " + Wide(testName);
    }
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(GetHwnd(), L"open", helper.c_str(), args.c_str(), editor.parent_path().c_str(), SW_SHOWNORMAL)) > 32)
        return true;
    MessageBoxW(GetHwnd(), L"RevPad could not start RevPadReview.exe from its installation folder.", L"Code Review", MB_ICONERROR);
    return false;
}
