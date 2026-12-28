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
#include "Review/ScannerPlatform.h"
#include "Indentation.h"
#include "ControlCharacterDisplay.h"
#include "CaptureIndicators.h"
#include "AutoBraces.h"
#include "ScintillaWnd.h"
#include "BraceNavigation.h"
#include "RevPadUI.h"
#include "CommandHandler.h"
#include "DarkModeHelper.h"
#include "DocScroll.h"
#include "Document.h"
#include "DPIAware.h"
#include "Lexilla.h"
#include "LexStyles.h"
#include "SyntaxPalette.h"
#include "StringUtils.h"
#include "Theme.h"
#include "UnicodeUtils.h"
#include "../ext/lexilla/lexlib/LexerModule.h"
#include "../ext/scintilla/include/ILexer.h"
#include "../ext/scintilla/include/ScintillaStructures.h"

#include <chrono>
#include <UIRibbon.h>
#include <UIRibbonPropertyHelpers.h>
#include <uxtheme.h>

constexpr Scintilla::AutomaticFold operator|(Scintilla::AutomaticFold a, Scintilla::AutomaticFold b) noexcept
{
    return static_cast<Scintilla::AutomaticFold>(static_cast<int>(a) | static_cast<int>(b));
}

constexpr Scintilla::EOLAnnotationVisible operator|(Scintilla::EOLAnnotationVisible a, Scintilla::EOLAnnotationVisible b) noexcept
{
    return static_cast<Scintilla::EOLAnnotationVisible>(static_cast<int>(a) | static_cast<int>(b));
}

constexpr Scintilla::FoldLevel operator|(Scintilla::FoldLevel a, Scintilla::FoldLevel b) noexcept
{
    return static_cast<Scintilla::FoldLevel>(static_cast<int>(a) | static_cast<int>(b));
}

extern IUIFramework*        g_pFramework;
extern std::string          g_sHighlightString;  // from CmdFindReplace
extern sptr_t               g_searchMarkerCount; // from CmdFindReplace
extern Lexilla::LexerModule lmSimple;
extern Lexilla::LexerModule lmLog;
extern Lexilla::LexerModule lmSnippets;
extern Lexilla::LexerModule lmAhk;

constexpr int               TIM_HIDECURSOR                 = 101;
constexpr int               TIM_BRACEHIGHLIGHTTEXT         = 102;
constexpr int               TIM_BRACEHIGHLIGHTTEXTCLEAR    = 103;

