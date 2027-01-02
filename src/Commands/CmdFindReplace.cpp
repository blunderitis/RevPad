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

static std::string                      g_findString;
std::string                             g_sHighlightString;
std::array<std::string, 4>              g_sCustomHighlightStrings;
std::array<std::string, 4>              g_sLastCustomHighlightStrings;
static Scintilla::FindOption            g_searchFlags       = Scintilla::FindOption::None;
sptr_t                                  g_searchMarkerCount = 0;
static std::string                      g_lastSelText;
static Scintilla::FindOption            g_lastSearchFlags  = Scintilla::FindOption::None;
static bool                             g_highlightMatches = true;

static std::unique_ptr<CFindReplaceDlg> g_pFindReplaceDlg;

namespace
{
std::vector<std::wstring> searchPatterns(const std::wstring& patterns)
{
    std::wistringstream input(patterns);
    std::vector<std::wstring> result;
    std::wstring pattern;
    while (std::getline(input, pattern, L';'))
    {
        CStringUtils::trim(pattern);
        if (!pattern.empty())
            result.push_back(std::move(pattern));
    }
    return result;
}

std::wstring GetHomeFolder()
{
    const auto count = GetEnvironmentVariableW(L"USERPROFILE", nullptr, 0);
    if (!count) return {};
    std::wstring folder(count, L'\0');
    const auto used = GetEnvironmentVariableW(L"USERPROFILE", folder.data(), count);
    if (!used || used >= count) return {};
    folder.resize(used);
    return folder;
}

}; // unnamed namespace

void adjustFindString(Scintilla::FindOption searchFlags)
{
    if ((searchFlags & Scintilla::FindOption::RegExp) != Scintilla::FindOption::None)
    {
        g_findString = Search::windowsPattern(g_findString);
        if (g_findString.ends_with('$') && !g_findString.ends_with("\\$"))
        {
            // the MSVC regex engine when set to ECMAScript only matches range ends with $
            // so replace it with ($|\n|\r\n|\n\r)
            // note: this can be removed once std::regex_constants::syntax_option_type::multiline
            // is implemented!
            g_findString.pop_back();
            g_findString += "(?=$|\\n|\\r\\n|\\n\\r)";
        }
    }
}

CFindReplaceDlg::CFindReplaceDlg(void* obj)
    : CBPBaseDialog()
    , ICommand(obj)
    , m_searchWnd(g_hRes)
{
    const auto limit = CIniSettings::Instance().GetInt64(L"searchreplace", L"maxsearchresults", MAX_SEARCHRESULTS);
    m_maxSearchResults = limit > 0 && limit <= INT_MAX ? static_cast<size_t>(limit) : MAX_SEARCHRESULTS;
}

std::wstring CFindReplaceDlg::GetCurrentDocumentFolder() const
{
    std::wstring currentDocFolder;
    if (this->HasActiveDocument())
    {
        const auto& doc = this->GetActiveDocument();
        if (!doc.m_path.empty())
        {
            currentDocFolder = CPathUtils::GetParentDirectory(doc.m_path);
            if (currentDocFolder.empty())
                currentDocFolder = doc.m_path;
        }
    }
    return currentDocFolder;
}

void CFindReplaceDlg::UpdateMatchCount(bool finished)
{
    ResString rInfo(g_hRes, IDS_FINDRESULT_COUNT);
    auto      sInfo = CStringUtils::Format(rInfo, static_cast<int>(m_searchResults.size()));
    if (!finished) // Indicate more results might come.
        sInfo += L"...";
    SetDlgItemText(*this, IDC_SEARCHINFO, sInfo.c_str());
}

void CFindReplaceDlg::HandleButtonDropDown(const NMBCDROPDOWN* pDropDown)
{
    // Get screen coordinates of the button.
    POINT pt{};
    pt.x = pDropDown->rcButton.left;
    pt.y = pDropDown->rcButton.bottom;
    ClientToScreen(pDropDown->hdr.hwndFrom, &pt);
    // Create a menu and add items.
    HMENU hSplitMenu = CreatePopupMenu();
    if (!hSplitMenu)
        return;
    OnOutOfScope(
        DestroyMenu(hSplitMenu););
    if (pDropDown->hdr.hwndFrom == GetDlgItem(*this, IDC_FINDBTN))
    {
        ResString sFindAll(g_hRes, IDS_FINDALL);
        ResString sFindAllInTabs(g_hRes, IDS_FINDALLINTABS);
        ResString findAllInDir(g_hRes, IDS_FINDALLINDIR);
        AppendMenu(hSplitMenu, MF_STRING, IDC_FINDALL, sFindAll);
        AppendMenu(hSplitMenu, MF_STRING, IDC_FINDALLINTABS, sFindAllInTabs);
        AppendMenu(hSplitMenu, MF_STRING, IDC_FINDALLINDIR, findAllInDir);
    }
    else if (pDropDown->hdr.hwndFrom == GetDlgItem(*this, IDC_REPLACEALLBTN))
    {
        auto   selStart  = Scintilla().SelectionStart();
        auto   selEnd    = Scintilla().SelectionEnd();
        auto   lineStart = Scintilla().LineFromPosition(selStart);
        auto   lineEnd   = Scintilla().LineFromPosition(selEnd);

        sptr_t wrapCount = 1;
        if (lineStart == lineEnd)
            wrapCount = Scintilla().WrapCount(lineStart);
        bool      bReplaceOnlyInSelection = (lineStart != lineEnd) || ((wrapCount > 1) && (selEnd - selStart > 20));

        ResString sReplaceAll(g_hRes, IDS_REPLACEALL);
        ResString sReplaceAllInSelection(g_hRes, IDS_REPLACEALLINSELECTION);
        AppendMenu(hSplitMenu, MF_STRING, IDC_REPLACEALLBTN,
                   bReplaceOnlyInSelection ? sReplaceAllInSelection : sReplaceAll);

        ResString sReplaceAllInTabs(g_hRes, IDS_REPLACEALLINTABS);
        AppendMenu(hSplitMenu, MF_STRING, IDC_REPLACEALLINTABSBTN, sReplaceAllInTabs);
    }
    // Display the menu.
    TrackPopupMenu(hSplitMenu, TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, 0, *this, nullptr);
}

// The suggestion mechanism is a *basic* means to *quickly* assist
// completing simple file names that are just a bit long to type/remember.
// It's useful for simple folder structures that can be searched fast
// but it will not find file names in deep folder structures that can't
// be searched quickly. For those the user is expected to just type
// as much of the name as they know and use * wildcard for the rest and
// then press enter to let the normal search process find the file exactly.
// It does not support lists or wildcards.
// This routine somewhat mimics what the find files logic does.
// We don't suggest things the user likely does not want as that
// can easily get in the way of suggestions the user may want.
// e.g. The user would likely prefer RevPad.cpp over RevPad.exe.
// We try to find the shortest filename match in the time given
// as the longest match will be found later if the user keeps typing.
// If a longer match was accepted as soon as it was found we'd never
// offer shorter suggestions and they'd appear to be non-existent.

std::wstring CFindReplaceDlg::OfferFileSuggestion(
    const std::wstring& searchFolder, bool searchSubFolders,
    const std::wstring& currentValue) const
{
    std::wstring suggestedFilename;
    // Don't even attempt to hit storage with wildcard or lists.
    if (currentValue.find_first_of(L";*?") != std::wstring::npos)
        return suggestedFilename; // Should be empty.

    constexpr auto maxSearchTime = std::chrono::milliseconds(200);
    CDirFileEnum   enumerator(searchFolder);
    bool           bIsDir = false;
    std::wstring   path;
    std::wstring   filename;
    bool           searchSubFoldersFlag = searchSubFolders;
    auto           startTime            = std::chrono::steady_clock::now();
    while (enumerator.NextFile(path, &bIsDir, searchSubFoldersFlag))
    {
        // See this functions block comments for details of what's happening here.
        auto elapsedPeriod = std::chrono::steady_clock::now() - startTime;
        if (elapsedPeriod > maxSearchTime)
            break;
        if (bIsDir)
        {
            searchSubFoldersFlag = IsExcludedFolder(path) ? false : searchSubFolders;
            continue;
        }
        if (IsExcludedFile(path))
            continue;
        filename = CPathUtils::GetFileName(path);
        if (_wcsnicmp(filename.c_str(), currentValue.c_str(), currentValue.size()) == 0)
        {
            if (suggestedFilename.empty() ||
                filename.length() < suggestedFilename.length())
                suggestedFilename = filename;
        }
    }
    return suggestedFilename;
}

