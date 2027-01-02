# RevPad review, 2 January 2027

> This report describes the original checkout at `2d392b93`. Line numbers and reproduction results refer to that revision. See [Unreleased](CHANGELOG.md#unreleased) for the subsequent fixes. Native Windows and macOS verification remains pending.

Reviewed main at `2d392b93`. This is a review of the editor, recovery, session storage, clipboard, search and selected platform adapters. The fixes and regression cases below are recommendations. No application or test sources changed.

## Fix first

### 1. Move to Trash can delete the file just created by Save As

**High · reproduced on Linux, traced on macOS.** Open a missing path A with `--newifmissing` or `--wait`, type text and choose Move File to Trash. Confirm A, choose Save at the close prompt and save as B. The handler then trashes B and can close the tab. B was never the subject of the deletion confirmation.

[Application.cpp](src/gtk/Application.cpp#L1584) passes NewTab for a missing file. [Tab initialization](src/gtk/Application.cpp#L1173) retains a file object and sets needsSaveAs. [Action enablement](src/gtk/Application.cpp#L244) checks only the file object. [deleteFile](src/gtk/DocumentCommands.cpp#L689) calls cancelClose, which can run [saveDocument](src/gtk/DocumentCommands.cpp#L139) and replace tab.file at line 228. The trash call uses that new value. The [Windows command](src/Commands/CmdFiles.cpp#L326) copies its destination before closing.

A temporary GTK fixture opened A with MissingFile::NewTab, entered text, confirmed the real Trash and Save dialogs and chose B in Save As. The action was enabled. A test double at the GIO boundary recorded a request for B and returned failure. The saved text remained in B. This verifies the wrong target without moving any file to Trash. The command-line flags were traced to the same mode.

Disable deletion for pending files and guard the command itself. Retain the confirmed file and recheck identity after the prompt. Test both launch options, saving as B and cancelling. B and any independently created A must survive.

### 2. Windows formatted copy and cut can crash with long font names

**High · Windows · source trace.** A custom style can carry a font family whose UTF-8 representation exceeds the fixed storage in [GetHtmlSelection](src/Commands/CmdClipboard.cpp#L40). The same storage is used again when the selection changes style. [Style parsing](src/LexStyles.cpp#L123) accepts the name, [lexer setup](src/ScintillaWnd.cpp#L1189) converts it to UTF-8 and [Scintilla](ext/scintilla/src/Editor.cxx#L6232) returns the whole name including the terminator. This affects the formatted paths in [Cut and Copy](src/Commands/CmdClipboard.cpp#L252).

Use the string-returning StyleGetFont overload declared in [ScintillaCall.h](ext/scintilla/include/ScintillaCall.h#L195). Cover multibyte font names and mixed styles. Verify plain text, HTML and undo after Cut.

### 3. Two instances can combine the wrong file and undo history

**High · reproduced on Linux in the shared GTK preferences code.** Two writers started with the same empty settings. Writer A saved file A and an undo marker at index zero. Writer B saved file B without history. A fresh reader returned `file:///b undo=A-history-marker`. The test used the real Preferences serializer, lock, merge and reader with an isolated config directory. It demonstrated the mismatched record. It did not replay the marker as an edit.

[setSession](src/gtk/Preferences.cpp#L234) replaces the local undo group. [flush](src/gtk/Preferences.cpp#L153) removes only keys in the writer's old baseline. A key created by A survives B's merge. [session](src/gtk/Preferences.cpp#L222) joins by index. The [fingerprint check](src/gtk/SessionUndo.cpp#L60) rejects different contents. Identical contents, including two empty files, can still accept another document's valid history. [Multiple instances](src/gtk/Application.cpp#L1640) are supported.

Replace the documents and undo group together under the same lock. Test two writers with identical final bytes and different prior edits. Reopen B and verify that Undo cannot reveal A's prior text. Preserve unrelated preference changes.

### 4. Windows can miss an external replacement during editing or recovery

**High · Windows · source trace.** Replace an open file with different, same-length contents while preserving the original modification time, then save. [HasFileChanged](src/DocumentManager.cpp#L638) compares the timestamp. [Replace](src/WindowsFile.h#L26) compares the expected timestamp and checks size, attributes and time again during staging. Those checks cannot detect a replacement completed before staging with the same metadata. [Draft restoration](src/WindowTabs.cpp#L143) makes the same attachment decision using time. A stale draft can become attached to the replacement.

Keep a digest of the bytes read and compare it before saving and attaching a draft. The [GTK native save](src/gtk/DocumentFile.cpp#L202) and [draft check](src/gtk/Application.cpp#L1149) already use digests. Test ordinary save, automatic save and restart after replacement. Preserve the external file and recover mismatched drafts separately.

## Failure handling and resource use

### 5. Failed Windows saves can edit the document

**Medium · Windows · source trace.** Enable trailing whitespace trimming or final newline insertion in EditorConfig. Make the destination unwritable and cancel any elevation prompt. [PrepareSave](src/WindowDocuments.cpp#L171) changes live text inside an undo group before [SaveFile](src/WindowDocuments.cpp#L304). A write failure returns without rolling back. The edits are undoable but the failed command has changed text and history.

Stage the transformation and apply it after success as in [GTK](src/gtk/DocumentCommands.cpp#L203). Test Save and background Save All with a forced write failure. Compare text, selection, dirty state, undo and redo before and after.

### 6. Windows can recover edits the user discarded

**Medium · Windows · source trace.** If the draft cannot be removed, [Remove](src/DraftFile.cpp#L129) reports failure. [ForgetDraft](src/WindowTabs.cpp#L115) ignores it and releases ownership. [CloseTab](src/WindowDocuments.cpp#L715) proceeds. Startup scans the surviving draft again. [GTK finishClose](src/gtk/DocumentCommands.cpp#L604) propagates the failure.

Keep failed cleanup visible and retryable. Test a locked draft during Discard and after a successful save. Preserve the tab on failed discard and distinguish cleanup failure from failed document writes. Also check the staging handle close result in [DraftFile::Write](src/DraftFile.cpp#L90).

### 7. A single folder search result can retain an entire large line

**Medium · reproduced on Linux.** Calling the actual [previewMarkup](src/gtk/FolderSearch.cpp#L66) with a 1 MiB full-line match produced 1,048,583 bytes. The 480-byte setting bounds some context but the end of the match extends the preview. [readMatches](src/gtk/FolderSearch.cpp#L85) caps the result count at 2,000. The [worker](src/gtk/FolderSearch.cpp#L184) also reads a whole JSON line before parsing. Large matches can exhaust memory or stall GTK when the results are inserted. No crash was reproduced.

Limit preview bytes including the highlighted span, preserve the true navigation range and cap aggregate result memory. Test long lines, multibyte boundaries, markup escaping and cancellation.

### 8. Draft recovery loads every snapshot into memory before opening tabs

**Medium · Linux and macOS · source trace.** [readDrafts](src/gtk/Drafts.cpp#L87) reads whole files, checks record shape and encoding, then retains all text in a vector. [Startup](src/gtk/Application.cpp#L1508) runs this synchronously even when tab restoration is disabled. [Reopen](src/gtk/DocumentCommands.cpp#L641) does the same scan for one draft. Regular file loading has a [size check](src/gtk/DocumentFile.cpp#L73). Many large drafts can stall startup or exhaust memory.

Read one requested draft directly and recover startup entries incrementally with size and memory limits. Report skipped records and leave them intact. Test a large set alongside unreadable and malformed records.

### 9. Reopen consumes the history entry before success

**Medium · Linux and macOS · source trace.** [reopen](src/gtk/DocumentCommands.cpp#L630) pops the entry and updates the action before loading. A temporarily inaccessible file loses its retry entry. A missing or busy kept draft can silently fall back to the disk file, which may have different text. The later identity check only protects selection restoration.

Retain the entry until the requested file or draft opens successfully. Test an unavailable file and a held draft lease, then retry after restoring access.

## Conventions and platform coverage

- [LinuxEditorRegression.cpp](tools/fixtures/LinuxEditorRegression.cpp) has 3,369 physical lines, 1,369 over the project limit. Split by fixture responsibility with shared helpers and a thin dispatcher. The source count excluded vendored dependencies.
- [Preferences::flush](src/gtk/Preferences.cpp#L125) schedules a retry on lock contention. [Destruction](src/gtk/Preferences.cpp#L119) removes the timer. Closing while the lock is held can lose the final session update. Test shutdown with another writer holding the lock and check the next startup.
- The [macOS CTest branch](CMakeLists.txt#L326) includes editor, session and version checks. Review session, GTK review and command-line tests are registered on Linux only. Add portable coverage for the shared code, with platform-specific setup for the bundled review engine and launcher. This is a test coverage gap. It does not establish a missing macOS feature.
- Existing feature differences are tracked in [LINUX-DIFFERENCES.md](LINUX-DIFFERENCES.md). The save, deletion and recovery differences above affect the same user operations across ports.

## Graphical verification

The Release and ASan/UBSan builds were current. All 12 CTest cases passed in each build on an isolated Xvfb server, with a private session bus and temporary settings. The display socket was matched to the Xvfb process before launch. The sanitizer configuration disables leak detection. Neither suite reported a sanitizer error. No native Windows or macOS build was run. No application crash was reproduced.

- The earlier Scheme console mapping failure did not recur in either isolated run. Its original cause remains unconfirmed.
- Both suites logged a GTK critical warning during linux_editor. A further run with a GTK log handler traced it to the [file chooser fixture](tools/fixtures/LinuxEditorRegression.cpp#L1005). The return address immediately follows gtk_file_chooser_select_all. The timer checks visibility and calls Select All before checking the folder and selection. GTK reported an invalid tree model at that point. The test retries and eventually passes. Wait for the list model to be populated before selecting. The trace rules out the workspace navigation call for this warning.
- The [fixed buffer inventory](FIXED-BUFFERS-2027-01-02.md) covers the additional Windows tab rendering, path, locale, scripting and cross-platform input findings. The GTK clipboard probe and lexer measurements are recorded there.
