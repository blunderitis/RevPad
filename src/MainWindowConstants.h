#pragma once

extern IUIFramework* g_pFramework;

inline std::wstring WorkspaceHeaderLabel(const std::wstring& path, bool expanded)
{
    std::wstring name = CPathUtils::GetFileName(path);
    if (name.empty()) name = path;
    return (expanded ? L"\u25BE " : L"\u25B8 ") + name + L"   " + path;
}


constexpr COLORREF folderColors[] = {
    RGB(177, 199, 253),
    RGB(221, 253, 177),
    RGB(253, 177, 243),
    RGB(177, 253, 240),
    RGB(253, 218, 177),
    RGB(196, 177, 253),
    RGB(180, 253, 177),
    RGB(253, 177, 202),
    RGB(177, 225, 253),
    RGB(247, 253, 177),
};
constexpr int                 MAX_FOLDERCOLORS                   = static_cast<int>(std::size(folderColors));

constexpr int                 STATUSBAR_DOC_TYPE                 = 0;
constexpr int                 STATUSBAR_CUR_POS                  = 1;
constexpr int                 STATUSBAR_SEL                      = 2;
constexpr int                 STATUSBAR_EDITORCONFIG             = 3;
constexpr int                 STATUSBAR_EOL_FORMAT               = 4;
constexpr int                 STATUSBAR_TABSPACE                 = 5;
// ReSharper disable once CppInconsistentNaming
constexpr int                 STATUSBAR_R2L                      = 6;
constexpr int                 STATUSBAR_UNICODE_TYPE             = 7;
constexpr int                 STATUSBAR_TYPING_MODE              = 8;
constexpr int                 STATUSBAR_CAPS                     = 9;
constexpr int                 STATUSBAR_TABS                     = 10;
constexpr int                 STATUSBAR_ZOOM                     = 11;

constexpr char                URL_REG_EXPR[]                     = {"\\b[A-Za-z+]{3,9}://[A-Za-z0-9_\\-+~.:?&@=/%#,;{}()[\\]|*!\\\\]+\\b"};
constexpr size_t              URL_REG_EXPR_LENGTH                = _countof(URL_REG_EXPR) - 1;

constexpr int TIMER_SCHEME_COLOUR = 107;
constexpr int                 TIMER_DRAFTS                       = 106;
constexpr UINT                WM_TABWINDOWREADY                 = WM_APP + 21;
constexpr int                 TIMER_GITSTATUS                    = 105;
constexpr int                 TIMER_UPDATECHECK                  = 101;
constexpr int                 TIMER_SELCHANGE                    = 102;
constexpr int                 TIMER_CHECKLINES                   = 103;
constexpr int                 TIMER_DWELLEND                     = 104;
