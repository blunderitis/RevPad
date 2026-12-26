// Part of RevPad, derived from BowPad.
//
// Copyright (C) 2016-2017, 2020-2022, 2024 - Stefan Kueng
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
#include "CmdGotoSymbol.h"
#include "../ClangProtocol.h"
#include "MainWindow.h"
#include "UnicodeUtils.h"
#include "LexStyles.h"
#include "resource.h"
#include "OnOutOfScope.h"
#include <filesystem>
#include <sstream>
#include <fstream>

extern void findReplaceFindFunction(void* mainWnd, const std::wstring& functionName);

static bool supportsNavigation(const CDocument& doc)
{
    return doc.GetLanguage() == "Scheme" || (!doc.m_path.empty() && (doc.GetLanguage() == "C/C++" ||
        LanguageServer::tool(doc.m_path) != LanguageServer::Tool::Clangd));
}

CCmdGotoSymbol::CCmdGotoSymbol(void* obj)
    : ICommand(obj)
{
}

bool CCmdGotoSymbol::Execute()
{
    if (HasActiveDocument() && supportsNavigation(GetActiveDocument()))
        return Lookup(SymbolAction::Definition);
    if (HasActiveDocument())
    {
        const auto& doc       = GetActiveDocument();
        const auto& funcRegex = CLexStyles::Instance().GetFunctionRegexForLang(doc.GetLanguage());
        if (!funcRegex.empty())
        {
            std::wstring symbolName = CUnicodeUtils::StdGetUnicode(GetSelectedText(SelectionHandling::CurrentWordIfSelectionIsEmpty));
            if (!symbolName.empty())
            {
                findReplaceFindFunction(m_pMainWindow, symbolName);
                return true;
            }
        }
    }
    return false;
}

bool CCmdGotoSymbol::Lookup(SymbolAction action, sptr_t hoverPosition)
{
    if (!HasActiveDocument() || !supportsNavigation(GetActiveDocument()))
        return false;
    if (GetActiveDocument().GetLanguage() == "Scheme")
    {
        if (hoverPosition >= 0) return false;
        m_pMainWindow->SchemeCommand(action == SymbolAction::References ? cmdClangReferences :
                                      action == SymbolAction::Peek ? cmdPeekDefinition : cmdGotoSymbol);
        return true;
    }
    if (action == SymbolAction::Peek && hoverPosition < 0 && m_pMainWindow->DismissKeyboardDefinitionPreview())
        return true;
    if (m_pending.valid()) return true;
    const auto& doc = GetActiveDocument();
    std::wstring root = GetFileTreePath();
    std::error_code error;
    if (root.empty() || !std::filesystem::is_directory(root, error))
        root = std::filesystem::path(doc.m_path).parent_path().wstring();
    const auto tool = LanguageServer::tool(doc.m_path);
    root = LanguageServer::projectRoot(root, doc.m_path).wstring();
    m_origin = GetDocIdOfCurrentTab();
    m_hover = hoverPosition >= 0;
    m_position = m_hover ? hoverPosition : Scintilla().CurrentPos();
    m_action = action;
    auto line = Scintilla().LineFromPosition(m_position);
    auto column = Scintilla().CountCodeUnits(Scintilla().PositionFromLine(line), m_position);
    std::vector<ClangDocument> documents{{doc.m_path, GetTextRange(0, Scintilla().Length())}};
    for (int i = 0; i < GetTabCount(); ++i)
    {
        auto id = GetDocIDFromTabIndex(i);
        const auto& other = GetDocumentFromID(id);
        if (id != m_origin && other.m_bIsDirty && supportsNavigation(other) &&
            LanguageServer::tool(other.m_path) == tool &&
            (tool == LanguageServer::Tool::Clangd || LanguageServer::contains(root, other.m_path)))
            documents.push_back({other.m_path, GetBufferText(id)});
    }
    // Lookups run one at a time. Do not let a passing hover hold up a command while the project loads.
    const std::chrono::milliseconds loadingLimit = m_hover ? std::chrono::seconds(0) : ClangProtocol::requestTimeout;
    m_started = GetTickCount64();
    m_pending = std::async(std::launch::async, [this, root, documents = std::move(documents), line, column, action, loadingLimit] {
        auto locations = m_navigation.Lookup(root, documents, static_cast<int>(line), static_cast<int>(column), action == SymbolAction::References, loadingLimit);
        if (action == SymbolAction::Peek && !locations.empty())
        {
            auto& target = locations.front();
            auto buffer = std::find_if(documents.begin(), documents.end(), [&](const auto& item) {
                return _wcsicmp(item.path.c_str(), target.path.c_str()) == 0;
            });
            std::ifstream file;
            std::istringstream edited;
            if (buffer == documents.end()) file.open(std::filesystem::path(target.path), std::ios::binary);
            else edited.str(buffer->text);
            std::istream& source = buffer == documents.end() ? static_cast<std::istream&>(file) : edited;
            std::string text;
            for (int n = 0; n < target.line + 8 && std::getline(source, text); ++n)
            {
                if (n < target.line) continue;
                if (!text.empty() && text.back() == '\r') text.pop_back();
                target.preview += "\n" + text.substr(0, 200);
            }
        }
        return locations;
    });
    SetTimer(GetHwnd(), m_timer, 60, nullptr);
    return true;
}

