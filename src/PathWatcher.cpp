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
#include "stdafx.h"
#include "PathWatcher.h"
#include <cstddef>
#include <map>
#include <memory>

namespace
{
// Larger bursts are more efficiently handled by a single tree refresh.
constexpr size_t maxIncrementalChanges = 20;
constexpr DWORD notificationBufferSize = 4096;

struct Watch
{
    explicit Watch(const std::wstring& directory)
        : path(directory)
        , handle(CreateFileW(path.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr))
    {
    }

    bool Start()
    {
        request = {};
        return ReadDirectoryChangesW(handle, buffer, sizeof(buffer), FALSE,
                                     FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME,
                                     nullptr, &request, nullptr) != FALSE;
    }

    void Collect(DWORD bytes, CPathWatcher::Changes& changes) const
    {
        constexpr size_t header = offsetof(FILE_NOTIFY_INFORMATION, FileName);
        size_t offset = 0;
        while (bytes <= sizeof(buffer) && bytes - offset >= header &&
               changes.paths.size() < maxIncrementalChanges)
        {
            const auto* entry = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(buffer + offset);
            const auto remaining = bytes - offset;
            if (!entry->FileNameLength || entry->FileNameLength % sizeof(wchar_t) ||
                entry->FileNameLength > remaining - header)
                break;
            auto fullPath = path;
            if (fullPath.back() != L'\\')
                fullPath += L'\\';
            fullPath.append(entry->FileName, entry->FileNameLength / sizeof(wchar_t));
            changes.paths.emplace_back(entry->Action, std::move(fullPath));
            if (!entry->NextEntryOffset)
                return;
            if (entry->NextEntryOffset < header + entry->FileNameLength ||
                entry->NextEntryOffset >= remaining || entry->NextEntryOffset % alignof(FILE_NOTIFY_INFORMATION))
                break;
            offset += entry->NextEntryOffset;
        }
        // Zero bytes means the OS notification buffer overflowed.
        changes.refresh = true;
        changes.paths.clear();
    }

    std::wstring path;
    CAutoFile handle;
    OVERLAPPED request{};
    alignas(FILE_NOTIFY_INFORMATION) BYTE buffer[notificationBufferSize]{};
    bool cancelled = false;
};
}

CPathWatcher::CPathWatcher()
    : m_port(CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1))
{
    if (m_port)
        m_worker = std::jthread([this](std::stop_token stop) { WorkerThread(stop); });
}

void CPathWatcher::WakeWorker()
{
    if (m_port)
        PostQueuedCompletionStatus(m_port, 0, 0, nullptr);
}

void CPathWatcher::RemovePath(const std::wstring& path)
{
    std::lock_guard lock(m_guard);
    if (m_paths.erase(path))
        WakeWorker();
}

void CPathWatcher::ClearPaths()
{
    std::lock_guard lock(m_guard);
    m_paths.clear();
    m_changed = {};
    WakeWorker();
}

void CPathWatcher::AddPath(const std::wstring& path)
{
    std::lock_guard lock(m_guard);
    if (!path.empty() && m_paths.insert(path).second)
        WakeWorker();
}

CPathWatcher::Changes CPathWatcher::GetChangedPaths()
{
    std::lock_guard lock(m_guard);
    return std::exchange(m_changed, {});
}

void CPathWatcher::WorkerThread(std::stop_token stop)
{
    // Only this thread touches directory handles and their OVERLAPPED buffers.
    // Even a cancelled request owns its buffer until completion is dequeued.
    std::map<OVERLAPPED*, std::unique_ptr<Watch>> pending;
    std::stop_callback wake(stop, [this] { WakeWorker(); });
    for (;;)
    {
        DWORD bytes = 0;
        ULONG_PTR key = 0;
        OVERLAPPED* request = nullptr;
        const bool ok = GetQueuedCompletionStatus(m_port, &bytes, &key, &request, INFINITE) != FALSE;
        if (!request)
        {
            // Path changes and shutdown post a wakeup with no I/O request.
            std::set<std::wstring> added;
            {
                std::lock_guard lock(m_guard);
                if (!stop.stop_requested())
                    added = m_paths;
            }
            for (const auto& [id, watch] : pending)
            {
                if (watch->cancelled || added.erase(watch->path))
                    continue;
                watch->cancelled = true;
                CancelIoEx(watch->handle, id);
            }
            for (const auto& path : added)
            {
                if (stop.stop_requested())
                    break;
                auto watch = std::make_unique<Watch>(path);
                if (!watch->handle || !CreateIoCompletionPort(watch->handle, m_port, 0, 0))
                    continue;
                auto* id = &watch->request;
                auto item = pending.emplace(id, std::move(watch)).first;
                if (!item->second->Start())
                    pending.erase(item);
            }
        }
        else
        {
            auto it = pending.find(request);
            if (it == pending.end())
                continue;
            auto& watch = *it->second;
            bool keep = false;
            if (ok && !watch.cancelled && !stop.stop_requested())
            {
                std::lock_guard lock(m_guard);
                keep = m_paths.contains(watch.path);
                if (keep && !m_changed.refresh)
                    watch.Collect(bytes, m_changed);
            }
            if (!keep || !watch.Start())
                pending.erase(it);
        }
        if (stop.stop_requested() && pending.empty())
            return;
    }
}