void CScintillaWnd::MarkSelectedWord(bool clear, bool edit)
{
    if (edit || clear) lastStopPosition = 0;
    const auto visible = m_scintilla.FirstVisibleLine();
    const auto firstLine = m_scintilla.DocLineFromVisible(visible);
    const auto lastLine = m_scintilla.DocLineFromVisible(visible + m_scintilla.LinesOnScreen());
    auto                  startStylePos    = m_scintilla.PositionFromLine(firstLine);
    startStylePos                          = max(startStylePos, 0);
    auto endStylePos                       = m_scintilla.PositionFromLine(lastLine) + m_scintilla.LineLength(lastLine);
    if (endStylePos < 0)
        endStylePos = m_scintilla.Length();

    int len = endStylePos - startStylePos;
    if (len <= 0)
        return;

    // reset indicators
    m_scintilla.SetIndicatorCurrent(INDIC_SELECTION_MARK);
    m_scintilla.IndicatorClearRange(startStylePos, len);

    auto selSpan = m_scintilla.SelectionSpan();
    if (clear || selSpan.Length() == 0 )
    {
        lastSelText.clear();
        m_docScroll.Clear(DOCSCROLLTYPE_SELTEXT);
        m_selTextMarkerCount = 0;
        SendMessage(*this, WM_NCPAINT, static_cast<WPARAM>(1), 0);
        return;
    }
    auto sSelText     = m_scintilla.GetSelText();
    auto selTextLen   = sSelText.size();
    auto origSelStart = m_scintilla.SelectionStart();
    auto origSelEnd   = m_scintilla.SelectionEnd();
    auto selStartLine = m_scintilla.LineFromPosition(origSelStart);
    auto selEndLine   = m_scintilla.LineFromPosition(origSelEnd);
    if (selStartLine != selEndLine)
    {
        lastSelText.clear();
        m_docScroll.Clear(DOCSCROLLTYPE_SELTEXT);
        m_selTextMarkerCount = 0;
        SendMessage(*this, WM_NCPAINT, static_cast<WPARAM>(1), 0);
        return;
    }

    auto selStartPos = m_scintilla.SelectionStart();
    auto selEndPos   = m_scintilla.SelectionEnd();
    bool wholeWord   = (selStartPos == m_scintilla.WordStartPosition(selStartPos, true)) &&
                     (selEndPos == m_scintilla.WordEndPosition(selEndPos, true)) &&
                     (selEndPos == m_scintilla.WordEndPosition(selStartPos, true));
    auto origSelText = sSelText;
    if (origSelText.empty())
    {
        lastSelText.clear();
        m_docScroll.Clear(DOCSCROLLTYPE_SELTEXT);
        m_selTextMarkerCount = 0;
        SendMessage(*this, WM_NCPAINT, static_cast<WPARAM>(1), 0);
        return;
    }
    if (!edit)
        CStringUtils::trim(sSelText);
    if (sSelText.empty())
    {
        lastSelText.clear();
        m_docScroll.Clear(DOCSCROLLTYPE_SELTEXT);
        m_selTextMarkerCount = 0;
        SendMessage(*this, WM_NCPAINT, static_cast<WPARAM>(1), 0);
        return;
    }
    // don't mark the text again if it's already marked by the search feature
    if (!edit && _stricmp(g_sHighlightString.c_str(), origSelText.c_str()) == 0)
    {
        m_selTextMarkerCount = g_searchMarkerCount;
        return;
    }

    auto          textBuffer = std::make_unique<char[]>(len + 1LL);
    Sci_TextRange textRange{};
    textRange.lpstrText  = textBuffer.get();
    textRange.chrg.cpMin = startStylePos;
    textRange.chrg.cpMax = endStylePos;
    m_scintilla.GetTextRange(&textRange);

    const char* startPos = strstr(textBuffer.get(), origSelText.c_str());
    while (startPos)
    {
        // don't style the selected text itself
        if (selStartPos != static_cast<sptr_t>(startStylePos + (startPos - textBuffer.get())))
            m_scintilla.IndicatorFillRange(startStylePos + (startPos - textBuffer.get()), selTextLen);
        startPos = strstr(startPos + 1, origSelText.c_str());
    }

    auto lineCount = m_scintilla.LineCount();
    if ((selTextLen > 1) || (lineCount < 100000))
    {
        auto selTextDifferent = lastSelText.compare(origSelText.c_str());
        if (selTextDifferent || (lastStopPosition != 0) || edit)
        {
            int  addSelCount = 0;
            auto start       = std::chrono::steady_clock::now();
            if (selTextDifferent)
            {
                m_docScroll.Clear(DOCSCROLLTYPE_SELTEXT);
                m_selTextMarkerCount = 0;
            }
            Scintilla::TextToFindFull findText{};
            findText.chrg.cpMin     = (edit || selTextDifferent) ? 0 : lastStopPosition;
            findText.chrg.cpMax     = m_scintilla.Length();
            findText.lpstrText      = origSelText.c_str();
            lastStopPosition        = 0;
            const auto selTextColor = CTheme::Instance().GetThemeColor(RGB(0, 255, 0), true);
            auto       findOptions  = Scintilla::FindOption::MatchCase;
            if (wholeWord)
                findOptions |= Scintilla::FindOption::WholeWord;
            while (m_scintilla.FindTextFull(findOptions, &findText) >= 0)
            {
                if (edit)
                {
                    if ((origSelStart != findText.chrgText.cpMin) || (origSelEnd != findText.chrgText.cpMax))
                    {
                        m_scintilla.AddSelection(findText.chrgText.cpMax, findText.chrgText.cpMin);
                        ++addSelCount;
                    }
                }
                auto line = m_scintilla.LineFromPosition(findText.chrgText.cpMin);
                m_docScroll.AddLineColor(DOCSCROLLTYPE_SELTEXT, line, selTextColor);
                ++m_selTextMarkerCount;
                if (findText.chrg.cpMin >= findText.chrgText.cpMax)
                    break;
                findText.chrg.cpMin = findText.chrgText.cpMax;

                if (!edit)
                {
                    // stop after 1.5 seconds - users don't want to wait for too long
                    auto end = std::chrono::steady_clock::now();
                    if (std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count() > 1500)
                    {
                        lastStopPosition = findText.chrg.cpMin;
                        break;
                    }
                }
            }
            if (edit && addSelCount > 0)
                m_scintilla.AddSelection(origSelEnd, origSelStart);
            SendMessage(*this, WM_NCPAINT, static_cast<WPARAM>(1), 0);
        }
        lastSelText = origSelText;
    }
}