LRESULT CFindReplaceDlg::DlgFunc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_SHOWWINDOW:
            m_open = wParam != FALSE;
            break;
        case WM_DESTROY:
            OnClose();
            CTheme::Instance().RemoveRegisteredCallback(m_themeCallbackId);
            SaveSettings();
            break;
        case WM_INITDIALOG:
            DoInitDialog(hwndDlg);
            break;
        case WM_CTLCOLORSTATIC:
            if (GetDlgCtrlID(reinterpret_cast<HWND>(lParam)) == IDC_SEARCHINFO)
            {
                SetTextColor(reinterpret_cast<HDC>(wParam), RGB(0, 128, 0));
                SetBkMode(reinterpret_cast<HDC>(wParam), TRANSPARENT);
                return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
            }
            break;
        case WM_ENTERSIZEMOVE:
        {
            RECT resultsRect{};
            GetClientRect(*this, &resultsRect);
            m_resultsWidthBefore = resultsRect.right - resultsRect.left;
            break;
        }
        case WM_EXITSIZEMOVE:
        {
            RECT resultsRect{};
            GetClientRect(*this, &resultsRect);
            int  resultsWidthNow = resultsRect.right - resultsRect.left;
            int  difference      = resultsWidthNow - m_resultsWidthBefore;

            HWND hListControl    = GetDlgItem(*this, IDC_FINDRESULTS);
            int  columnWidth     = ListView_GetColumnWidth(hListControl, 2); // Line Text column.
            int  newColumnWidth  = columnWidth + difference;
            auto currentWidth    = ListView_GetColumnWidth(hListControl, 2);
            if (currentWidth < newColumnWidth)
                ListView_SetColumnWidth(hListControl, 2, newColumnWidth);
            break;
        }
        case WM_SIZE:
        {
            int newWidth  = LOWORD(lParam);
            int newHeight = HIWORD(lParam);
            m_resizer.DoResize(newWidth, newHeight);
            break;
        }
        case WM_GETMINMAXINFO:
            if (!m_freeResize)
            {
                MINMAXINFO* mmi       = reinterpret_cast<MINMAXINFO*>(lParam);
                mmi->ptMinTrackSize.x = m_resizer.GetDlgRectScreen()->right;
                mmi->ptMinTrackSize.y = m_resizer.GetDlgRectScreen()->bottom;
                return 0;
            }
            break;
        case WM_COMMAND:
            return DoCommand(LOWORD(wParam), HIWORD(wParam));
        case WM_TIMER:
            if (wParam == TIMER_SEARCHRESULTS)
            {
                KillTimer(*this, TIMER_SEARCHRESULTS);
                OnSearchResultsReady();
            }
            else if (wParam == TIMER_INFOSTRING)
            {
                KillTimer(*this, TIMER_INFOSTRING);
                Clear(IDC_SEARCHINFO);
            }
            break;
        case WM_THREADRESULTREADY:
            OnSearchResultsReady();
            break;
        case WM_NOTIFY:
            switch (wParam)
            {
                case IDC_FINDRESULTS:
                    return DoListNotify(reinterpret_cast<LPNMITEMACTIVATE>(lParam));
                case IDC_FINDBTN:
                case IDC_FINDALLINDIR:
                case IDC_REPLACEALLBTN:
                    switch (reinterpret_cast<LPNMHDR>(lParam)->code)
                    {
                        case BCN_DROPDOWN:
                        {
                            const NMBCDROPDOWN* pDropDown = reinterpret_cast<NMBCDROPDOWN*>(lParam);
                            HandleButtonDropDown(pDropDown);
                            return TRUE;
                        }
                        default:
                            break;
                    }
                    break;
                case IDC_REGEXHELP:
                    switch (reinterpret_cast<LPNMHDR>(lParam)->code)
                    {
                        case NM_CLICK:
                        case NM_RETURN:
                        {
                            bool bFirtTime = false;
                            if (m_regexHelpDialog == nullptr)
                            {
                                m_regexHelpDialog = std::make_unique<CInfoRtfDialog>();
                                bFirtTime         = true;
                            }
                            m_regexHelpDialog->ShowModeless(g_hInst, *this, "grepWin help", IDR_REGEXHELPRTF, L"RTF", IDI_BOWPAD, 400, 400);
                            if (bFirtTime)
                            {
                                RECT rcFind{};
                                GetWindowRect(*this, &rcFind);
                                RECT rcHelp;
                                GetWindowRect(*m_regexHelpDialog, &rcHelp);
                                SetWindowPos(*m_regexHelpDialog, nullptr, rcFind.left - (rcHelp.right - rcHelp.left), rcFind.top, 0, 0, SWP_NOSIZE);
                            }
                        }
                        break;
                        default:
                            break;
                    }
                    break;
                default:
                    break;
            }
            break;
        default:
            break;
    }
    return FALSE;
}

void CFindReplaceDlg::InitSizing()
{
    HWND hwndDlg = *this;
    AdjustControlSize(IDC_MATCHWORD);
    AdjustControlSize(IDC_MATCHCASE);
    AdjustControlSize(IDC_MATCHREGEX);
    AdjustControlSize(IDC_FUNCTIONS);
    RECT rc{};
    GetClientRect(GetDlgItem(*this, IDC_MATCHREGEX), &rc);
    MapWindowRect(GetDlgItem(*this, IDC_MATCHREGEX), *this, &rc);
    SetWindowPos(GetDlgItem(*this, IDC_REGEXHELP), nullptr, rc.right + 2, rc.top, 0, 0, SWP_NOSIZE);
    m_resizer.Init(hwndDlg);
    m_resizer.UseSizeGrip(!CTheme::Instance().IsDarkTheme());
    m_resizer.AddControl(hwndDlg, IDC_SEARCHFORLABEL, RESIZER_TOPLEFT);
    m_resizer.AddControl(hwndDlg, IDC_REPLACEWITHLABEL, RESIZER_TOPLEFT);
    m_resizer.AddControl(hwndDlg, IDC_SEARCHCOMBO, RESIZER_TOPLEFTRIGHT);
    m_resizer.AddControl(hwndDlg, IDC_REPLACECOMBO, RESIZER_TOPLEFTRIGHT);
    m_resizer.AddControl(hwndDlg, IDC_MATCHWORD, RESIZER_TOPLEFT);
    m_resizer.AddControl(hwndDlg, IDC_MATCHCASE, RESIZER_TOPLEFT);
    m_resizer.AddControl(hwndDlg, IDC_MATCHREGEX, RESIZER_TOPLEFT);
    m_resizer.AddControl(hwndDlg, IDC_REGEXHELP, RESIZER_TOPLEFT);
    m_resizer.AddControl(hwndDlg, IDC_FUNCTIONS, RESIZER_TOPLEFT);
    m_resizer.AddControl(hwndDlg, IDC_HIGHLIGHT, RESIZER_TOPLEFT);
    m_resizer.AddControl(hwndDlg, IDC_SEARCHSUBFOLDERS, RESIZER_TOPRIGHT);
    m_resizer.AddControl(hwndDlg, IDC_FINDBTN, RESIZER_TOPRIGHT);
    m_resizer.AddControl(hwndDlg, IDC_FINDPREVIOUS, RESIZER_TOPRIGHT);
    m_resizer.AddControl(hwndDlg, IDC_FINDFILES, RESIZER_TOPRIGHT);
    m_resizer.AddControl(hwndDlg, IDC_SEARCHFILES, RESIZER_TOPLEFTRIGHT);
    m_resizer.AddControl(hwndDlg, IDC_SETSEARCHFOLDER, RESIZER_TOPRIGHT);
    m_resizer.AddControl(hwndDlg, IDC_SETSEARCHFOLDERCURRENT, RESIZER_TOPRIGHT);
    m_resizer.AddControl(hwndDlg, IDC_SETSEARCHFOLDERTOPARENT, RESIZER_TOPRIGHT);
    m_resizer.AddControl(hwndDlg, IDC_REPLACEBTN, RESIZER_TOPRIGHT);
    m_resizer.AddControl(hwndDlg, IDC_REPLACEALLBTN, RESIZER_TOPRIGHT);
    m_resizer.AddControl(hwndDlg, IDC_FINDRESULTS, RESIZER_TOPLEFTBOTTOMRIGHT);
    m_resizer.AddControl(hwndDlg, IDC_SEARCHFOLDER, RESIZER_TOPLEFTRIGHT);
    m_resizer.AddControl(hwndDlg, IDC_SEARCHFOLDERFOLLOWTAB, RESIZER_TOPRIGHT);
    if (GetDlgItem(hwndDlg, IDC_EXCLUDEFOLDERS))
    {
        m_resizer.AddControl(hwndDlg, IDC_EXCLUDELABEL, RESIZER_TOPLEFT);
        m_resizer.AddControl(hwndDlg, IDC_EXCLUDEFOLDERS, RESIZER_TOPLEFTRIGHT);
    }
    m_resizer.AddControl(hwndDlg, IDC_SEARCHINFO, RESIZER_TOPLEFT);
    m_freeResize = true;
    ShowResults(false);
    m_freeResize = false;
    m_resizer.AdjustMinMaxSize();
}

