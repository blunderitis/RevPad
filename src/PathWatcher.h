// Part of RevPad, derived from BowPad.
//
// Copyright (C) 2021-2022 - Stefan Kueng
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
#include "SmartHandle.h"
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

class CPathWatcher
{
public:
    struct Changes
    {
        bool refresh = false;
        std::vector<std::pair<DWORD, std::wstring>> paths;
    };

    CPathWatcher();
    void AddPath(const std::wstring& path);
    void RemovePath(const std::wstring& path);
    void ClearPaths();
    Changes GetChangedPaths();

private:
    void WorkerThread(std::stop_token stop);
    void WakeWorker();

    std::mutex m_guard;
    std::set<std::wstring> m_paths;
    Changes m_changed;
    CAutoGeneralHandle m_port;
    std::jthread m_worker; // Stop and join before closing the port or destroying shared state.
};
