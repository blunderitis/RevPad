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

void CMainWindow::CopyCurDocPathToClipboard() const
{
    auto id = m_tabBar.GetCurrentTabId();
    if (m_docManager.HasDocumentID(id))
    {
        const auto& doc = m_docManager.GetDocumentFromID(id);
        WriteAsciiStringToClipboard(doc.m_path.c_str(), *this);
    }
}

void CMainWindow::CopyCurDocNameToClipboard() const
{
    auto id = m_tabBar.GetCurrentTabId();
    if (m_docManager.HasDocumentID(id))
    {
        const auto& doc = m_docManager.GetDocumentFromID(id);
        WriteAsciiStringToClipboard(CPathUtils::GetFileName(doc.m_path).c_str(), *this);
    }
}

void CMainWindow::CopyCurDocDirToClipboard() const
{
    auto id = m_tabBar.GetCurrentTabId();
    if (m_docManager.HasDocumentID(id))
    {
        const auto& doc = m_docManager.GetDocumentFromID(id);
        WriteAsciiStringToClipboard(CPathUtils::GetParentDirectory(doc.m_path).c_str(), *this);
    }
}

void CMainWindow::ShowCurDocInExplorer() const
{
    auto id = m_tabBar.GetCurrentTabId();
    if (m_docManager.HasDocumentID(id))
    {
        const auto& doc                    = m_docManager.GetDocumentFromID(id);
        PCIDLIST_ABSOLUTE __unaligned pidl = ILCreateFromPath(doc.m_path.c_str());
        if (pidl)
        {
            SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
            CoTaskMemFree(static_cast<LPVOID>(const_cast<PIDLIST_ABSOLUTE>(pidl)));
        }
    }
}

void CMainWindow::ShowCurDocExplorerProperties() const
{
    auto id = m_tabBar.GetCurrentTabId();
    if (m_docManager.HasDocumentID(id))
    {
        // This creates an ugly exception dialog on my machine in debug mode
        // but it seems to work anyway.
        const auto&      doc  = m_docManager.GetDocumentFromID(id);
        SHELLEXECUTEINFO info = {sizeof(SHELLEXECUTEINFO)};
        info.lpVerb           = L"properties";
        info.lpFile           = doc.m_path.c_str();
        info.nShow            = SW_NORMAL;
        info.fMask            = SEE_MASK_INVOKEIDLIST;
        info.hwnd             = *this;
        ShellExecuteEx(&info);
    }
}

void CMainWindow::HandleClipboardUpdate()
{
    CCommandHandler::Instance().OnClipboardChanged();
    std::wstring s;
    if (IsClipboardFormatAvailable(CF_UNICODETEXT))
    {
        CClipboardHelper clipboard;
        if (clipboard.Open(*this))
        {
            HANDLE hData = GetClipboardData(CF_UNICODETEXT);
            if (hData)
            {
                LPCWSTR lptStr = static_cast<LPCWSTR>(GlobalLock(hData));
                OnOutOfScope(
                    GlobalUnlock(hData););
                if (lptStr != nullptr)
                    s = lptStr;
            }
        }
    }
    if (!s.empty())
    {
        std::wstring sTrimmed = s;
        CStringUtils::trim(sTrimmed);
        if (!sTrimmed.empty())
        {
            for (auto it = m_clipboardHistory.cbegin(); it != m_clipboardHistory.cend(); ++it)
            {
                if (it->compare(s) == 0)
                {
                    m_clipboardHistory.erase(it);
                    break;
                }
            }
            m_clipboardHistory.push_front(std::move(s));
        }
    }

    size_t maxsize = static_cast<size_t>(CIniSettings::Instance().GetInt64(L"clipboard", L"maxhistory", 20));
    if (m_clipboardHistory.size() > maxsize)
        m_clipboardHistory.pop_back();
}

