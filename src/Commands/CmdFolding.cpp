// Part of RevPad, derived from BowPad.
//
// Copyright (C) 2015-2017, 2020-2022 - Stefan Kueng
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
#include "CmdFolding.h"
#include "ResString.h"
#include "StringUtils.h"
#include "UnicodeUtils.h"
#include "RevPad.h"

#include "../Folding.h"

namespace
{
int               g_marginWidth                     = -1;
constexpr wchar_t ShowFoldingMarginSettingSection[] = L"View";
constexpr wchar_t ShowFoldingMarginSettingName[]    = L"ShowFoldingMargin";

auto foldLabel()
{
    ResString text(g_hRes, IDS_FOLDTEXT);
    return [format = CUnicodeUtils::StdGetUTF8(text)](Scintilla::Line count) {
        return CStringUtils::Format(format.c_str(), static_cast<int>(count));
    };
}
} // namespace

CCmdFoldAll::CCmdFoldAll(void* obj)
    : ICommand(obj)
{
}

void CCmdFoldAll::AfterInit()
{
    InvalidateUICommand(UI_INVALIDATIONS_PROPERTY, &UI_PKEY_BooleanValue);
}

bool CCmdFoldAll::Execute()
{
    Folding::toggleLevel(Scintilla(), std::nullopt, foldLabel());
    return true;
}

CCmdFoldLevel::CCmdFoldLevel(UINT customId, void* obj)
    : ICommand(obj)
    , m_customId(customId)
    , m_customCmdId(cmdFoldLevel0 + customId)
{
}

bool CCmdFoldLevel::Execute()
{
    Folding::toggleLevel(Scintilla(), m_customId, foldLabel());
    return true;
}

CCmdInitFoldingMargin::CCmdInitFoldingMargin(void* obj)
    : ICommand(obj)
{
}

void CCmdInitFoldingMargin::AfterInit()
{
    InvalidateUICommand(UI_INVALIDATIONS_PROPERTY, &UI_PKEY_BooleanValue);
}

void CCmdInitFoldingMargin::TabNotify(TBHDR* ptbHdr)
{
    // Switching to this document.
    if (ptbHdr->hdr.code == TCN_SELCHANGE)
    {
        // Effectively query the margin width once and remember it.
        // Turning folding off sets the width to 0. Turning folding on restores the width to this saved value.
        if (g_marginWidth == -1)
            g_marginWidth = Scintilla().MarginWidthN(SC_MARGIN_BACK);

        bool isOn       = Scintilla().MarginWidthN(SC_MARGIN_BACK) > 0;
        bool shouldBeOn = CIniSettings::Instance().GetInt64(
                              ShowFoldingMarginSettingSection, ShowFoldingMarginSettingName, g_marginWidth > 0 ? 1 : 0) != 0;
        if (isOn != shouldBeOn)
            Scintilla().SetMarginWidthN(SC_MARGIN_BACK, shouldBeOn ? g_marginWidth : 0);
    }
}

void CCmdInitFoldingMargin::ScintillaNotify(SCNotification* pScn)
{
    if (pScn->nmhdr.code != SCN_MARGINCLICK || pScn->margin != SC_MARGE_FOLDER)
        return;
    const auto line = Scintilla().LineFromPosition(pScn->position);
    Folding::click(Scintilla(), line, (pScn->modifiers & SCMOD_CTRL) != 0,
                   (pScn->modifiers & SCMOD_SHIFT) != 0, foldLabel());
}

bool CCmdInitFoldingMargin::Execute()
{
    return true;
}

CCmdFoldingOn::CCmdFoldingOn(void* obj)
    : ICommand(obj)
{
}

void CCmdFoldingOn::AfterInit()
{
    InvalidateUICommand(UI_INVALIDATIONS_PROPERTY, &UI_PKEY_BooleanValue);
}

bool CCmdFoldingOn::Execute()
{
    bool isOn = Scintilla().MarginWidthN(SC_MARGIN_BACK) > 0;
    if (!isOn)
    {
        Scintilla().SetMarginWidthN(SC_MARGIN_BACK, g_marginWidth);
        CIniSettings::Instance().SetInt64(ShowFoldingMarginSettingSection, ShowFoldingMarginSettingName, 1);
    }
    return true;
}

CCmdFoldingOff::CCmdFoldingOff(void* obj)
    : ICommand(obj)
{
}

void CCmdFoldingOff::AfterInit()
{
    InvalidateUICommand(UI_INVALIDATIONS_PROPERTY, &UI_PKEY_BooleanValue);
}

bool CCmdFoldingOff::Execute()
{
    bool isOn = Scintilla().MarginWidthN(SC_MARGIN_BACK) > 0;
    if (isOn)
    {
        Scintilla().FoldAll(Scintilla::FoldAction::Expand);
        Scintilla().SetMarginWidthN(SC_MARGIN_BACK, 0);
        CIniSettings::Instance().SetInt64(ShowFoldingMarginSettingSection, ShowFoldingMarginSettingName, 0);
    }
    return true;
}
