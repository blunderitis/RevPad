// Part of RevPad, derived from BowPad.
//
// Copyright (C) 2013-2017, 2020-2022 - Stefan Kueng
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

#pragma once
#include "ICommand.h"
#include "RevPadUI.h"
#include "ScintillaWnd.h"

#include <string>
#include <vector>
#include <chrono>
#include <unordered_set>
#include <unordered_map>
#include <deque>
#include <thread>
#include <list>
#include <atomic>
#include <condition_variable>
#include <mutex>

struct WorkItem
{
    DocID                    m_id;
    std::string              m_lang;
    std::string              m_regex;
    std::string              m_autoCRegex;
    std::string              m_data;
    std::vector<std::string> m_trimTokens;
    sptr_t                   m_currentPos = -1;
};

class CCmdFunctions final : public ICommand
{
public:
    CCmdFunctions(void* obj);
    ~CCmdFunctions() override;

    bool Execute() override { return false; }
    UINT GetCmdId() override { return cmdFunctions; }
    bool IsItemsSourceCommand() override { return true; }

private:
    HRESULT IUICommandHandlerUpdateProperty(REFPROPERTYKEY key, const PROPVARIANT* pPropVarCurrentValue, PROPVARIANT* pPropVarNewValue) override;
    HRESULT IUICommandHandlerExecute(UI_EXECUTIONVERB verb, const PROPERTYKEY* key, const PROPVARIANT* pPropVarValue, IUISimplePropertySet* pCommandExecutionProperties) override;

    void    TabNotify(TBHDR* ptbHdr) override;
    void    ScintillaNotify(SCNotification* pScn) override;
    void    OnTimer(UINT id) override;
    void    OnDocumentOpen(DocID id) override;
    void    OnDocumentSave(DocID id, bool bSaveAs) override;
    void    OnLangChanged() override;
    void    OnDocumentClose(DocID id) override;
    void    QueueScan(DocID id);

    void    InvalidateFunctionsEnabled();
    void    InvalidateFunctionsSource();
    void    PopulateFunctions(IUICollectionPtr& collection);
    void    SetWorkTimer(int ms) const;
    void    ThreadFunc(bool bAutoComplete);

private:
    size_t                                                           m_autoScanLimit;
    UINT                                                             m_timerID;
    std::vector<sptr_t>                                              m_menuData;
    std::chrono::time_point<std::chrono::steady_clock>               m_funcProcessingStartTime;
    CScintillaWnd                                                    m_edit;

    std::deque<DocID>                                                m_eventData;
    std::list<WorkItem>                                              m_fileData;
    std::unordered_map<std::string, std::unordered_set<std::string>> m_langData;
    std::thread                                                      m_thread;
    std::mutex                                                       m_fileDataMutex;
    std::condition_variable                                          m_fileDataCv;
    std::recursive_mutex                                             m_langDataMutex;
    std::atomic_bool                                                 m_bRunThread = false;
};
