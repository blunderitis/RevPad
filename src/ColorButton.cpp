// Part of RevPad, derived from BowPad.
//
// Copyright (C) 2013, 2016, 2020.2021 - Stefan Kueng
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
#include "ColorButton.h"
#include <StringUtils.h>

#include <Commdlg.h>
#include <wingdi.h>

namespace
{
COLORREF g_acrCustClr[16] = {};

// The common colour chooser exposes HSL followed by RGB edit controls.
constexpr size_t colorEditCount = 6;
static BOOL CALLBACK collectColorEdits(HWND hwnd, LPARAM data)
{
    wchar_t name[16];
    if (GetClassName(hwnd, name, _countof(name)) && !_wcsicmp(name, L"Edit"))
        reinterpret_cast<std::vector<HWND>*>(data)->push_back(hwnd);
    return TRUE;
}
} // namespace

CColorButton::CColorButton()
{
}

CColorButton::~CColorButton()
{
}

bool CColorButton::ConvertToColorButton(HWND hwndCtl)
{
    // Subclass the existing control.
    m_pfnOrigCtlProc = reinterpret_cast<WNDPROC>(GetWindowLongPtr(hwndCtl, GWLP_WNDPROC));
    SetWindowLongPtr(hwndCtl, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(_ColorButtonProc));
    SetWindowLongPtr(hwndCtl, GWLP_USERDATA, reinterpret_cast<LPARAM>(this));
    m_hwnd = hwndCtl;
    return true;
}

BOOL CColorButton::ConvertToColorButton(HWND hwndParent, UINT uiCtlId)
{
    m_ctlId = uiCtlId;
    return ConvertToColorButton(GetDlgItem(hwndParent, uiCtlId));
}

LRESULT CALLBACK CColorButton::_ColorButtonProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    CColorButton* pColorButton = GetObjectFromWindow(hwnd);
    switch (message)
    {
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC         hdc = BeginPaint(hwnd, &ps);
            RECT        rc;
            GetClientRect(hwnd, &rc);
            SetBkColor(hdc, pColorButton->m_color);
            ExtTextOut(hdc, rc.left, rc.top, ETO_CLIPPED | ETO_OPAQUE, &rc, L"", 0, nullptr);
            EndPaint(hwnd, &ps);
            return 0L;
        }
        case WM_ERASEBKGND:
            return TRUE;
        case WM_KEYUP:
        {
            if (wParam != VK_SPACE)
                break;
        }
            [[fallthrough]];
        case WM_LBUTTONUP:
        {
            CHOOSECOLOR cc  = {0};
            cc.lStructSize  = sizeof(CHOOSECOLOR);
            cc.hwndOwner    = hwnd;
            cc.rgbResult    = pColorButton->m_color;
            cc.lpCustColors = g_acrCustClr;
            cc.lCustData    = reinterpret_cast<LPARAM>(pColorButton);
            cc.lpfnHook     = CCHookProc;
            cc.Flags        = CC_ANYCOLOR | CC_RGBINIT | CC_ENABLEHOOK | CC_FULLOPEN;

            if (ChooseColor(&cc) != FALSE)
            {
                pColorButton->m_dialogResult = ColorButtonDialogResult::Ok;
            }
            else if (pColorButton->m_hasLastColor)
            {
                pColorButton->SetColor(cc.rgbResult);
                pColorButton->m_dialogResult = ColorButtonDialogResult::Cancel;
                SendMessage(GetParent(hwnd), WM_COMMAND, pColorButton->m_ctlId, reinterpret_cast<LPARAM>(hwnd));
            }
            return 0;
        }
        case WM_DESTROY:
            SetWindowLongPtr(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(pColorButton->m_pfnOrigCtlProc));
            break;
        default:
            break;
    }

    return CallWindowProc(pColorButton->m_pfnOrigCtlProc, hwnd, message, wParam, lParam);
}

void CColorButton::SetColor(COLORREF clr)
{
    m_color = clr;
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

// This function is attempts to hijack and hack the standard basic Windows
// Color Control into allow repeated colors to be selected without having
// to press OK each time. Each selection initiates a WM_COMMAND.
// If Cancel is chosen, a WM_COMMAND is sent that undoes the previous color set.
// The logic in this function is based on an idea from this article:
// http://stackoverflow.com/questions/16583139/get-color-property-while-colordialog-still-open-before-confirming-the-dialog
// As the article states, it is questionable to do what we do in this function
// as the code i subject to break if the Windows Color Control changes
// in the future.

UINT_PTR CALLBACK CColorButton::CCHookProc(
    _In_ HWND   hDlg,
    _In_ UINT   uiMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam)
{
    UNREFERENCED_PARAMETER(wParam);
    switch (uiMsg)
    {
        case WM_INITDIALOG:
        {
            const CHOOSECOLOR& cc = *reinterpret_cast<CHOOSECOLOR*>(lParam);
            // Crude attempt to assert this data slot isn't used by anybody but us.
            assert(GetWindowLongPtr(hDlg, GWLP_USERDATA) == static_cast<LONG_PTR>(0));
            SetWindowLongPtr(hDlg, GWLP_USERDATA, cc.lCustData);
            CColorButton* pColorBtn  = reinterpret_cast<CColorButton*>(cc.lCustData);
            pColorBtn->m_colorEdits.clear();
            EnumChildWindows(hDlg, collectColorEdits, reinterpret_cast<LPARAM>(&pColorBtn->m_colorEdits));
        }
        break;
        case WM_CTLCOLOREDIT:
        {
            auto* pColorButton = GetObjectFromWindow(hDlg);
            if (!pColorButton || pColorButton->m_colorEdits.size() != colorEditCount)
                return 0;
            BYTE rgb[3];
            for (size_t i = 0; i < _countof(rgb); ++i)
            {
                const auto edit = pColorButton->m_colorEdits[colorEditCount - _countof(rgb) + i];
                BOOL ok = FALSE;
                auto value = GetDlgItemInt(GetParent(edit), GetDlgCtrlID(edit), &ok, FALSE);
                if (!ok || value > UCHAR_MAX)
                    return 0;
                rgb[i] = static_cast<BYTE>(value);
            }
            const auto color = RGB(rgb[0], rgb[1], rgb[2]);
            if (!pColorButton->m_hasLastColor || color != pColorButton->m_lastColor)
            {
                pColorButton->m_lastColor    = color;
                pColorButton->m_hasLastColor = true;
#ifdef _DEBUG
                std::wstring msg = CStringUtils::Format(L"RGB(%d,%d,%d)\n",
                                                        static_cast<int>(GetRValue(color)),
                                                        static_cast<int>(GetGValue(color)),
                                                        static_cast<int>(GetBValue(color)));
                OutputDebugString(msg.c_str());
#endif
                pColorButton->SetColor(color);
                SendMessage(GetParent(hDlg), WM_COMMAND,
                            pColorButton->m_ctlId, reinterpret_cast<LPARAM>(GetParent(hDlg)));
            }
            break;
        }
        default:
            break;
    }
    return 0;
}