void CFindReplaceDlg::DoInitDialog(HWND hwndDlg)
{
    m_themeCallbackId = CTheme::Instance().RegisterThemeChangeCallback(
        [this]() {
            SetTheme(CTheme::Instance().IsDarkTheme());
        });
    SetTheme(CTheme::Instance().IsDarkTheme());
    InitDialog(hwndDlg, IDI_BOWPAD, false);

    // Position the find dialog in the top right corner.
    // Make sure we don't obscure the scroll bar though.
    RECT rcScintilla, rcDlg;
    GetWindowRect(GetScintillaWnd(), &rcScintilla);
    GetWindowRect(hwndDlg, &rcDlg);

    int  sbVertWidth = GetSystemMetrics(SM_CXVSCROLL);
    // Make a small gap between the dialog and the SB, or edge if
    // there isn't an sb. The gap needs to be a little bit
    // big to account for the shadow dialogs sometimes get.
    // We don't want the shadow obscuring the sb either.
    LONG adjustX     = 15;
    if (sbVertWidth >= 0)
        adjustX += sbVertWidth;
    LONG x = rcScintilla.right - ((rcDlg.right - rcDlg.left) + adjustX);
    // Try (unscientifically) to not get to close to the tab bar either.
    LONG y = rcScintilla.top + 15;

    SetWindowPos(hwndDlg, HWND_TOP, x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);

    ResString findPreviousTip(g_hRes, IDS_TT_FINDPREVIOUS);
    AddToolTip(IDC_FINDPREVIOUS, findPreviousTip);
    ResString setSearchFolderToCurrentTip(g_hRes, IDS_TT_SETSEARCHFOLDERCURRENT);
    AddToolTip(IDC_SETSEARCHFOLDERCURRENT, setSearchFolderToCurrentTip);
    ResString setSearchFolderToParentTip(g_hRes, IDS_TT_SETSEARCHFOLDERTOPARENT);
    AddToolTip(IDC_SETSEARCHFOLDERTOPARENT, setSearchFolderToParentTip);
    ResString setSearchFolderTip(g_hRes, IDS_TT_SETSEARCHFOLDER);
    AddToolTip(IDC_SETSEARCHFOLDER, setSearchFolderTip);

    InitSizing();
    GetWindowRect(hwndDlg, &rcDlg);
    m_originalSize = {rcDlg.right - rcDlg.left, rcDlg.bottom - rcDlg.top};

    m_searchWnd.Init(g_hRes, *this);

    m_findCaption = GetDlgItemText(IDC_FINDBTN).get();
    LoadSearchStrings();
    LoadReplaceStrings();
    LoadSearchFolderStrings();
    LoadSearchFileStrings();

    // We don't make the search sub folder flag persistent as the app
    // wants to set that itself and having the app persist it's own
    // changes is confusing in the circumstances.
    auto exclusions = CIniSettings::Instance().GetString(L"searchreplace", L"excludedfolders", L".git;.svn");
    m_excludedFolders = searchPatterns(exclusions);
    SetDlgItemText(hwndDlg, IDC_EXCLUDEFOLDERS, exclusions);
    bool searchSubFolders = true; // CIniSettings::Instance().GetInt64(L"searchreplace", L"searchsubfolders", 1LL) != 0LL;
    Button_SetCheck(GetDlgItem(*this, IDC_SEARCHSUBFOLDERS), searchSubFolders ? BST_CHECKED : BST_UNCHECKED);
    bool followTab = CIniSettings::Instance().GetInt64(L"searchreplace", L"searchfolderfollowtab", 1LL) != 0LL;
    Button_SetCheck(GetDlgItem(*this, IDC_SEARCHFOLDERFOLLOWTAB), followTab ? BST_CHECKED : BST_UNCHECKED);
    if (!followTab)
    {
        auto hSearchFolder = GetDlgItem(*this, IDC_SEARCHFOLDER);
        int  count         = ComboBox_GetCount(hSearchFolder);
        if (count > 0)
            ComboBox_SetCurSel(hSearchFolder, 0);
    }
    CheckDlgButton(*this, IDC_HIGHLIGHT, g_highlightMatches ? BST_CHECKED : BST_UNCHECKED);

    // These routines can be made somewhat generic and go in a base class eventually.
    // But things need to settle down and it become clear what the final requirements are.
    EnableComboBoxDeleteEvents(IDC_SEARCHCOMBO, true);
    EnableComboBoxDeleteEvents(IDC_REPLACECOMBO, true);
    EnableComboBoxDeleteEvents(IDC_SEARCHFOLDER, true);
    EnableComboBoxDeleteEvents(IDC_SEARCHFILES, true);
    EnableListEndTracking(IDC_FINDRESULTS, true);
    COMBOBOXINFO cbInfo{sizeof(cbInfo)};
    GetComboBoxInfo(GetDlgItem(*this, IDC_SEARCHFILES), &cbInfo);
    SetWindowSubclass(cbInfo.hwndItem, EditSubClassProc, 0, reinterpret_cast<DWORD_PTR>(this));
    GetComboBoxInfo(GetDlgItem(*this, IDC_SEARCHFOLDER), &cbInfo);
    SHAutoComplete(cbInfo.hwndItem, SHACF_FILESYS_DIRS);

    // Note: This dialog is initiated by CCmdFindReplace::Execute
    // and the code expects ActivateDialog to be called next after this routine
    // to continue initialization / or perform re-initialization.
}

void CFindReplaceDlg::FocusOn(int id)
{
    HWND hWnd = GetDlgItem(*this, id);
    assert(hWnd != nullptr);
    SendMessage(*this, WM_NEXTDLGCTL, reinterpret_cast<WPARAM>(hWnd), TRUE);
}

void CFindReplaceDlg::SetDefaultButton(int id, bool savePrevious)
{
    if (savePrevious)
        m_previousDefaultButton = GetDefaultButton();
    SendMessage(*this, DM_SETDEFID, id, 0);
}

void CFindReplaceDlg::RestorePreviousDefaultButton()
{
    if (m_previousDefaultButton != 0)
        SetDefaultButton(m_previousDefaultButton);
}

void CFindReplaceDlg::Clear(int id)
{
    SetDlgItemText(*this, id, L"");
#ifdef DWMWA_COLOR_DEFAULT
#    if NTDDI_VERSION >= 0x0A00000B
    COLORREF brdClr = DWMWA_COLOR_DEFAULT;
    DwmSetWindowAttribute(*this, DWMWA_BORDER_COLOR, &brdClr, sizeof(brdClr));
#    endif
#endif
}

int CFindReplaceDlg::GetDefaultButton() const
{
    LRESULT result = SendMessage(*this, DM_GETDEFID, static_cast<WPARAM>(0), static_cast<LPARAM>(0));
    return (HIWORD(result) == DC_HASDEFID) ? LOWORD(result) : 0;
}

void CFindReplaceDlg::SaveSettings()
{
    // bool searchSubFolders = IsDlgButtonChecked(*this, IDC_SEARCHSUBFOLDERS) == BST_CHECKED;
    // CIniSettings::Instance().SetInt64(L"searchreplace", L"searchsubfolders", searchSubFolders ? 1LL : 0LL);
    bool followTab = IsDlgButtonChecked(*this, IDC_SEARCHFOLDERFOLLOWTAB) == BST_CHECKED;
    CIniSettings::Instance().SetInt64(L"searchreplace", L"searchfolderfollowtab", followTab ? 1LL : 0LL);
    SaveSearchStrings();
    SaveReplaceStrings();
    SaveSearchFolderStrings();
    SaveSearchFileStrings();
}

void CFindReplaceDlg::CheckSearchFolder()
{
    if (GetDlgItemTextLength(IDC_SEARCHFOLDER) == 0)
    {
        auto folder = GetFileTreePath();
        SetSearchFolder(folder.empty() ? GetCurrentDocumentFolder() : folder);
    }
}

void CFindReplaceDlg::FindText(bool inFolder)
{
    this->ShowModeless(g_hRes, IDD_FINDREPLACEDLG, GetHwnd());
    m_findInFolder = inFolder;
    ResString folderCaption(g_hRes, IDS_FINDALLINDIR);
    SetDlgItemText(*this, IDC_FINDBTN, inFolder ? static_cast<LPCWSTR>(folderCaption) : m_findCaption.c_str());
    auto        selStart  = Scintilla().SelectionStart();
    auto        selEnd    = Scintilla().SelectionEnd();
    auto        lineStart = Scintilla().LineFromPosition(selStart);
    auto        lineEnd   = Scintilla().LineFromPosition(selEnd);

    std::string sSelText;
    if (lineStart == lineEnd)
        sSelText = GetSelectedText(SelectionHandling::CurrentWordIfSelectionIsEmpty);

    if (!sSelText.empty() && (sSelText.find_first_of("\r\n") == std::string::npos))
        SetDlgItemText(*this, IDC_SEARCHCOMBO, CUnicodeUtils::StdGetUnicode(sSelText).c_str());
    else
        Clear(IDC_SEARCHCOMBO);

    CheckSearchFolder();
    CheckSearchOptions();
    FocusOn(IDC_SEARCHCOMBO);
    UpdateWindow(*this);
}

void CFindReplaceDlg::FindFunction(const std::wstring& functionToFind)
{
    this->ShowModeless(g_hRes, IDD_FINDREPLACEDLG, GetHwnd());
    SetDlgItemText(*this, IDC_SEARCHCOMBO, functionToFind.c_str());
    Button_SetCheck(GetDlgItem(*this, IDC_FUNCTIONS), BST_CHECKED);
    Button_SetCheck(GetDlgItem(*this, IDC_MATCHWORD), BST_CHECKED);
    CheckSearchFolder();
    CheckSearchOptions();
    FocusOn(IDC_SEARCHCOMBO);
    UpdateWindow(*this);
    PostMessage(*this, WM_COMMAND, MAKEWPARAM(IDC_FINDALLINTABS, BN_CLICKED),
                reinterpret_cast<LPARAM>(GetDlgItem(*this, IDC_FINDALLINTABS)));
}

void CFindReplaceDlg::FindFile(const std::wstring& fileToFind)
{
    this->ShowModeless(g_hRes, IDD_FINDREPLACEDLG, GetHwnd());
    Clear(IDC_SEARCHCOMBO);
    SetDlgItemText(*this, IDC_SEARCHFILES, CPathUtils::GetFileName(fileToFind).c_str());
    auto parentDir = CPathUtils::GetParentDirectory(fileToFind);
    if (!parentDir.empty())
        SetDlgItemText(*this, IDC_SEARCHFOLDER, parentDir.c_str());
    CheckSearchFolder();
    CheckSearchOptions();
    FocusOn(IDC_SEARCHFILES);
    UpdateWindow(*this);
}

bool CFindReplaceDlg::EnableListEndTracking(int listID, bool enable)
{
    auto hList = GetDlgItem(*this, listID);
    APPVERIFY(hList != nullptr);
    if (!hList)
        return false;
    if (enable)
        return SetWindowSubclass(hList, ListViewSubClassProc, 0,
                                 reinterpret_cast<DWORD_PTR>(this)) != FALSE;
    return RemoveWindowSubclass(hList, ListViewSubClassProc, 0) != FALSE;
}

void CFindReplaceDlg::SetTheme(bool bDark)
{
    CTheme::Instance().SetThemeForDialog(*this, bDark);
}