void CMainWindow::PasteHistory()
{
    if (!m_clipboardHistory.empty())
    {
        // create a context menu with all the items in the clipboard history
        HMENU hMenu = CreatePopupMenu();
        if (hMenu)
        {
            OnOutOfScope(
                DestroyMenu(hMenu););
            size_t pos = m_editor.Scintilla().CurrentPos();
            POINT  pt{};
            pt.x = static_cast<LONG>(m_editor.Scintilla().PointXFromPosition(pos));
            pt.y = static_cast<LONG>(m_editor.Scintilla().PointYFromPosition(pos));
            ClientToScreen(m_editor, &pt);
            int    index   = 1;
            size_t maxsize = static_cast<size_t>(CIniSettings::Instance().GetInt64(L"clipboard", L"maxuilength", 40));
            for (const auto& s : m_clipboardHistory)
            {
                std::wstring sf = s;
                SearchReplace(sf, L"\t", L" ");
                SearchReplace(sf, L"\n", L" ");
                SearchReplace(sf, L"\r", L" ");
                CStringUtils::trim(sf);
                // remove unnecessary whitespace inside the string
                std::wstring::iterator newEnd = std::unique(sf.begin(), sf.end(), [](wchar_t lhs, wchar_t rhs) -> bool {
                    return (lhs == ' ' && rhs == ' ');
                });
                sf.erase(newEnd, sf.end());

                AppendMenu(hMenu, MF_ENABLED, index, sf.substr(0, maxsize).c_str());
                ++index;
            }
            int selIndex = TrackPopupMenu(hMenu, TPM_LEFTALIGN | TPM_RETURNCMD, pt.x, pt.y, 0, m_editor, nullptr);
            if (selIndex > 0)
            {
                index = 1;
                for (const auto& s : m_clipboardHistory)
                {
                    if (index == selIndex)
                    {
                        WriteAsciiStringToClipboard(s.c_str(), *this);
                        m_editor.Scintilla().Paste();
                        break;
                    }
                    ++index;
                }
            }
        }
    }
}

// Show Tool Tips and colors for colors and numbers and their
// conversions to hex octal etc.
// e.g. 0xF0F hex == 3855 decimal == 07417 octal.
bool CMainWindow::DismissKeyboardDefinitionPreview()
{
    if (!m_keyboardPreview || !m_editor.Scintilla().CallTipActive())
        return false;
    m_editor.Scintilla().CallTipCancel();
    m_keyboardPreview = false;
    return true;
}

void CMainWindow::ShowDefinitionPreview(sptr_t position, const char* text, bool fromHover)
{
    DismissDeletedCodePreview();
    m_keyboardPreview = !fromHover;
    m_editor.Scintilla().CallTipShow(position, text);
}

