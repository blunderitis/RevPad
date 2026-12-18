// Part of RevPad, derived from BowPad.
//
// Copyright (C) 2014-2016, 2018-2023 - Stefan Kueng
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
#include "BaseWindow.h"
#include "GitStatus.h"
#include "PathWatcher.h"
#include "ICommand.h"
#include <atomic>
#include <functional>
#include <list>
#include <memory>
#include <thread>

using ItemHandler = std::function<bool(HTREEITEM)>;

class FileTreeItem
{
public:
    std::wstring path;
    std::wstring displayPath;
    bool         isDir = false;
    bool         isDot = false;
    bool         busy  = false;
    bool         maxDummy = false;
};

class FileTreeData
{
public:
    std::wstring                               refreshPath;
    HTREEITEM                                  refreshRoot = nullptr;
    std::vector<std::unique_ptr<FileTreeItem>> data;
};

class CFileTree
    : public CWindow
    , public ICommand
{
public:
    CFileTree(HINSTANCE hInst, void* obj);
    ~CFileTree() override;

    bool         Init(HINSTANCE hInst, HWND hParent);
    const GitStatusMap* gitMarks = nullptr;
    void UpdateGitLabels();
    void NavigateChangedFile(bool previous);
    bool PreviewImage(std::wstring path);
    void ApplyWorkspaceMode(unsigned generation, bool changesOnly);
    bool HasExplicitWorkspace() const { return m_explicitWorkspace; }
    bool NeedsWorkspaceMode() const { return m_chooseView; }
    void SetChangesOnly(bool enabled);
    bool ChangesOnly() const { return m_changesOnly; }
    unsigned WorkspaceGeneration() const { return m_workspaceGeneration; }
    GitDirectories GetGitDirectories() const;
    bool         TracksDocuments() const { return m_trackDocuments; }
    void         EnableDocumentTracking() { m_trackDocuments = true; }
    void         Clear();
    void         SetPath(const std::wstring& path, bool forceRefresh = true, bool openedFolder = false);
    std::wstring GetPath() const { return m_path; }
    HTREEITEM    GetHitItem() const;
    void         ExpandItem(HTREEITEM hItem, bool expand);
    void         Refresh(HTREEITEM refreshRoot, bool force = false, bool expanding = false);
    std::wstring GetPathForHitItem(bool* isDir, bool* isDot) const;
    std::wstring GetPathForSelItem(bool* isDir, bool* isDot) const;
    std::wstring GetPathForItem(HTREEITEM hItem) const;
    std::wstring GetDirPathForHitItem() const;

    void OnThemeChanged(bool bDark) override;
    bool Execute() override;
    UINT GetCmdId() override;

    void BlockRefresh(bool bBlock);

protected:
    LRESULT CALLBACK WinMsgHandler(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) override;

    HTREEITEM   RecurseTree(HTREEITEM hItem, ItemHandler handler);
    HTREEITEM   GetItemForPath(const std::wstring& expandpath);
    void        FinishListings();
    void        ApplyListing(std::unique_ptr<FileTreeData> data, bool expanding);
    void        DiscardListings(HTREEITEM root, const std::wstring& path);
    void        MarkActiveDocument(bool ensureVisible, bool followDocument);
    void        SetActiveItem(HTREEITEM hItem);
    static bool PathIsChild(const std::wstring& parent, const std::wstring& child);
    void        HandleChangeNotifications();
    bool        InsertItem(const FileTreeItem* item, HTREEITEM parent, HTREEITEM insertAfter, const std::wstring& activePath);

    void TabNotify(TBHDR* ptbhdr) override;

    void CancelListings();

private:
    std::vector<std::wstring> ChangedFilePaths() const;
    bool                               m_explicitWorkspace = false;
    bool                               m_chooseView = false;
    bool                               m_changesOnly = false;
    bool                               m_refreshAfterListing = false;
    unsigned                           m_workspaceGeneration = 0;
    bool                               m_trackDocuments = false;
    std::wstring                       m_path;
    std::wstring                       m_imagePath, m_imageTab;
    int                                m_nBlockRefresh;
    bool                               m_bRootBusy;
    HTREEITEM                          m_activeItem;
    bool                               m_bBlockExpansion;
    struct Listing
    {
        std::unique_ptr<FileTreeData> result;
        bool expanding = false;
        std::atomic_bool ready = false;
        std::jthread worker; // Joined before the result and completion flag are destroyed.
    };
    std::list<Listing> m_listings;
    std::map<HTREEITEM, std::unique_ptr<FileTreeData>> m_data;
    CPathWatcher                       m_pathWatcher;
    HFONT                              m_hFont;
};