void CFindReplaceDlg::DoListItemAction(int itemIndex)
{
    if (itemIndex < 0 || itemIndex >= static_cast<int>(m_searchResults.size()))
    {
        assert(false);
        return;
    }
    const CSearchResult& item        = m_searchResults[itemIndex];

    bool                 controlDown = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    bool                 shiftDown   = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    unsigned int         openFlags   = OpenFlags::AddToMRU;
    if (controlDown)
        openFlags |= OpenFlags::OpenIntoActiveTab;
    std::wstring path;
    if (HasDocumentID(item.docID))
    {
        const auto& doc = GetDocumentFromID(item.docID);
        path            = doc.m_path;
    }
    else if (item.hasPath())
    {
        path = m_foundPaths[item.pathIndex];
    }
    if (path.empty())
        TabActivateAt(GetTabIndexFromDocID(item.docID));
    else if (OpenFile(path.c_str(), openFlags) < 0)
        return;
    Center(item.posBegin, item.posEnd);
    if (m_resultsType == ResultsType::MatchedTerms)
    {
        // Set the color indicators for the doc scroll bar
        if (g_lastSelText.empty() || g_lastSelText != g_findString || g_sHighlightString != g_findString || (g_searchFlags != g_lastSearchFlags))
        {
            DocScrollClear(DOCSCROLLTYPE_SEARCHTEXT);
            g_searchMarkerCount = 0;

            // std::wstring FindText = GetDlgItemText(IDC_SEARCHCOMBO).get();
            // UpdateSearchStrings(FindText);
            // g_findString = CUnicodeUtils::StdGetUTF8(FindText);
            g_sHighlightString  = g_findString;
            g_lastSelText       = g_sHighlightString;

            for (const auto& sRes : m_searchResults)
            {
                if (sRes.docID == item.docID)
                {
                    DocScrollAddLineColor(DOCSCROLLTYPE_SEARCHTEXT, sRes.line, RGB(200, 200, 0));
                    ++g_searchMarkerCount;
                }
            }
        }
        OnOutOfScope(DocScrollUpdate());
        UpdateWindow(*this);
    }
    FocusOn(IDC_FINDRESULTS);
    // Close the dialog if asked to using the shift key or if there was only
    // one item as it's been actioned.
    if (shiftDown || m_searchResults.size() == 1)
    {
        UpdateWindow(*this);
        PostMessage(*this, WM_CLOSE, static_cast<WPARAM>(0), static_cast<LPARAM>(0));
    }
}

LRESULT CFindReplaceDlg::DoCommand(int id, int msg)
{
    switch (id)
    {
        case IDCANCEL:
            if (m_threadsRunning)
            {
                // In async mode opening a large document can mean a wait before
                // cancellation is possible. In non async mode the button request
                // won't be acknowledged even. That's not ideal but not a new problem.
                SetInfoText(IDS_PLEASEWAIT, AlertMode::None);
                m_bStop = true;
                return 1;
            }
            DoClose();
            break;
        case IDC_FINDRESULTSACTION:
        {
            auto hFindResults = GetDlgItem(*this, IDC_FINDRESULTS);
            if (GetFocus() == hFindResults)
            {
                int selIndex = ListView_GetNextItem(hFindResults, -1, LVNI_SELECTED);
                if (selIndex >= 0)
                    DoListItemAction(selIndex);
            }
            break;
        }
        case IDC_FINDBTN:
            if (msg == BN_CLICKED)
            {
                if (m_findInFolder)
                    DoSearchAll(IDC_FINDALLINDIR);
                else
                    DoFind();
            }
            break;
        case IDC_FINDPREVIOUS:
            if (msg == BN_CLICKED)
                DoFindPrevious();
            break;
        case IDC_FINDALL:
            if (msg == BN_CLICKED)
                DoSearchAll(id);
            break;
        case IDC_FINDALLINTABS:
            if (msg == BN_CLICKED)
                DoSearchAll(id);
            break;
        case IDC_FINDALLINDIR:
            if (msg == BN_CLICKED)
                DoSearchAll(id);
            break;
        case IDC_FINDFILES:
            if (msg == CBN_SETFOCUS)
                SetDefaultButton(IDC_FINDFILES, true);
            else if (msg == CBN_KILLFOCUS)
                RestorePreviousDefaultButton();
            else if (msg == BN_CLICKED)
                DoSearchAll(id); // Don't show results now as these commands run in another thread.
            break;
        case IDC_REPLACEALLBTN:
        case IDC_REPLACEBTN:
        case IDC_REPLACEALLINTABSBTN:
            if (msg == BN_CLICKED)
            {
                if (m_threadsRunning)
                    return 1;
                DoReplace(id);
            }
            break;
        case IDC_MATCHREGEX:
            if (msg == BN_CLICKED)
            {
                ResString    sInfo(g_hRes, IDS_REGEXTOOLTIP);
                bool         useRegEx = IsDlgButtonChecked(*this, IDC_MATCHREGEX) == BST_CHECKED;
                COMBOBOXINFO cInfo{sizeof(COMBOBOXINFO)};
                GetComboBoxInfo(GetDlgItem(*this, IDC_REPLACECOMBO), &cInfo);
                LPCWSTR tipText = useRegEx ? sInfo : L"";
                AddToolTip(cInfo.hwndCombo, tipText);
                AddToolTip(cInfo.hwndItem, tipText);
                AddToolTip(cInfo.hwndList, tipText);
                AddToolTip(IDC_REPLACEWITHLABEL, tipText);
                if (IsDlgButtonChecked(*this, IDC_MATCHREGEX) == BST_CHECKED)
                    CheckRegex(true);
                DialogEnableWindow(IDC_FINDPREVIOUS, IsDlgButtonChecked(*this, IDC_MATCHREGEX) != BST_CHECKED);
            }
            break;
        case IDC_SEARCHCOMBO:
        {
            if (msg == CBN_SETFOCUS)
                SetDefaultButton(IDC_FINDBTN);
            if (msg == CBN_EDITCHANGE || msg == CBN_CLOSEUP)
            {
                if (IsDlgButtonChecked(*this, IDC_MATCHREGEX) == BST_CHECKED)
                    CheckRegex(false);
                CheckSearchOptions();
            }
        }
        break;
        case IDC_REPLACECOMBO:
            if (msg == CBN_SETFOCUS)
                SetDefaultButton(IDC_REPLACEBTN, true);
            else if (msg == CBN_KILLFOCUS)
                RestorePreviousDefaultButton();
            break;
        case IDC_SETSEARCHFOLDER:
            if (msg == BN_CLICKED)
                LetUserSelectSearchFolder();
            break;
        case IDC_SETSEARCHFOLDERCURRENT:
            if (msg == BN_CLICKED)
            {
                std::wstring searchFolder = GetCurrentDocumentFolder();
                SetSearchFolder(searchFolder);
            }
            break;
        case IDC_SETSEARCHFOLDERTOPARENT:
            if (msg == BN_CLICKED)
            {
                std::wstring searchFolder = GetDlgItemText(IDC_SEARCHFOLDER).get();
                std::wstring parentFolder = CPathUtils::GetParentDirectory(searchFolder);
                // If parent folder is empty assume we reached the root and do nothing.
                if (!parentFolder.empty())
                    SetDlgItemText(*this, IDC_SEARCHFOLDER, parentFolder.c_str());
            }
            else if (msg == BN_SETFOCUS)
                SetDefaultButton(IDC_FINDFILES, true);
            else if (msg == BN_KILLFOCUS)
                RestorePreviousDefaultButton();
            break;
        case IDC_FUNCTIONS:
            if (msg == BN_CLICKED)
            {
                // If the user wants to find functions they probably don't want a partial match.
                // But if they do, they can uncheck it.
                if (Button_GetCheck(GetDlgItem(*this, IDC_FUNCTIONS)) == BST_CHECKED)
                    Button_SetCheck(GetDlgItem(*this, IDC_MATCHWORD), BST_CHECKED);
                CheckSearchOptions();
            }
            break;
        case IDC_SEARCHFILES:
            if (msg == CBN_SETFOCUS)
                SetDefaultButton(IDC_FINDFILES, true);
            else if (msg == CBN_EDITCHANGE || msg == CBN_CLOSEUP)
                CheckSearchOptions();
            break;
        case IDC_SEARCHFOLDER:
            if (msg == CBN_SETFOCUS)
            {
                // Encourage user to set path if it doesn't exist.
                std::wstring currentFolder = GetDlgItemText(IDC_SEARCHFOLDER).get();
                if (currentFolder.empty() || !PathFileExists(currentFolder.c_str()))
                    SetDefaultButton(IDC_SETSEARCHFOLDER, true);
                else
                    SetDefaultButton(IDC_FINDFILES, true);
            }
            else if (msg == CBN_KILLFOCUS)
                RestorePreviousDefaultButton();
            else if (msg == CBN_EDITCHANGE || msg == CBN_CLOSEUP)
            {
                // Encourage user to set path if it doesn't exist.
                std::wstring currentFolder = GetDlgItemText(IDC_SEARCHFOLDER).get();
                if (currentFolder.empty() || !PathFileExists(currentFolder.c_str()))
                    SetDefaultButton(IDC_SETSEARCHFOLDER);
                else
                    SetDefaultButton(IDC_FINDFILES);
            }
            break;
        case IDC_SEARCHFOLDERFOLLOWTAB:
            if (msg == BN_CLICKED && IsDlgButtonChecked(*this, id) == BST_CHECKED)
            {
                const auto folder = GetCurrentDocumentFolder();
                if (!folder.empty())
                    SetSearchFolder(folder);
            }
            break;
        default:
            break;
    }
    return 1;
}