void CMainWindow::HandleDwellStart(const SCNotification& scn)
{
    if (m_deletedCodePreview.active(m_editor.Scintilla())) return;
    DismissDeletedCodePreview();
    if (m_keyboardPreview && m_editor.Scintilla().CallTipActive())
        return;
    m_keyboardPreview = false;
    // Note style will be zero if no style or past end of the document.
    if ((scn.position >= 0) && (m_editor.Scintilla().IndicatorValueAt(INDIC_URLHOTSPOT, scn.position)))
    {
        if (CIniSettings::Instance().GetInt64(L"View", L"urltooltip", 1) == 0)
            return;
        static int lastDwellPosX = -1;
        static int lastDwellPosY = -1;
        const int  pixelMargin   = CDPIAware::Instance().Scale(*this, 4);
        // an url hotspot
        // find start of url
        auto       startPos      = scn.position;
        auto       endPos        = scn.position;
        auto       lineStartPos  = m_editor.Scintilla().PositionFromPoint(0, scn.y);
        if (!m_editor.Scintilla().IndicatorValueAt(INDIC_URLHOTSPOT, startPos))
        {
            startPos     = m_editor.Scintilla().PositionFromPoint(scn.x, scn.y + pixelMargin);
            endPos       = startPos;
            lineStartPos = m_editor.Scintilla().PositionFromPoint(0, scn.y + pixelMargin);
            if (!m_editor.Scintilla().IndicatorValueAt(INDIC_URLHOTSPOT, startPos))
            {
                m_editor.Scintilla().CallTipCancel();
                lastDwellPosX = -1;
                lastDwellPosY = -1;
                return;
            }
        }
        while (startPos && m_editor.Scintilla().IndicatorValueAt(INDIC_URLHOTSPOT, startPos))
            --startPos;
        ++startPos;
        // find end of url
        auto docEnd = m_editor.Scintilla().Length();
        while (endPos < docEnd && m_editor.Scintilla().IndicatorValueAt(INDIC_URLHOTSPOT, endPos))
            ++endPos;
        --endPos;

        ResString          str(g_hRes, IDS_HOWTOOPENURL);
        std::string        strA = CUnicodeUtils::StdGetUTF8(str);
        std::istringstream is(strA);
        std::string        part;
        size_t             lineLength = 0;
        while (getline(is, part, '\n'))
            lineLength = max(lineLength, part.size());
        auto cursorPos = m_editor.Scintilla().PositionFromPoint(scn.x, scn.y);
        auto tipPos    = cursorPos - static_cast<sptr_t>(lineLength) / 2;
        tipPos         = max(lineStartPos, tipPos);
        if (m_editor.Scintilla().CallTipActive() && m_editor.Scintilla().CallTipPosStart() == tipPos)
            return;
        lastDwellPosX = scn.x;
        lastDwellPosY = scn.y;
        m_editor.Scintilla().CallTipShow(tipPos, strA.c_str());
        return;
    }

    if (CIniSettings::Instance().GetInt64(L"View", L"numtooltip", 1) == 0)
        return;

    auto getPos = [&]() -> POINT {
        auto  msgPos     = GetMessagePos();
        POINT pt         = {GET_X_LPARAM(msgPos), GET_Y_LPARAM(msgPos)};
        auto  lineHeight = m_editor.Scintilla().TextHeight(0);
        pt.y -= lineHeight;
        return pt;
    };
    // try the users real selection first
    std::string sWord    = m_editor.GetSelectedText(SelectionHandling::None);
    auto        selStart = m_editor.Scintilla().SelectionStart();
    auto        selEnd   = m_editor.Scintilla().SelectionEnd();

    if (sWord.empty() ||
        (scn.position > selEnd) || (scn.position < selStart))
    {
        auto wordCharsBuffer = m_editor.GetWordChars();
        OnOutOfScope(m_editor.Scintilla().SetWordChars(wordCharsBuffer.c_str()));

        m_editor.Scintilla().SetWordChars("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.,#");
        selStart = m_editor.Scintilla().WordStartPosition(scn.position, false);
        selEnd   = m_editor.Scintilla().WordEndPosition(scn.position, false);
        sWord    = m_editor.GetTextRange(static_cast<long>(selStart), static_cast<long>(selEnd));
    }
    if (sWord.empty())
        return;

    // #RGB, #RRGGBB and eight-digit colors with alpha.
    if (sWord.front() == '#' && (sWord.size() == 4 || sWord.size() == 7 || sWord.size() == 9) &&
        sWord.find_first_not_of("0123456789abcdefABCDEF", 1) == std::string::npos)
    {
        COLORREF color = 0;
        auto digits = sWord.substr(1);
        const bool ok = digits.size() == 3 ? GDIHelpers::ShortHexStringToCOLORREF(digits, &color)
                                           : GDIHelpers::HexStringToCOLORREF(digits, &color);
        if (ok)
        {
            // Don't display hex with # as that means web color hex triplet
            // Show as hex with 0x and show what it was parsed to.
            auto copyTip = CStringUtils::Format(
                L"RGB(%d, %d, %d)\nHex: 0x%06lX",
                GetRValue(color), GetGValue(color), GetBValue(color), static_cast<DWORD>(color));
            auto  sCallTip = copyTip;
            POINT pt       = getPos();
            m_custToolTip.ShowTip(pt, sCallTip, &color, copyTip);
            return;
        }
    }

    // See if the data looks like a pattern matching RGB(r,g,b) where each element
    // can be decimal, hex with leading 0x, or octal with leading 0, like C/C++.
    auto          wWord  = CUnicodeUtils::StdGetUnicode(sWord);
    const wchar_t rgb[]  = {L"RGB"};
    const size_t  rgbLen = wcslen(rgb);
    if (_wcsnicmp(wWord.c_str(), rgb, rgbLen) == 0)
    {
        constexpr auto maxRgbLength = sizeof("RGB(0xFF, 0xFF, 0xFF)") - 1;
        const auto limit = (std::min)(m_editor.Scintilla().Length(), selEnd + static_cast<Scintilla::Position>(maxRgbLength));
        while (selEnd < limit && m_editor.Scintilla().CharAt(selEnd) != ')')
            ++selEnd;
        if (selEnd >= limit)
            return;
        sWord = m_editor.GetTextRange(static_cast<long>(selStart), static_cast<long>(selEnd));
        wWord = CUnicodeUtils::StdGetUnicode(sWord);

        // Grab the data the between brackets that follows the word RGB,
        // if there looks to be 3 elements to it, try to parse each r,g,b element
        // as a number in decimal, hex or octal.
        if (wWord.size() < rgbLen)
            return;
        wWord.erase(0, rgbLen);
        CStringUtils::TrimLeadingAndTrailing(wWord, std::wstring(L"()"));
        int                       r = 0, g = 0, b = 0;
        std::vector<std::wstring> vec;
        stringtok(vec, wWord, true, L",");
        if (vec.size() == 3 &&
            CAppUtils::TryParse(vec[0].c_str(), r, false, 0, 0) &&
            CAppUtils::TryParse(vec[1].c_str(), g, false, 0, 0) &&
            CAppUtils::TryParse(vec[2].c_str(), b, false, 0, 0) &&
            r >= 0 && r <= 255 && g >= 0 && g <= 255 && b >= 0 && b <= 255)
        {
            // Display the item back as RGB(r,g,b) where each is decimal
            // (since they can already see any other element type that might have used,
            // so all decimal might mean more info)
            // and as a hex color triplet which is useful using # to indicate that.
            auto color   = RGB(r, g, b);
            auto copyTip = CStringUtils::Format(
                L"RGB(%d, %d, %d)\n#%02X%02X%02X\nHex: 0x%06lX",
                r, g, b, GetRValue(color), GetGValue(color), GetBValue(color), color);
            auto  sCallTip = copyTip;

            POINT pt       = getPos();
            m_custToolTip.ShowTip(pt, sCallTip, &color, copyTip);
            return;
        }
    }

    // Assume a number format determined by the string itself
    // and as recognized as a valid format according to strtoll:
    // e.g. 0xF0F hex == 3855 decimal == 07417 octal.
    // Use long long to yield more conversion range than say just long.
    char* ep         = nullptr;
    // 0 base means determine base from any format in the string.
    errno            = 0;
    int  radix       = 0;
    auto trimmedWord = CStringUtils::trim(CStringUtils::trim(CStringUtils::trim(sWord, L'('), L','), L')');
    if (trimmedWord.starts_with("0b"))
    {
        trimmedWord = trimmedWord.substr(2);
        radix       = 2;
    }
    long long number = strtoll(trimmedWord.c_str(), &ep, radix);
    // Be forgiving if given 100xyz, show 100, but
    // don't accept xyz100, show nothing.
    // Must convert some digits of string.
    if (errno == 0 && ep != trimmedWord.c_str() && *ep == 0)
    {
        auto      bs       = to_bit_wstring(number, true);
        auto      copyTip  = CStringUtils::Format(L"Dec: %lld\nHex: 0x%llX\nOct: %#llo\nBin: %s (%d digits)",
                                                  number, number, number, bs.c_str(), static_cast<int>(bs.size()));
        auto      sCallTip = copyTip;

        COLORREF  color    = 0;
        COLORREF* pColor   = nullptr;
        if (sWord.size() > 7)
        {
            // may be a color: 0xFF205090 or just 0x205090
            if (sWord[0] == '0' && (sWord[1] == 'x' || sWord[1] == 'X'))
            {
                BYTE r = (number >> 16) & 0xFF;
                BYTE g = (number >> 8) & 0xFF;
                BYTE b = number & 0xFF;
                color  = RGB(r, g, b) | (number & 0xFF000000);
                pColor = &color;
            }
        }
        POINT pt = getPos();
        m_custToolTip.ShowTip(pt, sCallTip, pColor, copyTip);
        return;
    }
    int  err       = 0;
    auto exprValue = previewExpression(sWord, &err);
    if (err)
    {
        auto wordCharsBuffer = m_editor.GetWordChars();
        OnOutOfScope(m_editor.Scintilla().SetWordChars(wordCharsBuffer.c_str()));

        m_editor.Scintilla().SetWordChars("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-+*/!%~()^_.,");
        selStart = m_editor.Scintilla().WordStartPosition(scn.position, false);
        selEnd   = m_editor.Scintilla().WordEndPosition(scn.position, false);
        sWord    = m_editor.GetTextRange(static_cast<long>(selStart), static_cast<long>(selEnd));
    }
    exprValue = previewExpression(sWord, &err);
    if (err == 0)
    {
        long long ulongVal = static_cast<long long>(exprValue);
        auto      sCallTip = CStringUtils::Format(L"Expr: %S\n-->\nVal: %f\nDec: %lld\nHex: 0x%llX\nOct: %#llo",
                                                  sWord.c_str(), exprValue, ulongVal, ulongVal, ulongVal);
        auto      copyTip  = CStringUtils::Format(L"Val: %f\nDec: %lld\nHex: 0x%llX\nOct: %#llo",
                                                  exprValue, ulongVal, ulongVal, ulongVal);
        POINT     pt       = getPos();
        m_custToolTip.ShowTip(pt, sCallTip, nullptr, copyTip);
    }
}