void CCmdGotoSymbol::ScintillaNotify(SCNotification* notification)
{
    if (notification->nmhdr.code == SCN_DWELLSTART && notification->position >= 0 &&
        (GetKeyState(VK_CONTROL) & 0x8000) && !Scintilla().CallTipActive() &&
        Scintilla().WordEndPosition(notification->position, true) > notification->position)
        Lookup(SymbolAction::Peek, notification->position);
    if (notification->nmhdr.code == SCN_DWELLEND && m_hover && m_pending.valid())
        m_origin = DocID();
    if (m_pending.valid() && notification->nmhdr.code == SCN_MODIFIED &&
        (notification->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)))
        m_origin = DocID();
}

HRESULT CCmdClangAction::IUICommandHandlerUpdateProperty(REFPROPERTYKEY key, const PROPVARIANT*, PROPVARIANT* value)
{
    if (key == UI_PKEY_Enabled)
        return UIInitPropertyFromBoolean(key, HasActiveDocument() && supportsNavigation(GetActiveDocument()), value);
    return E_NOTIMPL;
}

void CCmdGotoSymbol::OnTimer(UINT id)
{
    if (id != m_timer || !m_pending.valid())
        return;
    const bool relevant = HasActiveDocument() && GetDocIdOfCurrentTab() == m_origin &&
                          (m_hover ? (GetKeyState(VK_CONTROL) & 0x8000) != 0 : Scintilla().CurrentPos() == m_position);
    if (m_pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
    {
        const auto elapsed = GetTickCount64() - m_started;
        if (relevant && elapsed >= 450)
        {
            if (!m_activity)
            {
                m_activity = CreateDialogW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_CLANG_ACTIVITY), GetHwnd(), nullptr);
                if (m_activity) ShowWindow(m_activity, SW_SHOWNOACTIVATE);
            }
            if (m_activity)
            {
                const int phase = static_cast<int>((elapsed - 450) % 1800);
                const int offset = (phase <= 900 ? phase : 1800 - phase) * 179 / 900;
                RECT block{9 + offset, 44, 37 + offset, 48};
                MapDialogRect(m_activity, &block);
                MoveWindow(GetDlgItem(m_activity, IDC_ACTIVITY_BLOCK), block.left, block.top,
                           block.right - block.left, block.bottom - block.top, TRUE);
            }
        }
        else if (m_activity)
        {
            DestroyWindow(m_activity);
            m_activity = nullptr;
        }
        return;
    }
    if (m_activity)
    {
        DestroyWindow(m_activity);
        m_activity = nullptr;
    }
    KillTimer(GetHwnd(), m_timer);
    try
    {
        auto locations = m_pending.get();
        if (!relevant) return;
        if (locations.empty())
        {
            if (m_action == SymbolAction::Peek)
            {
                if (!m_hover) m_pMainWindow->ShowDefinitionPreview(m_position, "No definition found.", false);
            }
            else if (m_action == SymbolAction::References) MessageBoxW(GetHwnd(), L"No indexed references found.", L"RevPad", MB_OK);
            else findReplaceFindFunction(m_pMainWindow, CUnicodeUtils::StdGetUnicode(GetCurrentWord(false)));
            return;
        }
        if (m_action == SymbolAction::Peek)
        {
            const auto& target = locations.front();
            auto tip = CUnicodeUtils::StdGetUTF8(target.path) + ":" + std::to_string(target.line + 1) + target.preview;
            m_pMainWindow->ShowDefinitionPreview(m_position, tip.c_str(), m_hover);
            return;
        }
        size_t selected = 0;
        if (locations.size() > 1)
        {
            HMENU menu = CreatePopupMenu();
            if (!menu) return;
            OnOutOfScope(DestroyMenu(menu));
            for (const auto& loc : locations)
            {
                auto label = loc.path + L":" + std::to_wstring(loc.line + 1) + L":" + std::to_wstring(loc.column + 1);
                for (size_t p = 0; (p = label.find(L'&', p)) != std::wstring::npos; p += 2)
                    label.insert(p, 1, L'&');
                AppendMenuW(menu, MF_STRING, ++selected, label.c_str());
            }
            POINT point{};
            GetCursorPos(&point);
            auto choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, GetHwnd(), nullptr);
            if (!choice) return;
            selected = choice - 1;
        }
        const auto& target = locations[selected];
        if (OpenFile(target.path.c_str(), OpenFlags::AddToMRU) >= 0)
        {
            auto pos = Scintilla().PositionRelativeCodeUnits(Scintilla().PositionFromLine(target.line), target.column);
            GotoLine(target.line);
            Scintilla().GotoPos(pos);
        }
    }
    catch (const LanguageServer::StillLoading& e)
    {
        // A name search could open an unrelated function, so ask the user to retry instead.
        if (!relevant || m_hover) return;
        if (m_action == SymbolAction::Peek)
            m_pMainWindow->ShowDefinitionPreview(m_position, e.what(), false);
        else
            MessageBoxW(GetHwnd(), CUnicodeUtils::StdGetUnicode(e.what()).c_str(), L"RevPad - Symbol Lookup", MB_OK | MB_ICONINFORMATION);
    }
    catch (const std::exception& e)
    {
        if (!relevant) return;
        if (m_hover) return;
        MessageBoxW(GetHwnd(), CUnicodeUtils::StdGetUnicode(e.what()).c_str(), L"RevPad - Symbol Lookup", MB_OK | MB_ICONINFORMATION);
        if (m_action == SymbolAction::Definition) findReplaceFindFunction(m_pMainWindow, CUnicodeUtils::StdGetUnicode(GetCurrentWord(false)));
    }
}