void CFindReplaceDlg::LetUserSelectSearchFolder()
{
    std::wstring  currentFolder = GetDlgItemText(IDC_SEARCHFOLDER).get();
    std::wstring  selectedFolder;

    CBrowseFolder bf;
    ResString     title(g_hRes, IDS_APP_TITLE);
    bf.SetInfo(title);
    // Don't use a path that doesn't exist as the dialog will refuse to open.
    // Try to offer something other than blank.
    // If a path doesn't exist, try to back up to the first parent that does exist.
    if (currentFolder.empty())
        currentFolder = GetHomeFolder();
    while (!PathFileExists(currentFolder.c_str()))
    {
        auto parent = CPathUtils::GetParentDirectory(currentFolder);
        if (parent.empty())
            break;
        currentFolder = parent;
    }
    if (!PathFileExists(currentFolder.c_str()))
        currentFolder.clear();
    bf.m_style  = BIF_USENEWUI;
    auto result = bf.Show(*this, selectedFolder, currentFolder);
    if (result == CBrowseFolder::RetVal::Ok)
    {
        SetSearchFolder(selectedFolder);
        // If the user is changing the search folder they must
        // must be intending to click IDC_FINDFILES or IDC_FINDALLINDIR.
        // We'll assume it's find files and set the default button to that,
        // because if we set it to IDC_FINDALLINDIR that button is hidden
        // under the IDC_FINDBTN and they can't see it will be the default
        // button so they will have to click it anyway to be sure.
        SetDefaultButton(IDC_FINDFILES);
    }
}

void CFindReplaceDlg::SetInfoText(UINT resid, AlertMode alertMode)
{
    ResString str(g_hRes, resid);
    SetDlgItemText(*this, IDC_SEARCHINFO, str);
    if (alertMode == AlertMode::Flash)
    {
        FlashWindow(*this);
#ifdef DWMWA_COLOR_DEFAULT
#    if NTDDI_VERSION >= 0x0A00000B
        COLORREF brdClr = RGB(255, 0, 0);
        DwmSetWindowAttribute(*this, DWMWA_BORDER_COLOR, &brdClr, sizeof(brdClr));
#    endif
#endif
    }
    else
    {
#ifdef DWMWA_COLOR_DEFAULT
#    if NTDDI_VERSION >= 0x0A00000B
        COLORREF brdClr = DWMWA_COLOR_DEFAULT;
        DwmSetWindowAttribute(*this, DWMWA_BORDER_COLOR, &brdClr, sizeof(brdClr));
#    endif
#endif
    }
    SetTimer(*this, TIMER_INFOSTRING, 5000, nullptr);
}

void CFindReplaceDlg::DoFindPrevious()
{
    // Same as find previous but uses the dialog.
    Clear(IDC_SEARCHINFO);
    Sci_TextToFind ttf      = {0};

    std::wstring   findText = GetDlgItemText(IDC_SEARCHCOMBO).get();
    UpdateSearchStrings(findText);
    g_findString       = CUnicodeUtils::StdGetUTF8(findText);
    g_highlightMatches = IsDlgButtonChecked(*this, IDC_HIGHLIGHT) != 0;
    g_sHighlightString = g_findString;
    g_searchFlags      = GetScintillaOptions();

    if (g_findString.empty())
    {
        SearchStringNotFound();
        return;
    }

    adjustFindString(g_searchFlags);
    ttf.lpstrText = g_findString.c_str();

    ttf.chrg.cpMin = static_cast<Sci_PositionCR>(Scintilla().CurrentPos());
    if (ttf.chrg.cpMin > 0)
        ttf.chrg.cpMin--;
    ttf.chrg.cpMax = 0;
    auto findRet   = Scintilla().FindText(g_searchFlags, &ttf);
    if (findRet == -1)
    {
        // Retry from the end of the doc.
        ttf.chrg.cpMax = ttf.chrg.cpMin + 1;
        ttf.chrg.cpMin = static_cast<Sci_PositionCR>(Scintilla().Length());
        findRet        = Scintilla().FindText(g_searchFlags, &ttf);
        // Only report wrap around if we found something in the other direction.
        // If we didn't find anything we'll prefer to report that no match was found.
        if (findRet >= 0)
            SetInfoText(IDS_FINDRETRYWRAP);
    }
    if (findRet >= 0)
        Center(ttf.chrgText.cpMin, ttf.chrgText.cpMax);
    else
        SearchStringNotFound();
}

void CFindReplaceDlg::SearchStringNotFound()
{
    SetInfoText(IDS_FINDNOTFOUND);
    FocusOn(IDC_SEARCHCOMBO);
}

void CFindReplaceDlg::DoFind()
{
    if (!m_threadsRunning)
        DoSearch();
}

void CFindReplaceDlg::DoReplace(int id)
{
    Clear(IDC_SEARCHINFO);

    // Don't allow replace when finding functions because we don't support singular find as
    // that would be more complicated than we want to deal with right now.
    if (IsDlgButtonChecked(*this, IDC_FUNCTIONS) == BST_CHECKED)
    {
        SetInfoText(IDS_NOFUNCTIONFINDORREPLACE);
        return;
    }

    auto   selStart  = Scintilla().SelectionStart();
    auto   selEnd    = Scintilla().SelectionEnd();
    auto   lineStart = Scintilla().LineFromPosition(selStart);
    auto   lineEnd   = Scintilla().LineFromPosition(selEnd);
    sptr_t wrapCount = 1;
    if (lineStart == lineEnd)
        wrapCount = Scintilla().WrapCount(lineStart);
    bool bReplaceOnlyInSelection = (lineStart != lineEnd || (wrapCount > 1 && selEnd - selStart > 20)) && (id == IDC_REPLACEALLBTN);

    std::wstring findText    = GetDlgItemText(IDC_SEARCHCOMBO).get();
    std::wstring replaceText = GetDlgItemText(IDC_REPLACECOMBO).get();
    UpdateSearchStrings(findText);
    UpdateReplaceStrings(replaceText);

    g_findString       = CUnicodeUtils::StdGetUTF8(findText);
    g_highlightMatches = IsDlgButtonChecked(*this, IDC_HIGHLIGHT) != 0;
    g_sHighlightString = g_findString;
    g_searchFlags      = GetScintillaOptions();

    if (g_findString.empty())
    {
        SearchStringNotFound();
        return; // Empty search term, nothing to find.
    }
    adjustFindString(g_searchFlags);

    std::string sReplaceString = CUnicodeUtils::StdGetUTF8(replaceText);

    int replaceCount = 0;
    if (id == IDC_REPLACEALLINTABSBTN)
    {
        int tabCount = GetTabCount();
        for (int i = 0; i < tabCount; ++i)
        {
            auto  docID  = GetDocIDFromTabIndex(i);
            auto& doc    = GetModDocumentFromID(docID);
            int   rCount = ReplaceDocument(doc, g_findString, sReplaceString, g_searchFlags);
            if (rCount < 0)
            {
                replaceCount = -1;
                break;
            }
            if (rCount)
            {
                replaceCount += rCount;
                UpdateTab(i);
            }
        }
    }
    else if (id == IDC_REPLACEALLBTN)
    {
        Scintilla().SetSearchFlags(g_searchFlags);
        replaceCount = Search::replaceAll(Scintilla(), g_findString, sReplaceString,
                                          bReplaceOnlyInSelection ? selStart : 0,
                                          bReplaceOnlyInSelection ? selEnd : Scintilla().Length());
    }
    else if (!Scintilla().ReadOnly())
    {
        Scintilla().SetSearchFlags(g_searchFlags);
        Scintilla().SetTargetRange(selStart, Scintilla().Length());
        auto found = Scintilla().SearchInTarget(g_findString);
        if (found == -1)
        {
            SetInfoText(IDS_FINDRETRYWRAP);
            Scintilla().SetTargetRange(0, Scintilla().CurrentPos());
            found = Scintilla().SearchInTarget(g_findString);
        }
        if (found >= 0)
        {
            Scintilla().BeginUndoAction();
            Search::replaceTarget(Scintilla(), sReplaceString);
            Scintilla().EndUndoAction();
            Center(Scintilla().TargetStart(), Scintilla().TargetEnd());
            ++replaceCount;
        }
    }
    if (replaceCount < 0)
    {
        SetDlgItemText(*this, IDC_SEARCHINFO, L"Stopped. Too many replacements in one document.");
        return;
    }
    if (id == IDC_REPLACEALLBTN || id == IDC_REPLACEALLINTABSBTN)
    {
        if (replaceCount > 0)
        {
            ResString rInfo(g_hRes, IDS_REPLACEDCOUNT);
            auto      sInfo = CStringUtils::Format(rInfo, replaceCount);
            SetDlgItemText(*this, IDC_SEARCHINFO, sInfo.c_str());
            // We can assume replaced everything so there is no point stay focused
            // on the replace all button or the replace with edit box. The user
            // can really only cancel now or search for something else.
            FocusOn(IDC_SEARCHCOMBO);
        }
        else
            SearchStringNotFound();
    }
    else
    {
        if (replaceCount == 0)
            SearchStringNotFound();
        else
        {
            if (!DoSearch(true))
                SetInfoText(IDS_NOMORETOREPLACE);
        }
    }
}

bool CFindReplaceDlg::DoSearch(bool replaceMode)
{
    Clear(IDC_SEARCHINFO);

    if (g_lastSelText.empty() || g_lastSelText.compare(g_sHighlightString) || (g_searchFlags != g_lastSearchFlags))
    {
        DocScrollClear(DOCSCROLLTYPE_SEARCHTEXT);
        g_searchMarkerCount = 0;
    }
    DocScrollClear(DOCSCROLLTYPE_SELTEXT);
    OnOutOfScope(DocScrollUpdate());

    std::wstring findText = GetDlgItemText(IDC_SEARCHCOMBO).get();
    UpdateSearchStrings(findText);
    g_findString       = CUnicodeUtils::StdGetUTF8(findText);
    g_highlightMatches = IsDlgButtonChecked(*this, IDC_HIGHLIGHT) != 0;
    g_sHighlightString = g_findString;
    g_searchFlags      = GetScintillaOptions();
    if (g_findString.empty())
    {
        SearchStringNotFound();
        return false;
    }

    adjustFindString(g_searchFlags);

    Sci_TextToFind ttf = {0};
    ttf.chrg.cpMin     = static_cast<Sci_PositionCR>(Scintilla().CurrentPos());
    ttf.chrg.cpMax     = static_cast<Sci_PositionCR>(Scintilla().Length());
    ttf.lpstrText      = g_findString.c_str();

    auto findRet       = Scintilla().FindText(g_searchFlags, &ttf);
    if (findRet == -1)
    {
        // Retry from the start of the doc.
        ttf.chrg.cpMax = ttf.chrg.cpMin;
        ttf.chrg.cpMin = 0;
        findRet        = Scintilla().FindText(g_searchFlags, &ttf);
        // Only report wrap around if we found something in the other direction.
        // If we didn't find anything we'll prefer to report that no match was found.
        if (findRet >= 0)
            SetInfoText(IDS_FINDRETRYWRAP);
    }
    if (findRet >= 0)
        Center(ttf.chrgText.cpMin, ttf.chrgText.cpMax);
    else if (!replaceMode)
        SearchStringNotFound();
    return (findRet >= 0);
}