void CScintillaWnd::MatchBraces(BraceMatch what)
{
    static sptr_t lastIndicatorStart  = 0;
    static sptr_t lastIndicatorLength = 0;
    if (what == BraceMatch::Clear) lastCaretPos = -1;

    sptr_t        braceAtCaret        = -1;
    sptr_t        braceOpposite       = -1;

    // find matching brace position
    auto          caretPos            = m_scintilla.CurrentPos();

    // setting the highlighting style triggers an UI update notification,
    // which in return calls MatchBraces(false). So to avoid an endless
    // loop, we bail out if the caret position has not changed.
    if ((what == BraceMatch::Braces) && (caretPos == lastCaretPos))
        return;
    lastCaretPos = what == BraceMatch::Clear ? -1 : caretPos;

    WCHAR charBefore = '\0';

    auto  lengthDoc  = m_scintilla.Length();

    if ((lengthDoc > 0) && (caretPos > 0))
    {
        charBefore = static_cast<WCHAR>(m_scintilla.CharAt(caretPos - 1));
    }
    // Priority goes to character before the caret
    if (charBefore && wcschr(L"[](){}", charBefore))
    {
        braceAtCaret = caretPos - 1;
    }

    if (lengthDoc > 0 && (braceAtCaret < 0))
    {
        // No brace found so check other side
        WCHAR charAfter = static_cast<WCHAR>(m_scintilla.CharAt(caretPos));
        if (charAfter && wcschr(L"[](){}", charAfter))
        {
            braceAtCaret = caretPos;
        }
    }
    if (braceAtCaret >= 0)
        braceOpposite = m_scintilla.BraceMatch(braceAtCaret, 0);

    KillTimer(*this, TIM_BRACEHIGHLIGHTTEXT);
    KillTimer(*this, TIM_BRACEHIGHLIGHTTEXTCLEAR);
    m_scintilla.SetHighlightGuide(0);
    if ((braceAtCaret != -1) && (braceOpposite == -1))
    {
        m_scintilla.BraceBadLight(braceAtCaret);
        if (lastIndicatorLength && CIniSettings::Instance().GetInt64(L"View", L"bracehighlightbkgnd", 1))
        {
            m_scintilla.SetIndicatorCurrent(INDIC_BRACEMATCH);
            m_scintilla.IndicatorClearRange(lastIndicatorStart, lastIndicatorLength);
            lastIndicatorLength = 0;
        }
    }
    else
    {
        m_scintilla.BraceHighlight(braceAtCaret, braceOpposite);
        if (CIniSettings::Instance().GetInt64(L"View", L"bracehighlightbkgnd", 1))
        {
            if (lastIndicatorLength)
            {
                m_scintilla.SetIndicatorCurrent(INDIC_BRACEMATCH);
                m_scintilla.IndicatorClearRange(lastIndicatorStart, lastIndicatorLength);
            }
            if (what == BraceMatch::Highlight)
            {
                m_scintilla.SetIndicatorCurrent(INDIC_BRACEMATCH);
                lastIndicatorStart  = braceAtCaret < braceOpposite ? braceAtCaret : braceOpposite;
                lastIndicatorLength = braceAtCaret < braceOpposite ? braceOpposite - braceAtCaret : braceAtCaret - braceOpposite;
                ++lastIndicatorLength;
                auto startLine = m_scintilla.LineFromPosition(lastIndicatorStart);
                auto endLine   = m_scintilla.LineFromPosition(lastIndicatorStart + lastIndicatorLength);
                if (endLine != startLine)
                    m_scintilla.IndicSetAlpha(INDIC_BRACEMATCH, CTheme::Instance().IsDarkTheme() ? static_cast<Scintilla::Alpha>(3) : static_cast<Scintilla::Alpha>(10));
                else
                    m_scintilla.IndicSetAlpha(INDIC_BRACEMATCH, static_cast<Scintilla::Alpha>(40));

                m_scintilla.IndicatorFillRange(lastIndicatorStart, lastIndicatorLength);
                SetTimer(*this, TIM_BRACEHIGHLIGHTTEXTCLEAR, 5000, nullptr);
            }
            else if (what == BraceMatch::Braces)
                SetTimer(*this, TIM_BRACEHIGHLIGHTTEXT, 1000, nullptr);
        }

        if ((braceAtCaret >= 0) && (braceOpposite >= 0) && (what == BraceMatch::Highlight) &&
            (m_scintilla.IndentationGuides() != Scintilla::IndentView::None))
        {
            auto columnAtCaret  = m_scintilla.Column(braceAtCaret);
            auto columnOpposite = m_scintilla.Column(braceOpposite);
            m_scintilla.SetHighlightGuide((columnAtCaret < columnOpposite) ? columnAtCaret : columnOpposite);
        }
    }
}