void CMainWindow::HandleGetDispInfo(int tab, LPNMTTDISPINFO lpNmtdi)
{
    POINT p;
    GetCursorPos(&p);
    ScreenToClient(*this, &p);
    HWND hWin = RealChildWindowFromPoint(*this, p);
    if (hWin == m_tabBar)
    {
        auto docId = m_tabBar.GetIDFromIndex(tab);
        if (docId.IsValid())
        {
            if (m_docManager.HasDocumentID(docId))
            {
                const auto& doc = m_docManager.GetDocumentFromID(docId);
                auto tip = doc.m_path + m_tabBar.gitMarkForTab(tab).Tooltip();
                m_tooltipBuffer = std::make_unique<wchar_t[]>(tip.size() + 1);
                wcscpy_s(m_tooltipBuffer.get(), tip.size() + 1, tip.c_str());
                lpNmtdi->lpszText = m_tooltipBuffer.get();
                lpNmtdi->hinst    = nullptr;
            }
        }
    }
}

LPARAM CMainWindow::HandleMouseMsg(const SCNotification& scn)
{
    switch (scn.modificationType)
    {
        case WM_LBUTTONDOWN:
        {
            if (scn.modifiers & SCMOD_CTRL)
            {
                if (m_editor.Scintilla().IndicatorValueAt(INDIC_URLHOTSPOT, scn.position))
                {
                    OpenUrlAtPos(scn.position);
                    return FALSE;
                }
            }
            SendMessage(*this, WM_TIMER, TIMER_DWELLEND, 0);
        }
        break;
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL:
        {
            if (scn.modifiers == SCMOD_SHIFT || scn.modificationType == WM_MOUSEHWHEEL)
            {
                static int delta = 0;
                delta += GET_WHEEL_DELTA_WPARAM(scn.wParam);
                auto charsToScroll = std::abs(delta / 40);
                for (int i = 0; i < charsToScroll; ++i)
                    SendMessage(m_editor, WM_HSCROLL, (scn.modificationType == WM_MOUSEHWHEEL ? delta > 0 : delta < 0) ? SB_LINERIGHT : SB_LINELEFT, 0);
                delta = delta % 40;
                return FALSE;
            }
        }
        default:
            break;
    }

    return TRUE;
}