Scintilla::FindOption CFindReplaceDlg::GetScintillaOptions() const
{
    Scintilla::FindOption flags = Scintilla::FindOption::None;
    if (IsDlgButtonChecked(*this, IDC_MATCHCASE) == BST_CHECKED)
        flags |= Scintilla::FindOption::MatchCase;
    if (IsDlgButtonChecked(*this, IDC_MATCHWORD) == BST_CHECKED)
        flags |= Scintilla::FindOption::WholeWord;
    if (IsDlgButtonChecked(*this, IDC_MATCHREGEX) == BST_CHECKED)
        flags |= Scintilla::FindOption::RegExp | Scintilla::FindOption::Cxx11RegEx;
    return flags;
}

void CFindReplaceDlg::SortResults()
{
    // Where both are on disk files, sort by filename then folder.
    // Otherwise just order by the name.
    // Lastly after each compare, fallthrough to also sort by line number.
    std::ranges::sort(m_searchResults,
                      [&](const CSearchResult& lhs, const CSearchResult& rhs) {
                          int result = -1;
                          if (lhs.docID.IsValid() && rhs.docID.IsValid())
                          {
                              const auto& lDoc = GetDocumentFromID(lhs.docID);
                              const auto& rDoc = GetDocumentFromID(rhs.docID);
                              // If both results are associated with files...
                              if (!lDoc.m_path.empty() && !rDoc.m_path.empty())
                              {
                                  result = CPathUtils::PathCompare(
                                      CPathUtils::GetFileName(lDoc.m_path),
                                      CPathUtils::GetFileName(rDoc.m_path));
                                  if (result == 0)
                                      result = CPathUtils::PathCompare(
                                          CPathUtils::GetParentDirectory(lDoc.m_path),
                                          CPathUtils::GetParentDirectory(rDoc.m_path));
                              }
                              // If left result is associated with a file and (implied)
                              // the other path is not associated with a file...
                              else if (!lDoc.m_path.empty())
                                  result = CPathUtils::PathCompare(CPathUtils::GetFileName(lDoc.m_path),
                                                                   GetTitleForDocID(rhs.docID));
                              // else if right result is associated with a file and (implied)
                              // the left path is not associated with a file...
                              else if (!rDoc.m_path.empty())
                                  result = CPathUtils::PathCompare(GetTitleForDocID(lhs.docID),
                                                                   CPathUtils::GetFileName(rDoc.m_path));
                              else
                              {
                                  // Otherwise (implied) neither file is associated with a file,
                                  // i.e. new documents.
                                  result = CPathUtils::PathCompare(GetTitleForDocID(lhs.docID),
                                                                   GetTitleForDocID(rhs.docID));
                              }
                          }
                          else if (lhs.docID.IsValid())
                          {
                              assert(rhs.hasPath());
                              result = CPathUtils::PathCompare(GetTitleForDocID(lhs.docID),
                                                               CPathUtils::GetFileName(m_foundPaths[rhs.pathIndex]));
                          }
                          else if (rhs.docID.IsValid())
                          {
                              assert(lhs.hasPath());
                              result = CPathUtils::PathCompare(
                                  CPathUtils::GetFileName(m_foundPaths[lhs.pathIndex]), GetTitleForDocID(rhs.docID));
                          }
                          else if (lhs.hasPath() && rhs.hasPath())
                              result = CPathUtils::PathCompare(m_foundPaths[lhs.pathIndex], m_foundPaths[rhs.pathIndex]);
                          else
                              assert(false);
                          if (result == 0)
                              return lhs.line < rhs.line;
                          else
                              return result < 0;
                      });
}

void CFindReplaceDlg::DoSearchAll(int id)
{
    // Should have stopped before searching again.
    APPVERIFY(m_threadsRunning == false);
    if (m_threadsRunning)
        return;
    // To prevent having each document activate the tab while searching,
    // we use a dummy scintilla control and do the search in there
    // instead of using the active control.
    Clear(IDC_SEARCHINFO);
    m_searchType = id;
    m_searchResults.clear();
    m_foundPaths.clear();
    m_bStop               = false;
    m_foundSize           = 0;

    std::wstring findText = GetDlgItemText(IDC_SEARCHCOMBO).get();
    if (id != IDC_FINDFILES)
        UpdateSearchStrings(findText);
    std::string searchFor                    = CUnicodeUtils::StdGetUTF8(findText);
    g_findString                             = searchFor;
    g_highlightMatches                       = IsDlgButtonChecked(*this, IDC_HIGHLIGHT) != 0;

    Scintilla::FindOption searchFlags        = GetScintillaOptions();
    unsigned int          exSearchFlags      = 0;
    bool                  searchForFunctions = IsDlgButtonChecked(*this, IDC_FUNCTIONS) == BST_CHECKED;
    if (searchForFunctions)
        exSearchFlags |= SF_SEARCHFORFUNCTIONS;
    bool searchSubFolders = IsDlgButtonChecked(*this, IDC_SEARCHSUBFOLDERS) == BST_CHECKED;
    if (searchSubFolders)
        exSearchFlags |= SF_SEARCHSUBFOLDERS;

    adjustFindString(searchFlags);
    searchFor = g_findString;
    g_searchFlags = searchFlags;
    g_sHighlightString = g_findString;

    if (id == IDC_FINDFILES)
        m_resultsType = ResultsType::FileNames;
    else
    {
        if (searchForFunctions)
            m_resultsType = ResultsType::Functions;
        else if (id == IDC_FINDALLINDIR && searchFor.empty())
            m_resultsType = ResultsType::FirstLines;
        else
            m_resultsType = ResultsType::MatchedTerms;
    }

    InitResultsList();

    auto hListControl = GetDlgItem(*this, IDC_FINDRESULTS);

    if (id == IDC_FINDALL || id == IDC_FINDALLINTABS)
    {
        if (searchFor.empty() && !searchForFunctions)
        {
            SetInfoText(IDS_FINDNOTFOUND);
            return;
        }

        if (id == IDC_FINDALL && HasActiveDocument())
        {
            auto        docId = GetDocIDFromTabIndex(GetActiveTabIndex());
            const auto& doc   = GetActiveDocument();
            ResString   rInfo(g_hRes, IDS_SEARCHING_FILE);
            auto        sInfo = CStringUtils::Format(rInfo, CPathUtils::GetFileName(doc.m_path).c_str());
            SetDlgItemText(*this, IDC_SEARCHINFO, sInfo.c_str());
            SearchDocument(m_searchWnd, docId, doc, searchFor, searchFlags, exSearchFlags,
                           m_searchResults, m_foundPaths);
        }
        else if (id == IDC_FINDALLINTABS)
        {
            ResString rInfo(g_hRes, IDS_SEARCHING_FILE);
            int       tabCount = GetTabCount();
            for (int i = 0; i < tabCount; ++i)
            {
                auto        docID = GetDocIDFromTabIndex(i);
                const auto& doc   = GetDocumentFromID(docID);
                auto        sInfo = CStringUtils::Format(rInfo, CPathUtils::GetFileName(doc.m_path).c_str());
                SetDlgItemText(*this, IDC_SEARCHINFO, sInfo.c_str());
                UpdateWindow(*this);
                SearchDocument(m_searchWnd, docID, doc, searchFor, searchFlags, exSearchFlags,
                               m_searchResults, m_foundPaths);
                if (m_foundSize >= m_maxSearchResults)
                {
                    ResString rInfoMax(g_hRes, IDS_SEARCHING_FILE_MAX);
                    auto      sInfoMax = CStringUtils::Format(rInfoMax, m_maxSearchResults);
                    SetDlgItemText(*this, IDC_SEARCHINFO, sInfoMax.c_str());
                    break;
                }
            }
        }
        SortResults();
        ListView_SetItemCountEx(hListControl, m_searchResults.size(), 0);
        ShowResults(true);
        UpdateWindow(*this);
        std::wstring sInfo;
        if (id == IDC_FINDALLINTABS)
        {
            if (m_searchResults.size() >= m_maxSearchResults)
            {
                ResString rInfoMax(g_hRes, IDS_SEARCHING_FILE_MAX);
                sInfo = CStringUtils::Format(rInfoMax, m_maxSearchResults);
            }
            else
            {
                ResString rInfo(g_hRes, IDS_FINDRESULT_COUNTALL);
                sInfo = CStringUtils::Format(rInfo, static_cast<int>(m_searchResults.size()), GetTabCount());
            }
        }
        else
        {
            if (m_searchResults.size() >= m_maxSearchResults)
            {
                ResString rInfoMax(g_hRes, IDS_SEARCHING_FILE_MAX);
                sInfo = CStringUtils::Format(rInfoMax, m_maxSearchResults);
            }
            else
            {
                ResString rInfo(g_hRes, IDS_FINDRESULT_COUNT);
                sInfo = CStringUtils::Format(rInfo, static_cast<int>(m_searchResults.size()));
            }
        }
        // We don't action the first result because we can't consistently do that.
        // For multi-tab going to the item might involve opening another
        // document which we're not sure the user wants to do.
        // With async searches, we don't know when the first result will
        // arrive. So better to just be consistent and let the user always
        // make the selection choice. They only need to press ENTER anyway.
        SetDlgItemText(*this, IDC_SEARCHINFO, sInfo.c_str());
        FocusOn(IDC_FINDRESULTS);
        FocusOnFirstListItem(false);
    }
    else if (id == IDC_FINDFILES || id == IDC_FINDALLINDIR)
    {
        std::wstring searchFolder = GetDlgItemText(IDC_SEARCHFOLDER).get();
        if (searchFolder.empty()) // Can't search with no folder.
        {
            SetInfoText(IDS_NOSEARCHFOLDER);
            FocusOn(IDC_SEARCHFOLDER);
            return;
        }
        if (!PathFileExists(searchFolder.c_str()))
        {
            SetInfoText(IDS_SEARCHFOLDERNOTFOUND);
            return;
        }
        if (GetDlgItem(*this, IDC_EXCLUDEFOLDERS))
        {
            std::wstring exclusions = GetDlgItemText(IDC_EXCLUDEFOLDERS).get();
            m_excludedFolders = searchPatterns(exclusions);
            CIniSettings::Instance().SetString(L"searchreplace", L"excludedfolders", exclusions.c_str());
        }
        UpdateSearchFolderStrings(searchFolder);
        std::wstring              filesString = GetDlgItemText(IDC_SEARCHFILES).get();
        const auto filesToFind = searchPatterns(filesString);
        // Don't save invalid or empty file sets.
        if (filesToFind.size() > 0)
            UpdateSearchFilesStrings(filesString);
        EnableControls(false);
        SortResults();
        ShowResults(true);

        UpdateMatchCount(false);
        FocusOn(IDC_FINDRESULTS);
        m_threadsRunning = true;
        m_searchError.clear();
        try
        {
            m_searchThread = std::thread([this, id, searchFolder, searchFor, searchFlags, exSearchFlags, filesToFind,
                                          loadSettings = LoadSettings::Read()] {
                try
                {
                    SearchThread(id, searchFolder, searchFor, searchFlags, exSearchFlags, filesToFind, loadSettings);
                }
                catch (const std::exception& error)
                {
                    // A partially scanned file may have matches without a completed path entry.
                    m_pendingSearchResults.clear();
                    m_pendingFoundPaths.clear();
                    m_searchError = CUnicodeUtils::StdGetUnicode(error.what());
                }
                auto now = std::chrono::steady_clock::now();
                NewData(now, true);
            });
        }
        catch (const std::system_error& error)
        {
            m_threadsRunning = false;
            EnableControls(true);
            SetDlgItemText(*this, IDC_SEARCHINFO, CUnicodeUtils::StdGetUnicode(error.what()).c_str());
        }
    }
    else
    {
        APPVERIFY(false);
    }
}