// find matching brace position
void CScintillaWnd::GotoBrace() const
{
    BraceNavigation::GoTo(m_scintilla, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
}

void CScintillaWnd::MatchTags() const
{
    // basically the same as MatchBraces(), but much more complicated since
    // finding xml tags is harder than just finding braces...

    sptr_t docStart = 0;
    sptr_t docEnd   = m_scintilla.Length();
    m_scintilla.SetIndicatorCurrent(INDIC_TAGMATCH);
    m_scintilla.IndicatorClearRange(docStart, docEnd - docStart);
    m_scintilla.SetIndicatorCurrent(INDIC_TAGATTR);
    m_scintilla.IndicatorClearRange(docStart, docEnd - docStart);

    int lexer = static_cast<int>(m_scintilla.Lexer());
    if ((lexer != SCLEX_HTML) &&
        (lexer != SCLEX_XML) &&
        (lexer != SCLEX_PHPSCRIPT))
        return;

    // Get the original targets and search options to restore after tag matching operation
    auto              originalStartPos    = m_scintilla.TargetStart();
    auto              originalEndPos      = m_scintilla.TargetEnd();
    auto              originalSearchFlags = m_scintilla.SearchFlags();

    XmlMatchedTagsPos xmlTags             = {0};

    // Detect if it's a xml/html tag
    if (GetXmlMatchedTagsPos(xmlTags))
    {
        m_scintilla.SetIndicatorCurrent(INDIC_TAGMATCH);
        int openTagTailLen = 2;

        // Coloring the close tag first
        if ((xmlTags.tagCloseStart != -1) && (xmlTags.tagCloseEnd != -1))
        {
            m_scintilla.IndicatorFillRange(xmlTags.tagCloseStart, xmlTags.tagCloseEnd - xmlTags.tagCloseStart);
            // tag close is present, so it's not single tag
            openTagTailLen = 1;
        }

        // Coloring the open tag
        m_scintilla.IndicatorFillRange(xmlTags.tagOpenStart, xmlTags.tagNameEnd - xmlTags.tagOpenStart);
        m_scintilla.IndicatorFillRange(xmlTags.tagOpenEnd - openTagTailLen, openTagTailLen);

        // Coloring its attributes
        auto attributes = GetAttributesPos(xmlTags.tagNameEnd, xmlTags.tagOpenEnd - openTagTailLen);
        m_scintilla.SetIndicatorCurrent(INDIC_TAGATTR);
        for (const auto& [startPos, endPos] : attributes)
        {
            m_scintilla.IndicatorFillRange(startPos, endPos - startPos);
        }

        // Coloring indent guide line position
        if (m_scintilla.IndentationGuides() != Scintilla::IndentView::None)
        {
            auto columnAtCaret  = m_scintilla.Column(xmlTags.tagOpenStart);
            auto columnOpposite = m_scintilla.Column(xmlTags.tagCloseStart);

            auto lineAtCaret    = m_scintilla.LineFromPosition(xmlTags.tagOpenStart);
            auto lineOpposite   = m_scintilla.LineFromPosition(xmlTags.tagCloseStart);

            if (xmlTags.tagCloseStart != -1 && lineAtCaret != lineOpposite)
            {
                m_scintilla.BraceHighlight(xmlTags.tagOpenStart, xmlTags.tagCloseEnd - 1);
                m_scintilla.SetHighlightGuide((columnAtCaret < columnOpposite) ? columnAtCaret : columnOpposite);
            }
        }
    }

    // restore the original targets and search options to avoid the conflict with search/replace function
    m_scintilla.SetTargetStart(originalStartPos);
    m_scintilla.SetTargetEnd(originalEndPos);
    m_scintilla.SetSearchFlags(originalSearchFlags);
}

bool CScintillaWnd::GetSelectedCount(sptr_t& selByte, sptr_t& selLine) const
{
    auto selCount = m_scintilla.Selections();
    selByte       = 0;
    selLine       = 0;
    for (decltype(selCount) i = 0; i < selCount; ++i)
    {
        auto start = m_scintilla.SelectionNStart(i);
        auto end   = m_scintilla.SelectionNEnd(i);
        selByte += (start < end) ? end - start : start - end;

        start = m_scintilla.LineFromPosition(start);
        end   = m_scintilla.LineFromPosition(end);
        selLine += (start < end) ? end - start : start - end;
        ++selLine;
    }

    return true;
};

LRESULT CALLBACK CScintillaWnd::HandleScrollbarCustomDraw(WPARAM wParam, NMCSBCUSTOMDRAW* pCustomDraw)
{
    m_docScroll.SetCurrentPos(m_scintilla.VisibleFromDocLine(GetCurrentLineNumber()), CTheme::Instance().GetThemeColor(RGB(40, 40, 40), true));
    m_docScroll.SetTotalLines(m_scintilla.LineCount());
    return m_docScroll.HandleCustomDraw(wParam, pCustomDraw);
}

bool CScintillaWnd::GetXmlMatchedTagsPos(XmlMatchedTagsPos& xmlTags) const
{
    bool       tagFound         = false;
    auto       caret            = m_scintilla.CurrentPos();
    auto       searchStartPoint = caret;
    sptr_t     styleAt          = 0;
    FindResult openFound{};

    // Search back for the previous open angle bracket.
    // Keep looking whilst the angle bracket found is inside an XML attribute
    do
    {
        openFound        = FindText("<", searchStartPoint, 0, Scintilla::FindOption::None);
        styleAt          = m_scintilla.StyleAt(openFound.start);
        searchStartPoint = openFound.start - 1;
    } while (openFound.success && (styleAt == SCE_H_DOUBLESTRING || styleAt == SCE_H_SINGLESTRING) && searchStartPoint > 0);

    if (openFound.success && styleAt != SCE_H_CDATA)
    {
        // Found the "<" before the caret, now check there isn't a > between that position and the caret.
        FindResult closeFound{};
        searchStartPoint = openFound.start;
        do
        {
            closeFound       = FindText(">", searchStartPoint, caret, Scintilla::FindOption::None);
            styleAt          = m_scintilla.StyleAt(closeFound.start);
            searchStartPoint = closeFound.end;
        } while (closeFound.success && (styleAt == SCE_H_DOUBLESTRING || styleAt == SCE_H_SINGLESTRING) && searchStartPoint <= caret);

        if (!closeFound.success)
        {
            // We're in a tag (either a start tag or an end tag)
            auto nextChar = m_scintilla.CharAt(openFound.start + 1);

            /////////////////////////////////////////////////////////////////////////
            // CURSOR IN CLOSE TAG
            /////////////////////////////////////////////////////////////////////////
            if ('/' == nextChar)
            {
                xmlTags.tagCloseStart = openFound.start;
                auto docLength        = m_scintilla.Length();
                auto endCloseTag      = FindText(">", caret, docLength, Scintilla::FindOption::None);
                if (endCloseTag.success)
                {
                    xmlTags.tagCloseEnd = endCloseTag.end;
                }
                // Now find the tagName
                auto        position = openFound.start + 2;

                // UTF-8 or ASCII tag name
                std::string tagName;
                nextChar = m_scintilla.CharAt(position);
                // Checking for " or ' is actually wrong here, but it means it works better with invalid XML
                while (position < docLength && !IsXMLWhitespace(nextChar) && nextChar != '/' && nextChar != '>' && nextChar != '\"' && nextChar != '\'')
                {
                    tagName.push_back(static_cast<char>(nextChar));
                    ++position;
                    nextChar = m_scintilla.CharAt(position);
                }

                // Now we know where the end of the tag is, and we know what the tag is called
                if (!tagName.empty())
                {
                    /* Now we need to find the open tag.  The logic here is that we search for "<TAGNAME",
                    * then check the next character - if it's one of '>', ' ', '\"' then we know we've found
                    * a relevant tag.
                    * We then need to check if either
                    *    a) this tag is a self-closed tag - e.g. <TAGNAME attrib="value" />
                    * or b) this tag has another closing tag after it and before our closing tag
                    *       e.g.  <TAGNAME attrib="value">some text</TAGNAME></TAGNA|ME>
                    *             (cursor represented by |)
                    * If it's either of the above, then we continue searching, but only up to the
                    * the point of the last find. (So in the (b) example above, we'd only search backwards
                    * from the first "<TAGNAME...", as we know there's a close tag for the opened tag.

                    * NOTE::  NEED TO CHECK THE ROTTEN CASE: ***********************************************************
                    * <TAGNAME attrib="value"><TAGNAME>something</TAGNAME></TAGNAME></TAGNA|ME>
                    * Maybe count all closing tags between start point and start of our end tag.???
                    */
                    auto       currentEndPoint   = xmlTags.tagCloseStart;
                    auto       openTagsRemaining = 1;
                    FindResult nextOpenTag{};
                    do
                    {
                        nextOpenTag = FindOpenTag(tagName, currentEndPoint, 0);
                        if (nextOpenTag.success)
                        {
                            --openTagsRemaining;
                            // Open tag found
                            // Now we need to check how many close tags there are between the open tag we just found,
                            // and our close tag
                            // eg. (Cursor == | )
                            // <TAGNAME attrib="value"><TAGNAME>something</TAGNAME></TAGNAME></TAGNA|ME>
                            //                         ^^^^^^^^ we've found this guy
                            //                                           ^^^^^^^^^^ ^^^^^^^^ Now we need to count these fellas
                            FindResult inBetweenCloseTag{};
                            auto       currentStartPosition = nextOpenTag.end;
                            sptr_t     closeTagsFound       = 0;
                            bool       forwardSearch        = (currentStartPosition < currentEndPoint);

                            do
                            {
                                inBetweenCloseTag = FindCloseTag(tagName, currentStartPosition, currentEndPoint);

                                if (inBetweenCloseTag.success)
                                {
                                    ++closeTagsFound;
                                    if (forwardSearch)
                                    {
                                        currentStartPosition = inBetweenCloseTag.end;
                                    }
                                    else
                                    {
                                        currentStartPosition = inBetweenCloseTag.start - 1;
                                    }
                                }

                            } while (inBetweenCloseTag.success);

                            // If we didn't find any close tags between the open and our close,
                            // and there's no open tags remaining to find
                            // then the open we found was the right one, and we can return it
                            if (0 == closeTagsFound && 0 == openTagsRemaining)
                            {
                                xmlTags.tagOpenStart = nextOpenTag.start;
                                xmlTags.tagOpenEnd   = nextOpenTag.end + 1;
                                xmlTags.tagNameEnd   = nextOpenTag.start + static_cast<sptr_t>(tagName.size()) + 1; /* + 1 to account for '<' */
                                tagFound             = true;
                            }
                            else
                            {
                                // Need to find the same number of opening tags, without closing tags etc.
                                openTagsRemaining += closeTagsFound;
                                currentEndPoint = nextOpenTag.start;
                            }
                        }
                    } while (!tagFound && openTagsRemaining > 0 && nextOpenTag.success);
                }
            }
            else
            {
                /////////////////////////////////////////////////////////////////////////
                // CURSOR IN OPEN TAG
                /////////////////////////////////////////////////////////////////////////
                auto position        = openFound.start + 1;
                auto docLength       = m_scintilla.Length();

                xmlTags.tagOpenStart = openFound.start;

                std::string tagName;
                nextChar = m_scintilla.CharAt(position);
                // Checking for " or ' is actually wrong here, but it means it works better with invalid XML
                while (position < docLength && !IsXMLWhitespace(nextChar) && nextChar != '/' && nextChar != '>' && nextChar != '\"' && nextChar != '\'')
                {
                    tagName.push_back(static_cast<char>(nextChar));
                    ++position;
                    nextChar = m_scintilla.CharAt(position);
                }

                // Now we know where the end of the tag is, and we know what the tag is called
                if (!tagName.empty())
                {
                    // First we need to check if this is a self-closing tag.
                    // If it is, then we can just return this tag to highlight itself.
                    xmlTags.tagNameEnd      = openFound.start + tagName.size() + 1;
                    auto closeAnglePosition = FindCloseAngle(position, docLength);
                    if (-1 != closeAnglePosition)
                    {
                        xmlTags.tagOpenEnd = closeAnglePosition + 1;
                        // If it's a self closing tag
                        if (m_scintilla.CharAt(closeAnglePosition - 1) == '/')
                        {
                            // Set it as found, and mark that there's no close tag
                            xmlTags.tagCloseEnd   = -1;
                            xmlTags.tagCloseStart = -1;
                            tagFound              = true;
                        }
                        else
                        {
                            // It's a normal open tag

                            /* Now we need to find the close tag.  The logic here is that we search for "</TAGNAME",
                             * then check the next character - if it's '>' or whitespace followed by '>' then we've
                             * found a relevant tag.
                             * We then need to check if
                             * our tag has another opening tag after it and before the closing tag we've found
                             *       e.g.  <TA|GNAME><TAGNAME attrib="value">some text</TAGNAME></TAGNAME>
                             *             (cursor represented by |)
                             */
                            auto       currentStartPosition = xmlTags.tagOpenEnd;
                            auto       closeTagsRemaining   = 1;
                            FindResult nextCloseTag{};
                            do
                            {
                                nextCloseTag = FindCloseTag(tagName, currentStartPosition, docLength);
                                if (nextCloseTag.success)
                                {
                                    --closeTagsRemaining;
                                    // Open tag found
                                    // Now we need to check how many close tags there are between the open tag we just found,
                                    // and our close tag
                                    // eg. (Cursor == | )
                                    // <TAGNAM|E attrib="value"><TAGNAME>something</TAGNAME></TAGNAME></TAGNAME>
                                    //                                            ^^^^^^^^ we've found this guy
                                    //                         ^^^^^^^^^ Now we need to find this fella
                                    FindResult inBetweenOpenTag{};
                                    auto       currentEndPosition = nextCloseTag.start;
                                    sptr_t     openTagsFound      = 0;

                                    do
                                    {
                                        inBetweenOpenTag = FindOpenTag(tagName, currentStartPosition, currentEndPosition);

                                        if (inBetweenOpenTag.success)
                                        {
                                            ++openTagsFound;
                                            currentStartPosition = inBetweenOpenTag.end;
                                        }

                                    } while (inBetweenOpenTag.success);

                                    // If we didn't find any open tags between our open and the close,
                                    // and there's no close tags remaining to find
                                    // then the close we found was the right one, and we can return it
                                    if (0 == openTagsFound && 0 == closeTagsRemaining)
                                    {
                                        xmlTags.tagCloseStart = nextCloseTag.start;
                                        xmlTags.tagCloseEnd   = nextCloseTag.end + 1;
                                        tagFound              = true;
                                    }
                                    else
                                    {
                                        // Need to find the same number of closing tags, without opening tags etc.
                                        closeTagsRemaining += openTagsFound;
                                        currentStartPosition = nextCloseTag.end;
                                    }
                                }
                            } while (!tagFound && closeTagsRemaining > 0 && nextCloseTag.success);
                        } // end if (selfclosingtag)... else {
                    }     // end if (-1 != closeAngle)  {

                } // end if !tagName.empty()
            }     // end open tag test
        }
    }
    return tagFound;
}

FindResult CScintillaWnd::FindText(const char* text, sptr_t start, sptr_t end, Scintilla::FindOption flags) const
{
    FindResult                returnValue = {0};

    Scintilla::TextToFindFull search{};
    search.lpstrText  = const_cast<char*>(text);
    search.chrg.cpMin = start;
    search.chrg.cpMax = end;
    auto result       = m_scintilla.FindTextFull(flags, &search);
    if (-1 == result)
    {
        returnValue.success = false;
    }
    else
    {
        returnValue.success = true;
        returnValue.start   = search.chrgText.cpMin;
        returnValue.end     = search.chrgText.cpMax;
    }
    return returnValue;
}

sptr_t CScintillaWnd::FindText(const std::string& toFind, sptr_t startPos, sptr_t endPos) const
{
    Scintilla::TextToFindFull ttf = {0};
    ttf.chrg.cpMin                = startPos;
    ttf.chrg.cpMax                = endPos;
    ttf.lpstrText                 = const_cast<char*>(toFind.c_str());
    return m_scintilla.FindTextFull(Scintilla::FindOption::None, &ttf);
}

FindResult CScintillaWnd::FindOpenTag(const std::string& tagName, sptr_t start, sptr_t end) const
{
    std::string search("<");
    search.append(tagName);
    FindResult openTagFound = {0};
    openTagFound.success    = false;
    FindResult result{};
    int        nextChar      = 0;
    sptr_t     styleAt       = 0;
    auto       searchStart   = start;
    auto       searchEnd     = end;
    bool       forwardSearch = (start < end);
    do
    {
        result = FindText(search.c_str(), searchStart, searchEnd, Scintilla::FindOption::None);
        if (result.success)
        {
            nextChar = static_cast<int>(m_scintilla.CharAt(result.end));
            styleAt  = m_scintilla.StyleAt(result.start);
            if (styleAt != SCE_H_CDATA && styleAt != SCE_H_DOUBLESTRING && styleAt != SCE_H_SINGLESTRING)
            {
                // We've got an open tag for this tag name (i.e. nextChar was space or '>')
                // Now we need to find the end of the start tag.

                // Common case, the tag is an empty tag with no whitespace. e.g. <TAGNAME>
                if (nextChar == '>')
                {
                    openTagFound.end     = result.end;
                    openTagFound.success = true;
                }
                else if (IsXMLWhitespace(nextChar))
                {
                    auto closeAnglePosition = FindCloseAngle(result.end, forwardSearch ? end : start);
                    if (-1 != closeAnglePosition && '/' != m_scintilla.CharAt(closeAnglePosition - 1))
                    {
                        openTagFound.end     = closeAnglePosition;
                        openTagFound.success = true;
                    }
                }
            }
        }

        if (forwardSearch)
        {
            searchStart = result.end + 1;
        }
        else
        {
            searchStart = result.start - 1;
        }

        // Loop while we've found a <TAGNAME, but it's either in a CDATA section,
        // or it's got more none whitespace characters after it. e.g. <TAGNAME2
    } while (result.success && !openTagFound.success);

    openTagFound.start = result.start;

    return openTagFound;
}

sptr_t CScintillaWnd::FindCloseAngle(sptr_t startPosition, sptr_t endPosition) const
{
    // We'll search for the next '>', and check it's not in an attribute using the style
    FindResult closeAngle{};

    bool       isValidClose   = false;
    sptr_t     returnPosition = -1;

    // Only search forwards
    if (startPosition > endPosition)
    {
        auto temp     = endPosition;
        endPosition   = startPosition;
        startPosition = temp;
    }

    do
    {
        isValidClose = false;

        closeAngle   = FindText(">", startPosition, endPosition, Scintilla::FindOption::None);
        if (closeAngle.success)
        {
            int style = static_cast<int>(m_scintilla.StyleAt(closeAngle.start));
            // As long as we're not in an attribute (  <TAGNAME attrib="val>ue"> is VALID XML. )
            if (style != SCE_H_DOUBLESTRING && style != SCE_H_SINGLESTRING)
            {
                returnPosition = closeAngle.start;
                isValidClose   = true;
            }
            else
            {
                startPosition = closeAngle.end;
            }
        }

    } while (closeAngle.success && isValidClose == false);

    return returnPosition;
}

FindResult CScintillaWnd::FindCloseTag(const std::string& tagName, sptr_t start, sptr_t end) const
{
    std::string search("</");
    search.append(tagName);
    FindResult closeTagFound = {0};
    closeTagFound.success    = false;
    FindResult result{};
    int        nextChar      = 0;
    sptr_t     styleAt       = 0;
    auto       searchStart   = start;
    auto       searchEnd     = end;
    bool       forwardSearch = (start < end);
    bool       validCloseTag = false;
    do
    {
        validCloseTag = false;
        result        = FindText(search.c_str(), searchStart, searchEnd, Scintilla::FindOption::None);
        if (result.success)
        {
            nextChar = static_cast<int>(m_scintilla.CharAt(result.end));
            styleAt  = m_scintilla.StyleAt(result.start);

            // Setup the parameters for the next search, if there is one.
            if (forwardSearch)
            {
                searchStart = result.end + 1;
            }
            else
            {
                searchStart = result.start - 1;
            }

            if (styleAt != SCE_H_CDATA && styleAt != SCE_H_SINGLESTRING && styleAt != SCE_H_DOUBLESTRING) // If what we found was in CDATA section, it's not a valid tag.
            {
                // Common case - '>' follows the tag name directly
                if (nextChar == '>')
                {
                    validCloseTag         = true;
                    closeTagFound.start   = result.start;
                    closeTagFound.end     = result.end;
                    closeTagFound.success = true;
                }
                else if (IsXMLWhitespace(nextChar)) // Otherwise, if it's whitespace, then allow whitespace until a '>' - any other character is invalid.
                {
                    auto whitespacePoint = result.end;
                    do
                    {
                        ++whitespacePoint;
                        nextChar = static_cast<int>(m_scintilla.CharAt(whitespacePoint));

                    } while (IsXMLWhitespace(nextChar));

                    if (nextChar == '>')
                    {
                        validCloseTag         = true;
                        closeTagFound.start   = result.start;
                        closeTagFound.end     = whitespacePoint;
                        closeTagFound.success = true;
                    }
                }
            }
        }

    } while (result.success && !validCloseTag);

    return closeTagFound;
}

std::vector<std::pair<sptr_t, sptr_t>> CScintillaWnd::GetAttributesPos(sptr_t start, sptr_t end) const
{
    std::vector<std::pair<sptr_t, sptr_t>> attributes;

    auto                                   bufLen = end - start + 1;
    auto                                   buf    = std::make_unique<char[]>(bufLen + 1);
    Sci_TextRange                          tr{};
    tr.chrg.cpMin = start;
    tr.chrg.cpMax = end;
    tr.lpstrText  = buf.get();
    m_scintilla.GetTextRange(&tr);

    enum class AttrStates
    {
        Attr_Invalid,
        Attr_Key,
        Attr_Pre_Assign,
        Attr_Assign,
        Attr_String,
        Attr_Value,
        Attr_Valid
    } state            = AttrStates::Attr_Invalid;

    sptr_t startPos    = -1;
    sptr_t oneMoreChar = 1;
    sptr_t i           = 0;
    for (; i < bufLen; i++)
    {
        switch (buf[i])
        {
            case ' ':
            case '\t':
            case '\n':
            case '\r':
            {
                if (state == AttrStates::Attr_Key)
                    state = AttrStates::Attr_Pre_Assign;
                else if (state == AttrStates::Attr_Value)
                {
                    state       = AttrStates::Attr_Valid;
                    oneMoreChar = 0;
                }
            }
            break;

            case '=':
            {
                if (state == AttrStates::Attr_Key || state == AttrStates::Attr_Pre_Assign)
                    state = AttrStates::Attr_Assign;
                else if (state == AttrStates::Attr_Assign || state == AttrStates::Attr_Value)
                    state = AttrStates::Attr_Invalid;
            }
            break;

            case '"':
            {
                if (state == AttrStates::Attr_String)
                {
                    state       = AttrStates::Attr_Valid;
                    oneMoreChar = 1;
                }
                else if (state == AttrStates::Attr_Key || state == AttrStates::Attr_Pre_Assign || state == AttrStates::Attr_Value)
                    state = AttrStates::Attr_Invalid;
                else if (state == AttrStates::Attr_Assign)
                    state = AttrStates::Attr_String;
            }
            break;

            default:
            {
                if (state == AttrStates::Attr_Invalid)
                {
                    state    = AttrStates::Attr_Key;
                    startPos = i;
                }
                else if (state == AttrStates::Attr_Pre_Assign)
                    state = AttrStates::Attr_Invalid;
                else if (state == AttrStates::Attr_Assign)
                    state = AttrStates::Attr_Value;
            }
        }

        if (state == AttrStates::Attr_Valid)
        {
            attributes.push_back(std::pair<sptr_t, sptr_t>(start + startPos, start + i + oneMoreChar));
            state = AttrStates::Attr_Invalid;
        }
    }
    if (state == AttrStates::Attr_Value)
        attributes.push_back(std::pair<sptr_t, sptr_t>(start + startPos, start + i - 1));

    return attributes;
}