bool CMainWindow::OpenUrlAtPos(Sci_Position pos)
{
    auto wordCharsBuffer = m_editor.GetWordChars();
    OnOutOfScope(m_editor.Scintilla().SetWordChars(wordCharsBuffer.c_str()));

    m_editor.Scintilla().SetWordChars("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-+.,:;?&@=/%#()");

    Sci_Position startPos = static_cast<Sci_Position>(m_editor.Scintilla().WordStartPosition(pos, false));
    Sci_Position endPos   = static_cast<Sci_Position>(m_editor.Scintilla().WordEndPosition(pos, false));

    m_editor.Scintilla().SetTargetStart(startPos);
    m_editor.Scintilla().SetTargetEnd(endPos);
    auto originalSearchFlags = m_editor.Scintilla().SearchFlags();
    OnOutOfScope(m_editor.Scintilla().SetSearchFlags(originalSearchFlags));

    m_editor.Scintilla().SetSearchFlags(Scintilla::FindOption::RegExp | Scintilla::FindOption::Cxx11RegEx);

    Sci_Position posFound = static_cast<Sci_Position>(m_editor.Scintilla().SearchInTarget(URL_REG_EXPR_LENGTH, URL_REG_EXPR));
    if (posFound != -1)
    {
        startPos = static_cast<Sci_Position>(m_editor.Scintilla().TargetStart());
        endPos   = static_cast<Sci_Position>(m_editor.Scintilla().TargetEnd());
    }
    else
        return false;
    std::string urlText = m_editor.GetTextRange(startPos, endPos);
    // This treatment would fail on some valid URLs where there's actually supposed to be a comma or parenthesis at the end.
    CStringUtils::TrimLeadingAndTrailing(urlText, std::vector<char>{',', ')', '('});
    std::wstring url = CUnicodeUtils::StdGetUnicode(urlText);
    SearchReplace(url, L"&amp;", L"&");

    ::ShellExecute(*this, L"open", url.c_str(), nullptr, nullptr, SW_SHOW);

    return true;
}