void CFindReplaceDlg::FocusOnFirstListItem(bool keepAnyExistingSelection)
{
    HWND hListControl = GetDlgItem(*this, IDC_FINDRESULTS);
    int  count        = ListView_GetItemCount(hListControl);
    if (count > 0)
    {
        int index = ListView_GetNextItem(hListControl, -1, LVNI_SELECTED);
        if (index == -1 || (index != 0 && !keepAnyExistingSelection))
        {
            ListView_EnsureVisible(hListControl, 0, TRUE);
            ListView_SetItemState(hListControl, 0, LVIS_SELECTED, LVIS_SELECTED);
        }
    }
}

CCmdFindReplace::CCmdFindReplace(void* obj)
    : ICommand(obj)
{
}

bool CCmdFindReplace::Execute()
{
    findReplaceFindText(m_pMainWindow);

    return true;
}

void CCmdFindReplace::ScintillaNotify(SCNotification* pScn)
{
    if (pScn->nmhdr.code == SCN_UPDATEUI)
    {
        const auto visible = Scintilla().FirstVisibleLine();
        const auto firstLine = Scintilla().DocLineFromVisible(visible);
        const auto lastLine = Scintilla().DocLineFromVisible(visible + Scintilla().LinesOnScreen());
        auto    startStylePos = Scintilla().PositionFromLine(firstLine);
        auto    endStylePos   = Scintilla().PositionFromLine(lastLine) + Scintilla().LineLength(lastLine);
        if (endStylePos < 0)
            endStylePos = Scintilla().Length();

        auto len = endStylePos - startStylePos + 1;
        // Reset indicators.
        Scintilla().SetIndicatorCurrent(INDIC_FINDTEXT_MARK);
        Scintilla().IndicatorClearRange(startStylePos, len);
        Scintilla().IndicatorClearRange(startStylePos, len - 1);

        if (g_sHighlightString.empty() || !g_highlightMatches)
        {
            g_lastSelText.clear();
            g_searchMarkerCount = 0;
            DocScrollClear(DOCSCROLLTYPE_SEARCHTEXT);
        }
        else
        {
            Sci_TextToFind findText = {0};
            findText.chrg.cpMin     = static_cast<Sci_PositionCR>(startStylePos);
            findText.chrg.cpMax     = static_cast<Sci_PositionCR>(endStylePos);
            findText.lpstrText      = g_sHighlightString.c_str();
            while (Scintilla().FindText(g_searchFlags, &findText) >= 0)
            {
                Scintilla().IndicatorFillRange(findText.chrgText.cpMin, findText.chrgText.cpMax - findText.chrgText.cpMin);
                if (findText.chrg.cpMin >= findText.chrgText.cpMax)
                    break;
                findText.chrg.cpMin = findText.chrgText.cpMax;
            }

            if (g_lastSelText.empty() || g_lastSelText.compare(g_sHighlightString) || (g_searchFlags != g_lastSearchFlags))
            {
                DocScrollClear(DOCSCROLLTYPE_SEARCHTEXT);
                g_searchMarkerCount = 0;
                findText.chrg.cpMin = 0;
                findText.chrg.cpMax = static_cast<Sci_PositionCR>(Scintilla().Length());
                findText.lpstrText  = g_sHighlightString.c_str();
                while (Scintilla().FindText(g_searchFlags, &findText) >= 0)
                {
                    size_t line = Scintilla().LineFromPosition(findText.chrgText.cpMin);
                    DocScrollAddLineColor(DOCSCROLLTYPE_SEARCHTEXT, line, RGB(200, 200, 0));
                    ++g_searchMarkerCount;
                    if (findText.chrg.cpMin >= findText.chrgText.cpMax)
                        break;
                    findText.chrg.cpMin = findText.chrgText.cpMax;
                }
                g_lastSelText     = g_sHighlightString;
                g_lastSearchFlags = g_searchFlags;
                DocScrollUpdate();
            }
            g_lastSelText     = g_sHighlightString;
            g_lastSearchFlags = g_searchFlags;
        }
        for (uptr_t i = INDIC_CUSTOM_MARK_1; i <= INDIC_CUSTOM_MARK_4; ++i)
        {
            Scintilla().SetIndicatorCurrent(static_cast<int>(i));
            Scintilla().IndicatorClearRange(startStylePos, len);
            Scintilla().IndicatorClearRange(startStylePos, len - 1);

            auto           sHighlightString     = g_sCustomHighlightStrings[i - INDIC_CUSTOM_MARK_1];
            auto           sLastHighlightString = g_sLastCustomHighlightStrings[i - INDIC_CUSTOM_MARK_1];
            Sci_TextToFind findText             = {0};
            findText.chrg.cpMin                 = static_cast<Sci_PositionCR>(startStylePos);
            findText.chrg.cpMax                 = static_cast<Sci_PositionCR>(endStylePos);
            findText.lpstrText                  = sHighlightString.c_str();
            while (Scintilla().FindText(Scintilla::FindOption::None, &findText) >= 0)
            {
                Scintilla().IndicatorFillRange(findText.chrgText.cpMin, findText.chrgText.cpMax - findText.chrgText.cpMin);
                if (findText.chrg.cpMin >= findText.chrgText.cpMax)
                    break;
                findText.chrg.cpMin = findText.chrgText.cpMax;
            }

            if (sLastHighlightString.empty() || sLastHighlightString.compare(sHighlightString))
            {
                int docScrollType = static_cast<int>(DOCSCROLLTYPE_CUSTOMMARK_1 + (i - INDIC_CUSTOM_MARK_1));
                DocScrollClear(docScrollType);
                if (sHighlightString.empty())
                    continue;
                findText.chrg.cpMin = 0;
                findText.chrg.cpMax = static_cast<Sci_PositionCR>(Scintilla().Length());
                findText.lpstrText  = sHighlightString.c_str();
                while (Scintilla().FindText(Scintilla::FindOption::None, &findText) >= 0)
                {
                    size_t line = Scintilla().LineFromPosition(findText.chrgText.cpMin);
                    DocScrollAddLineColor(docScrollType, line,
                        CTheme::Instance().GetThemeColor(customMarkColors[i - INDIC_CUSTOM_MARK_1]));
                    if (findText.chrg.cpMin >= findText.chrgText.cpMax)
                        break;
                    findText.chrg.cpMin = findText.chrgText.cpMax;
                }
                g_sLastCustomHighlightStrings[i - INDIC_CUSTOM_MARK_1] = sHighlightString;
                DocScrollUpdate();
            }
        }
    }
}

