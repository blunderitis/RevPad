// Part of RevPad, derived from BowPad.
//
// Copyright (C) 2013-2017, 2021 - Stefan Kueng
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
#include "CmdBlanks.h"
#include "../Whitespace.h"

bool CCmdTrim::Execute()
{
    return editWhitespace(Scintilla(), WhitespaceEdit::Trim);
}

bool CCmdTabs2Spaces::Execute()
{
    return editWhitespace(Scintilla(), WhitespaceEdit::TabsToSpaces);
}

bool CCmdSpaces2Tabs::Execute()
{
    return editWhitespace(Scintilla(), WhitespaceEdit::SpacesToTabs);
}