void CMainWindow::HandleSavePoint(const SCNotification& scn)
{
    auto docID = m_tabBar.GetCurrentTabId();
    if (m_docManager.HasDocumentID(docID))
    {
        auto& doc      = m_docManager.GetModDocumentFromID(docID);
        if (!doc.m_bTailing)
        {
            doc.m_bIsDirty = scn.nmhdr.code == SCN_SAVEPOINTLEFT;
            UpdateTab(docID);
        }
    }
}

void CMainWindow::HandleWriteProtectedEdit()
{
    // user tried to edit a readonly file: ask whether
    // to make the file writable
    auto docID = m_tabBar.GetCurrentTabId();
    if (m_docManager.HasDocumentID(docID))
    {
        auto& doc = m_docManager.GetModDocumentFromID(docID);
        if (!doc.m_bTailing && !doc.m_bIsWriteProtected && (doc.m_bIsReadonly || (m_editor.Scintilla().ReadOnly() != 0)))
        {
            // If the user really wants to edit despite it being read only, let them.
            if (AskToRemoveReadOnlyAttribute())
            {
                doc.m_bIsReadonly = false;
                UpdateTab(docID);
                m_editor.Scintilla().SetReadOnly(false);
                m_editor.Scintilla().SetSavePoint();
                m_editor.EnableChangeHistory();
            }
        }
    }
}

void CMainWindow::AddHotSpots() const
{
    auto firstVisibleLine = m_editor.Scintilla().FirstVisibleLine();
    auto startPos         = m_editor.Scintilla().PositionFromLine(m_editor.Scintilla().DocLineFromVisible(firstVisibleLine));
    auto linesOnScreen    = m_editor.Scintilla().LinesOnScreen();
    auto lineCount        = m_editor.Scintilla().LineCount();
    auto endPos           = m_editor.Scintilla().PositionFromLine(m_editor.Scintilla().DocLineFromVisible(firstVisibleLine + min(linesOnScreen, lineCount)));

    if (startPos < 0 || endPos < 0)
        return;
    // to speed up the search, first search for "://" without using the regex engine
    auto fStartPos        = startPos;
    auto fEndPos          = endPos;
    m_editor.Scintilla().SetSearchFlags(Scintilla::FindOption::None);
    m_editor.Scintilla().SetTargetStart(fStartPos);
    m_editor.Scintilla().SetTargetEnd(fEndPos);
    LRESULT posFoundColonSlash = m_editor.Scintilla().SearchInTarget(3, "://");
    while (posFoundColonSlash != -1)
    {
        // found a "://"
        auto lineFoundColonSlash = m_editor.Scintilla().LineFromPosition(posFoundColonSlash);
        startPos                 = m_editor.Scintilla().PositionFromLine(lineFoundColonSlash);
        endPos                   = m_editor.Scintilla().LineEndPosition(lineFoundColonSlash);
        fStartPos                = posFoundColonSlash + 1LL;

        m_editor.Scintilla().SetSearchFlags(Scintilla::FindOption::RegExp | Scintilla::FindOption::Cxx11RegEx);

        // 20 chars for the url protocol should be enough
        m_editor.Scintilla().SetTargetStart(max(startPos, posFoundColonSlash - 20));
        // urls longer than 2048 are not handled by browsers
        m_editor.Scintilla().SetTargetEnd(min(endPos, posFoundColonSlash + 2048));

        LRESULT posFound = m_editor.Scintilla().SearchInTarget(URL_REG_EXPR_LENGTH, URL_REG_EXPR);

        if (posFound != -1)
        {
            auto start        = m_editor.Scintilla().TargetStart();
            auto end          = m_editor.Scintilla().TargetEnd();
            auto foundTextLen = end - start;

            // reset indicators
            m_editor.Scintilla().SetIndicatorCurrent(INDIC_URLHOTSPOT);
            m_editor.Scintilla().IndicatorClearRange(start, foundTextLen);
            m_editor.Scintilla().IndicatorClearRange(start, foundTextLen - 1LL);

            m_editor.Scintilla().IndicatorFillRange(start, foundTextLen);
        }
        m_editor.Scintilla().SetTargetStart(fStartPos);
        m_editor.Scintilla().SetTargetEnd(fEndPos);
        m_editor.Scintilla().SetSearchFlags(Scintilla::FindOption::None);
        posFoundColonSlash = m_editor.Scintilla().SearchInTarget(3, "://");
    }
}