HRESULT CCmdGotoSymbol::IUICommandHandlerUpdateProperty(REFPROPERTYKEY key, const PROPVARIANT* /*pPropVarCurrentValue*/, PROPVARIANT* pPropVarNewValue)
{
    if (UI_PKEY_Enabled == key)
    {
        if (HasActiveDocument())
        {
            const auto& doc       = GetActiveDocument();
            const auto& funcRegex = CLexStyles::Instance().GetFunctionRegexForLang(doc.GetLanguage());
            return UIInitPropertyFromBoolean(UI_PKEY_Enabled, supportsNavigation(doc) || !funcRegex.empty(), pPropVarNewValue);
        }
        return UIInitPropertyFromBoolean(UI_PKEY_Enabled, false, pPropVarNewValue);
    }
    return E_NOTIMPL;
}

void CCmdGotoSymbol::TabNotify(TBHDR* ptbHdr)
{
    if (ptbHdr->hdr.code == TCN_SELCHANGE)
        OnLangChanged();
}

void CCmdGotoSymbol::OnLangChanged()
{
    InvalidateUICommand(cmdPeekDefinition, UI_INVALIDATIONS_PROPERTY, &UI_PKEY_Enabled);
    InvalidateUICommand(cmdClangReferences, UI_INVALIDATIONS_PROPERTY, &UI_PKEY_Enabled);
    InvalidateUICommand(UI_INVALIDATIONS_PROPERTY, &UI_PKEY_Enabled);
}
