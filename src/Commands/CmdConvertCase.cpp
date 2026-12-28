// Part of RevPad, derived from BowPad.
//
// Copyright (C) 2013-2014, 2016-2018, 2020-2021 - Stefan Kueng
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
#include "CmdConvertCase.h"
#include "UnicodeUtils.h"

#include <functional>

bool ChangeCase(Scintilla::ScintillaCall&                  scintillaCall,
                std::function<void(std::wstring& selText)> changeFunc)
{
    scintillaCall.BeginUndoAction();

    auto numSelections = scintillaCall.Selections();
    for (decltype(numSelections) i = 0; i < numSelections; ++i)
    {
        auto selStart = scintillaCall.SelectionNStart(i);
        auto selEnd   = scintillaCall.SelectionNEnd(i);

        if ((selStart == selEnd) && (numSelections == 1))
        {
            auto curLine = scintillaCall.LineFromPosition(scintillaCall.CurrentPos());
            selStart     = scintillaCall.PositionFromLine(curLine);
            selEnd       = scintillaCall.LineEndPosition(curLine);
        }

        const auto text = scintillaCall.StringOfRange({selStart, selEnd});
        std::wstring selText = CUnicodeUtils::StdGetUnicode(text, false);
        if (!text.empty() && selText.empty()) continue;
        changeFunc(selText);
        std::string sUpper = CUnicodeUtils::StdGetUTF8(selText, false);
        if (!text.empty() && sUpper.empty()) continue;

        scintillaCall.SetTargetStart(selStart);
        scintillaCall.SetTargetEnd(selEnd);
        scintillaCall.ReplaceTarget(sUpper);
        scintillaCall.SetSelectionNStart(i, selStart);
        scintillaCall.SetSelectionNEnd(i, selStart + sUpper.size());
    }
    scintillaCall.EndUndoAction();

    return true;
}

bool CCmdConvertUppercase::Execute()
{
    return ChangeCase(CCmdConvertUppercase::Scintilla(), [](auto& selText) { CharUpperBuffW(selText.data(), static_cast<DWORD>(selText.size())); });
}

bool CCmdConvertLowercase::Execute()
{
    return ChangeCase(CCmdConvertLowercase::Scintilla(), [](auto& selText) { CharLowerBuffW(selText.data(), static_cast<DWORD>(selText.size())); });
}