void CMainWindow::HandleUpdateUI(const SCNotification& scn)
{
    if (scn.updated & SC_UPDATE_V_SCROLL)
        m_editor.UpdateLineNumberWidth();
    if (scn.updated & SC_UPDATE_SELECTION)
        m_editor.SelectionUpdated();
    constexpr unsigned int uiFlags = SC_UPDATE_SELECTION |
                                     SC_UPDATE_H_SCROLL | SC_UPDATE_V_SCROLL;
    if ((scn.updated & uiFlags) != 0)
    {
        if ((scn.updated & SC_UPDATE_SELECTION) && (m_editor.Scintilla().Length() > 102400))
            SetTimer(*this, TIMER_SELCHANGE, 500, nullptr);
        else
            m_editor.MarkSelectedWord(false, false);
        SetTimer(*this, TIMER_CHECKLINES, 300, nullptr);
    }

    m_editor.MatchBraces(BraceMatch::Braces);
    m_editor.MatchTags();
    AddHotSpots();
    UpdateStatusBar(false);
}

void CMainWindow::IndentToLastLine() const
{
    auto curLine      = m_editor.GetCurrentLineNumber();
    auto lastLine     = curLine - 1;
    int  indentAmount = 0;
    // use the same indentation as the last line
    while (lastLine > 0 && (m_editor.Scintilla().LineEndPosition(lastLine) - m_editor.Scintilla().PositionFromLine(lastLine)) == 0)
        lastLine--;

    indentAmount = static_cast<int>(m_editor.Scintilla().LineIndentation(lastLine));

    if (indentAmount > 0)
    {
        Sci_CharacterRange cRange{};
        cRange.cpMin   = static_cast<Sci_PositionCR>(m_editor.Scintilla().SelectionStart());
        cRange.cpMax   = static_cast<Sci_PositionCR>(m_editor.Scintilla().SelectionEnd());
        auto posBefore = m_editor.Scintilla().LineIndentPosition(curLine);
        m_editor.Scintilla().SetLineIndentation(curLine, indentAmount);
        auto posAfter      = m_editor.Scintilla().LineIndentPosition(curLine);
        auto posDifference = posAfter - posBefore;
        if (posAfter > posBefore)
        {
            // Move selection on
            if (cRange.cpMin >= posBefore)
                cRange.cpMin += static_cast<Sci_PositionCR>(posDifference);
            if (cRange.cpMax >= posBefore)
                cRange.cpMax += static_cast<Sci_PositionCR>(posDifference);
        }
        else if (posAfter < posBefore)
        {
            // Move selection back
            if (cRange.cpMin >= posAfter)
            {
                if (cRange.cpMin >= posBefore)
                    cRange.cpMin += static_cast<Sci_PositionCR>(posDifference);
                else
                    cRange.cpMin = static_cast<Sci_PositionCR>(posAfter);
            }
            if (cRange.cpMax >= posAfter)
            {
                if (cRange.cpMax >= posBefore)
                    cRange.cpMax += static_cast<Sci_PositionCR>(posDifference);
                else
                    cRange.cpMax = static_cast<Sci_PositionCR>(posAfter);
            }
        }
        m_editor.Scintilla().SetSel(cRange.cpMin, cRange.cpMax);
    }
}

void CMainWindow::HandleAutoIndent(const SCNotification& scn) const
{
    if (m_bBlockAutoIndent)
        return;
    int eolMode = static_cast<int>(m_editor.Scintilla().EOLMode());

    if (((eolMode == SC_EOL_CRLF || eolMode == SC_EOL_LF) && scn.ch == '\n') ||
        (eolMode == SC_EOL_CR && scn.ch == '\r'))
    {
        IndentToLastLine();
    }
}

void CMainWindow::RefreshAnnotations()
{
    m_annotationsLastEndLine = 0;
    m_editor.Scintilla().AnnotationClearAll();
    SetTimer(*this, TIMER_CHECKLINES, 300, nullptr);
}