void CCmdFindReplace::TabNotify(TBHDR* ptbHdr)
{
    if (ptbHdr->hdr.code == TCN_SELCHANGE)
    {
        g_lastSelText.clear();
        for (size_t i = 0; i < g_sLastCustomHighlightStrings.size(); ++i)
            g_sLastCustomHighlightStrings[i].clear();
        if (g_pFindReplaceDlg != nullptr)
        {
            bool followTab = IsDlgButtonChecked(*g_pFindReplaceDlg, IDC_SEARCHFOLDERFOLLOWTAB) == BST_CHECKED;
            if (followTab)
                SetSearchFolderToCurrentDocument();
        }
    }
}

void CCmdFindReplace::OnDocumentClose(DocID id)
{
    if (g_pFindReplaceDlg != nullptr)
        g_pFindReplaceDlg->NotifyOnDocumentClose(id);
}

void CCmdFindReplace::OnDocumentSave(DocID id, bool saveAs)
{
    if (g_pFindReplaceDlg != nullptr)
        g_pFindReplaceDlg->NotifyOnDocumentSave(id, saveAs);
}

void CCmdFindReplace::SetSearchFolderToCurrentDocument() const
{
    if (g_pFindReplaceDlg != nullptr)
    {
        HWND hFindReplaceDlg = *g_pFindReplaceDlg;
        if (hFindReplaceDlg != nullptr)
        {
            if (this->HasActiveDocument())
            {
                const auto&  doc    = this->GetActiveDocument();
                std::wstring folder = CPathUtils::GetParentDirectory(doc.m_path);
                g_pFindReplaceDlg->SetSearchFolder(folder);
            }
        }
    }
}

bool CCmdFindNext::Execute()
{
    if (g_findString.empty())
    {
        CBPBaseDialog::FlashWindow(GetHwnd());
        return true;
    }
    Sci_TextToFind ttf = {0};
    ttf.chrg.cpMin     = static_cast<Sci_PositionCR>(Scintilla().CurrentPos());
    ttf.chrg.cpMax     = static_cast<Sci_PositionCR>(Scintilla().Length());
    ttf.lpstrText      = g_findString.c_str();
    auto findRet       = Scintilla().FindText(g_searchFlags, &ttf);
    if (findRet == -1)
    {
        // Retry from the start of the doc.
        ttf.chrg.cpMax = ttf.chrg.cpMin;
        ttf.chrg.cpMin = 0;
        findRet        = Scintilla().FindText(g_searchFlags, &ttf);
    }
    if (findRet >= 0)
        Center(ttf.chrgText.cpMin, ttf.chrgText.cpMax);
    else
        CBPBaseDialog::FlashWindow(GetHwnd());
    return true;
}

bool CCmdFindPrev::Execute()
{
    if (g_findString.empty())
    {
        CBPBaseDialog::FlashWindow(GetHwnd());
        return true;
    }

    Sci_TextToFind ttf = {0};
    ttf.chrg.cpMin     = static_cast<Sci_PositionCR>(Scintilla().CurrentPos());
    if (ttf.chrg.cpMin > 0)
        ttf.chrg.cpMin--;
    ttf.chrg.cpMax = 0;
    ttf.lpstrText  = g_findString.c_str();
    if ((g_searchFlags & Scintilla::FindOption::RegExp) != Scintilla::FindOption::None)
    {
        // in regex mode, always search forwards
        ttf.chrg.cpMin = static_cast<Sci_PositionCR>(Scintilla().CurrentPos());
        ttf.chrg.cpMax = static_cast<Sci_PositionCR>(Scintilla().Length());
    }
    sptr_t findRet = Scintilla().FindText(g_searchFlags, &ttf);
    if (findRet == -1)
    {
        // Retry from the end of the doc.
        ttf.chrg.cpMax = ttf.chrg.cpMin + 1;
        ttf.chrg.cpMin = static_cast<Sci_PositionCR>(Scintilla().Length());
        if ((g_searchFlags & Scintilla::FindOption::RegExp) != Scintilla::FindOption::None)
        {
            ttf.chrg.cpMax = ttf.chrg.cpMin;
            ttf.chrg.cpMin = 0;
        }
        findRet = Scintilla().FindText(g_searchFlags, &ttf);
    }
    if (findRet >= 0)
        Center(ttf.chrgText.cpMin, ttf.chrgText.cpMax);
    else
        CBPBaseDialog::FlashWindow(GetHwnd());
    return true;
}

bool CCmdFindSelectedNext::Execute()
{
    g_sHighlightString.clear();
    auto selTextLen = Scintilla().GetSelText(nullptr);
    if (selTextLen < 1)
    {
        DocScrollUpdate();
        return false;
    }
    std::string selText = GetSelectedText(SelectionHandling::None);
    if (selText.empty())
    {
        DocScrollUpdate();
        return false;
    }
    g_findString       = selText;
    g_sHighlightString = g_findString;
    // only use basic search flags
    g_searchFlags      = static_cast<Scintilla::FindOption>(static_cast<int>(g_searchFlags) & 0xFF);

    Sci_TextToFind ttf = {0};
    ttf.chrg.cpMin     = static_cast<Sci_PositionCR>(Scintilla().CurrentPos());
    ttf.chrg.cpMax     = static_cast<Sci_PositionCR>(Scintilla().Length());
    ttf.lpstrText      = g_findString.c_str();
    auto findRet       = Scintilla().FindText(g_searchFlags, &ttf);
    if (findRet == -1)
    {
        // Retry from the start of the doc.
        ttf.chrg.cpMax = ttf.chrg.cpMin;
        ttf.chrg.cpMin = 0;
        findRet        = Scintilla().FindText(g_searchFlags, &ttf);
    }
    if (findRet >= 0)
        Center(ttf.chrgText.cpMin, ttf.chrgText.cpMax);
    else
    {
        CBPBaseDialog::FlashWindow(GetHwnd());
    }
    DocScrollUpdate();
    return true;
}

bool CCmdFindSelectedPrev::Execute()
{
    g_sHighlightString.clear();
    auto selTextLen = Scintilla().GetSelText(nullptr);
    if (selTextLen < 1)
    {
        DocScrollUpdate();
        return false;
    }

    std::string selText = GetSelectedText(SelectionHandling::None);
    if (selText.empty())
    {
        DocScrollUpdate();
        return false;
    }
    g_findString       = selText;
    g_sHighlightString = g_findString;
    // only use basic search flags
    g_searchFlags      = static_cast<Scintilla::FindOption>(static_cast<int>(g_searchFlags) & 0xFF);

    Sci_TextToFind ttf = {0};
    ttf.chrg.cpMin     = static_cast<Sci_PositionCR>(Scintilla().CurrentPos());
    if (ttf.chrg.cpMin > 0)
        ttf.chrg.cpMin--;
    ttf.chrg.cpMax = 0;
    ttf.lpstrText  = g_findString.c_str();
    auto findRet   = Scintilla().FindText(g_searchFlags, &ttf);
    if (findRet == -1)
    {
        // retry from the end of the doc
        ttf.chrg.cpMax = ttf.chrg.cpMin + 1;
        ttf.chrg.cpMin = static_cast<Sci_PositionCR>(Scintilla().Length());
        findRet        = Scintilla().FindText(g_searchFlags, &ttf);
    }
    if (findRet >= 0)
        Center(ttf.chrgText.cpMin, ttf.chrgText.cpMax);
    else
        CBPBaseDialog::FlashWindow(GetHwnd());
    DocScrollUpdate();
    return true;
}

bool CCmdFindInFolder::Execute()
{
    if (!g_pFindReplaceDlg)
        g_pFindReplaceDlg = std::make_unique<CFindReplaceDlg>(m_pMainWindow);
    g_pFindReplaceDlg->FindText(true);
    return true;
}

bool CCmdFindFile::Execute()
{
    findReplaceFindFile(m_pMainWindow, L"");

    return true;
}

bool CCmdCustomMark1::Execute()
{
    g_sCustomHighlightStrings[0] = GetSelectedText(SelectionHandling::None);
    g_sLastCustomHighlightStrings[0].clear();
    DocScrollUpdate();
    return true;
}
bool CCmdCustomMark2::Execute()
{
    g_sCustomHighlightStrings[1] = GetSelectedText(SelectionHandling::None);
    g_sLastCustomHighlightStrings[1].clear();
    DocScrollUpdate();
    return true;
}
bool CCmdCustomMark3::Execute()
{
    g_sCustomHighlightStrings[2] = GetSelectedText(SelectionHandling::None);
    g_sLastCustomHighlightStrings[2].clear();
    DocScrollUpdate();
    return true;
}
bool CCmdCustomMark4::Execute()
{
    g_sCustomHighlightStrings[3] = GetSelectedText(SelectionHandling::None);
    g_sLastCustomHighlightStrings[3].clear();
    DocScrollUpdate();
    return true;
}
bool CCmdCustomMarkClearAll::Execute()
{
    for (size_t i = 0; i < g_sCustomHighlightStrings.size(); ++i)
    {
        g_sCustomHighlightStrings[i].clear();
        g_sLastCustomHighlightStrings[i].clear();
    }
    DocScrollUpdate();
    return true;
}

void findReplaceFinish()
{
    g_pFindReplaceDlg.reset();
}

void findReplaceFindText(void* mainWnd)
{
    if (!g_pFindReplaceDlg)
        g_pFindReplaceDlg = std::make_unique<CFindReplaceDlg>(mainWnd);
    g_pFindReplaceDlg->FindText();
}

void findReplaceFindFile(void* mainWnd, const std::wstring& fileName)
{
    if (!g_pFindReplaceDlg)
        g_pFindReplaceDlg = std::make_unique<CFindReplaceDlg>(mainWnd);
    g_pFindReplaceDlg->FindFile(fileName);
}

void findReplaceFindFunction(void* mainWnd, const std::wstring& functionName)
{
    if (!g_pFindReplaceDlg)
        g_pFindReplaceDlg = std::make_unique<CFindReplaceDlg>(mainWnd);
    g_pFindReplaceDlg->FindFunction(functionName);
}
