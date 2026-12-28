# RevPad code review: bugs and crashes

Reviewed in two rounds on 2026-12-24: commit `692d3bac` (v2.2) plus the uncommitted changes in the working tree. No source files were changed.

## How to read this

Each finding has an ID, a location and what triggers it. The **Check** label says how far it was verified:

| Label | Meaning |
|---|---|
| **Reproduced** | Triggered in the real Linux app, or in a test program built from the RevPad source |
| **Confirmed** | Source checked twice: by the reviewer, and again by a second reviewer or when compiling this report |
| **Traced** | Code path followed by one reviewer, not checked a second time |
| **Likely** | Depends on something that could not be checked here, stated in the finding |

Windows code cannot be built on the Linux machine used, so no Windows finding is marked Reproduced. The `sktoolslib` submodule was not checked out. Line numbers refer to the working tree and will drift as the code changes.

## Most serious

| | Problem | Platform | Check |
|---|---|---|---|
| [W66](#w66) | Unsaved edits restored at startup are marked as saved, cannot be saved, and are then lost | Windows | Confirmed |
| [W1](#w1) | A failed save is treated as successful; the draft is deleted and the file is left truncated | Windows | Confirmed |
| [W2](#w2) | A failed administrator save is reported as success | Windows | Confirmed |
| [W3](#w3) | Saving an EUC-JP file empties it | Windows | Confirmed |
| [W67](#w67) | Resting the mouse on a long list of numbers crashes RevPad | Windows | Confirmed |
| [W4](#w4) | Opening a file while a dialog is up mixes up two documents | Windows | Confirmed |
| [W5](#w5), [W68](#w68) | Old undo history is replayed onto different text | Windows | Confirmed |
| [W6](#w6) | Save All edits the active document instead of the one being saved | Windows | Confirmed |
| [W70](#w70) | Closing a tab whose file was deleted can close a second tab or crash | Windows | Confirmed |
| [L4](#l4), [W69](#w69) | With Auto Save on, dialogs save edits before you can discard them | All | L4 reproduced, W69 confirmed |
| [L22](#l22) | A few characters of Julia code freeze the editor | All | Reproduced on Linux |
| [L1](#l1) | Regex search or the Functions list crashes on a long line | Linux, macOS | Reproduced |
| [L10](#l10) | Closing a tab while it prints crashes RevPad | Linux, macOS | Reproduced |
| [L24](#l24) | One malformed line in `settings.ini` erases all settings | Linux, macOS | Reproduced |
| [L2](#l2) | A New Copy tab can vanish without a prompt | Linux, macOS | Reproduced |
| [L3](#l3) | A second instance takes over the first one's live drafts | Linux, macOS | Confirmed |

Four root causes account for several findings each:

1. **Results of saves and opens are ignored** (W1, W2, W8, W15, W95). `OpenFile` also returns `false`, which callers read as tab 0.
2. **Undo history is restored without checking the text** (W5, W15, W66, W68). The GTK port already stores a content hash (`src/gtk/SessionUndo.cpp`). `EditorHistory::Restore`, which the Windows port uses, does not.
3. **Files are overwritten in place on Windows** (W1, W2, W3). If the write goes wrong, the old content is already gone.
4. **Auto Save runs when a dialog opens** (L4, L14, W69).

---

## Linux and macOS

### High

<a id="l1"></a>
#### L1. Regex search or the Functions list crashes on a long line
- **Where:** `src/gtk/FindBar.cpp:109` (`setFlags`); `src/gtk/Functions.cpp:13` through `src/FunctionSignature.h`
- **Check:** Reproduced (segmentation fault in the release build)
- **Cause:** Both use Scintilla's `Cxx11RegEx`, which runs `std::regex` over whole lines. The GCC library version recurses per character and overflows the stack. `catch` cannot stop that.
- **Trigger:** Tick Regex and search `.*` in a file with a 40,000-character line, such as minified JavaScript. A 10,000-character line survived. Opening the Functions list on a `.js` file with 100,000 consecutive spaces on one line also crashes.

<a id="l2"></a>
#### L2. A New Copy tab can vanish without a prompt
- **Where:** `src/gtk/Application.cpp:3166`
- **Check:** Reproduced
- **Cause:** A new copy counts as unsaved only through `unsavedCopy`. After a restart, restoring undo history puts the editor back at its save point, and `unsavedCopy` is set again only `if (file && !tab->file)`. An untitled copy has no `file`, so the tab looks clean and its draft is deleted on close.
- **Trigger:** New Copy, type a character, Undo, quit, start, quit, start. The copy is gone.

<a id="l3"></a>
#### L3. A second instance takes over the first one's live drafts
- **Where:** `src/gtk/Drafts.cpp:52` (`readDrafts`); `src/gtk/Application.cpp:3150`, `:2920`
- **Check:** Confirmed
- **Cause:** `revpad --multiple` restores every draft in the shared folder and reuses the same draft paths. Nothing marks a draft as in use. The Windows port has `DraftFile::Claim` for this.
- **Trigger:** Type in an untitled tab in A. Start B with `--multiple`, which opens the same draft. Keep typing in A and close it, then close B. B's older text overwrites A's.

<a id="l4"></a>
#### L4. "Discard local edits and reload" overwrites the file with those edits
- **Where:** `src/gtk/Application.cpp:1522`; auto-save on focus loss
- **Check:** Reproduced with a simulated focus-out event, because the test display had no window manager
- **Cause:** The confirmation dialog takes focus from the editor. With Auto Save on, losing focus saves the buffer. The reload then reads the edits back and clears the undo history.
- **Trigger:** Turn on Auto Save, edit a file, choose Reload, confirm. The original file content is lost.

<a id="l10"></a>
#### L10. Closing a tab while it is printing crashes RevPad
- **Where:** `src/gtk/Print.cpp` (`draw-page`, and `SetPrintColourMode` after the run)
- **Check:** Reproduced (segmentation fault in the release build, heap-use-after-free in the sanitizer build)
- **Cause:** Printing runs a nested event loop and the window still accepts input. Closing the tab frees the editor that the print job uses.
- **Trigger:** Print or export a file of about 6,000 lines and press Ctrl+W while the pages render.

<a id="l22"></a>
#### L22. A few characters of Julia code freeze the editor (all platforms)
- **Where:** `ext/lexilla/lexers/LexJulia.cxx`, character literal handling around lines 628-662 (upstream code)
- **Check:** Reproduced in the real app
- **Trigger:** Open a `.jl` file that contains only `x('}`, with no newline. Highlighting never returns and the window stops responding. Windows uses the same Lexilla source.

<a id="l24"></a>
#### L24. One malformed line in `settings.ini` erases all settings
- **Where:** `src/gtk/Preferences.cpp:55-72`
- **Check:** Reproduced twice
- **Cause:** The parse result is ignored, so a broken file loads as empty. The next change writes that empty configuration back.
- **Trigger:** Add a line without `=` to `settings.ini`, then open any file. Fonts, custom commands, pins, bookmarks and the saved session are gone.

### Medium

#### L5. Open Terminal or file manager crashes if the working directory was deleted
- **Where:** `src/gtk/Application.cpp:1409`
- **Check:** Reproduced (`std::filesystem::filesystem_error`, abort)
- **Trigger:** Start RevPad in a folder, delete the folder, then open a terminal from an untitled tab with no workspace.

#### L6. A file deleted or changed on disk cannot be saved back to its own path
- **Where:** `src/gtk/Application.cpp:1277`, `:1291`; `src/gtk/FileWatch.cpp:65`
- **Check:** Reproduced for Save and Save As
- **Cause:** A missing file counts as "changed on disk". The message suggests Reload, which also fails, or Save As, which hits the same check for the same path even after you confirm the overwrite. Running `touch` on the file is enough to block Save, because the modification time is part of the check. Auto Save stops as well.

#### L7. Replace All with `^` matches text it has just exposed
- **Where:** `src/ReplaceAll.h` (shared with Windows)
- **Check:** Reproduced
- **Trigger:** Replace `^\t` with nothing. All leading tabs go, not just one. `^a` on `aaab` leaves `b` instead of `aab`.

#### L8. `\u20AC` in a regex replacement inserts one invalid byte
- **Where:** `src/ReplacementEscapes.h` (shared with Windows)
- **Check:** Reproduced (the document is no longer valid UTF-8)
- **Cause:** `result += static_cast<char>(byte)` keeps only the low 8 bits. `\xE9` and `\d233` have the same problem.

#### L9. Escaped backslashes in regex replacements are unescaped twice
- **Where:** `src/gtk/FindBar.cpp:163`
- **Check:** Reproduced
- **Trigger:** Replace with `\\n` to insert a literal `\n`. A line break is inserted.

#### L11. One unreadable untracked file breaks review progress
- **Where:** `src/Review/Session.cpp:132`, `:454`, `:490` (shared with Windows)
- **Check:** Reproduced in `Session::changes` with an unreadable file
- **Trigger:** The workspace has an untracked file you cannot read, or a log that is being written. Mark Reviewed then fails for every file.

#### L12. Files over 2 GB load into a document that uses 32-bit positions
- **Where:** `src/gtk/Application.cpp:2993`, `:1465`
- **Check:** Likely; not run with a file that large

#### L14. Sort Lines corrupts text if Auto Save runs behind its dialog
- **Where:** `src/gtk/SortLines.cpp`
- **Check:** Reproduced with a simulated focus-out event
- **Cause:** Line positions are read before the dialog opens. Auto Save can trim the text while the dialog is up, so the positions are stale when the sort runs.
- **Trigger:** Auto Save on, `trim_trailing_whitespace = true`, unsaved lines with trailing spaces, then Sort Lines. The test result contained 16 NUL bytes and duplicated lines.

#### L23. Replacing one changed file with a symlink breaks the Checkpoint view (shared with Windows)
- **Where:** `src/Review/Session.cpp`, `Session::changes`, the `snapshot` loop
- **Check:** Reproduced
- **Cause:** `fs::file_size` follows the link and throws, which ends the whole comparison.
- **Trigger:** Edit a file, save a checkpoint, then replace the file with a link to a folder or a missing file. No changes are listed for any file.

#### L25. Opening a named pipe freezes RevPad for good
- **Where:** `src/gtk/Application.cpp`, `openDocument`; `src/gtk/TextFormat.cpp`, `loadText`
- **Check:** Reproduced
- **Cause:** The file is read on the main thread, which waits forever for a writer.
- **Trigger:** Click a named pipe in the All Files tree, or run `revpad pipe`.

#### L26. Saving drops access control lists and extended attributes
- **Where:** `src/gtk/Application.cpp`, `saveDocument` (`g_file_replace_contents`)
- **Check:** Reproduced on Linux
- **Trigger:** Save a file that has an ACL. The ACL is gone, and its mask becomes real group permissions, so the owning group can end up with more access than before.

#### L27. Follow File misses updates
- **Where:** `src/gtk/FileWatch.cpp:49-62`
- **Check:** Reproduced
- **Trigger:** Follow a log through a symbolic link: nothing appears. Or follow a log that another program opens, appends to and closes every 100 ms: nothing appears until it stops, because each event restarts the 200 ms timer.

#### L28. A second instance reverts the first one's settings
- **Where:** `src/gtk/Preferences.cpp`, `flush()`
- **Check:** Reproduced by changing the file from outside, as a second instance would
- **Cause:** Each process loads the file once and always writes its complete copy back.
- **Trigger:** Run A, then B with `--multiple`. Change custom commands in B, then open a file in A. B's change is lost.

#### L29. RevPad hangs on exit if `clangd` is started through a wrapper script
- **Where:** `src/gtk/ClangLookup.cpp`, `~Server`
- **Check:** Reproduced with a wrapper that does not use `exec`
- **Cause:** Only the wrapper is killed. The real server keeps the pipe open and the reader thread is waited for on the main thread.

#### L30. `charset = utf-16le` in EditorConfig misreads existing files
- **Where:** `src/gtk/TextFormat.cpp`, `loadText`, `decodeFile`
- **Check:** Reproduced
- **Trigger:** With that rule, a plain ASCII file opens as Chinese characters, or not at all if its length is odd.

#### L31. Toggle Comment twice does not restore the text (shared with Windows)
- **Where:** `src/LineComments.h`, `toggleLineComments`
- **Check:** Reproduced in the real app
- **Cause:** The first toggle loses the selection, so the second acts on one line only.
- **Trigger:** Select all in a file with `a();`, `b();` and `c();` on separate lines, and toggle twice. Only the first line is uncommented.

#### L32. Changed Functions misses or misattributes functions (shared with Windows)
- **Where:** `src/Review/Functions.h`, `changedFunctions`
- **Check:** Reproduced
- **Cause:** Braces inside strings and characters count as code. For Python, the end of a function is taken from the next `{` anywhere in the file.
- **Trigger:** Change a line in a C++ function that contains `if (c == '{')`: nothing is listed. In a Python file with a dictionary near the end, a change in `g` lists `f` as well.

#### L33. A reviewed submodule stays reviewed after it changes again (shared with Windows)
- **Where:** `src/Review/Session.cpp`, `Session::changes`, `fileVersion`
- **Check:** Reproduced
- **Trigger:** Mark a changed submodule reviewed, then check out another commit in it. It still counts as reviewed. The same happens after `chmod +x` on a reviewed file.

#### L34. Comparing files with long changed lines takes many seconds (shared with Windows)
- **Where:** `src/GitDiff.cpp`, word comparison in `CompareGitText`
- **Check:** Timings reproduced; the effect in the window was not observed
- **Trigger:** A CSV file of 1,000 by 1,000 values with every value changed took 24.5 s. Sixty changed lines of 60 KB each took 68 s.

#### L35. Git change bars ignore the encoding you chose
- **Where:** `src/gtk/GitChanges.cpp:49`, `:134`
- **Check:** Likely; read in the source, not run
- **Trigger:** Reopen a file with a manually chosen encoding such as CP437. Unchanged non-ASCII lines are expected to show as modified, and reverting one could insert garbled text.

#### L36. Closing the window with a ribbon menu open can crash
- **Where:** the menu comes from `src/gtk/Ribbon.cpp:418-424`; the failure is in GTK's window cleanup
- **Check:** Invalid access reproduced. The release build crashed only with a debug setting that overwrites freed memory, so a crash in normal use is likely but intermittent. Whether RevPad or GTK is at fault is not known.
- **Trigger:** Open a file, open "More Code commands" in the ribbon, then close the window.

#### L37. Split Lines never finishes in a very narrow text area
- **Where:** `src/gtk/EditCommands.cpp`, `split-lines`; `ext/scintilla/src/Editor.cxx:1787-1811`
- **Check:** Reproduced
- **Trigger:** Show line endings, zoom in very far or make the window very narrow, then Select All and Split Lines.

### Low

| ID | Where | Problem | Check |
|---|---|---|---|
| L13 | `src/SchemeRuntime.cpp`, `Process::write` | If the Scheme evaluator died while idle, the next evaluation can end RevPad with SIGPIPE. A test showed GLib normally ignores the signal once an application is registered, so this mostly concerns unusual setups. | Likely |
| L15 | `src/gtk/Application.cpp:1478` | Reloading a `--newifmissing` tab leaves it marked unsaved, and Save asks for a new location. | Reproduced |
| L16 | `src/gtk/Application.cpp:1472` | The `*` stays in the title after reloading a tab whose only change was its encoding. | Confirmed |
| L17 | `src/gtk/CodeReview.cpp`, `ScannerLinux.cpp` | Closing the app during a build can leave `make` or `cargo` running. | Likely |
| L18 | `src/gtk/SchemeConsole.cpp`, `command()` | Cancelling the install prompt discards the typed expression. | Confirmed |
| L19 | `src/Review/Session.cpp:247` | An untracked nested repository or symbolic link blocks checkpoints. Possibly intended. | Confirmed |
| L20 | `src/GitDiff.cpp`, `src/Review/Editor.h` | Reverting a change in a file with bare CR line endings can lose a blank line. LF and CRLF files showed no errors in 60,000 random cases each; mixes with bare CR failed 1,480 times. | Reproduced in the diff engine |
| L21 | `ext/lexilla/lexers/LexAbaqus.cxx:291` | Bytes above 127 index before the start of a table. Found by the sanitizer run; the wrong read is small. This is upstream code. | Reproduced |
| L38 | `src/gtk/Application.cpp`, `documentFormat` | Applying Document Format rewrites mixed line endings even if you changed only the tab width. | Reproduced |
| L39 | `src/gtk/SessionUndo.cpp` | Undo history is stored in `settings.ini` without a limit. Pasting and undoing 30 MB made the file 42 MB, and every later settings change rewrites it. | Size reproduced |
| L40 | `src/gtk/TextFormat.cpp`, `prepareSave` | Saving an empty file adds a newline when `insert_final_newline = true`. | Reproduced |
| L41 | `src/gtk/Application.cpp:2069` | The session is saved only on a normal close. After a crash or logout, the tabs from the previous clean exit come back. | Traced |
| L42 | `src/gtk/Main.cpp` | Ctrl+C on a waiting `revpad --wait` can end the whole editor if that command started it. | Traced |
| L43 | `src/SchemeSource.cpp:551` | Closing the window can wait for a Scheme project scan on a slow disk. | Traced |
| L44 | `src/gtk/Application.cpp`, `askCreateFile` | A symbolic link to a missing file can be neither opened nor created. | Likely |
| L45 | `src/Review/Session.cpp`, `Session::texts` | In the Staged view, a file with a merge conflict looks completely deleted. Shared. | Reproduced |
| L46 | `src/Review/Session.cpp`, `Session::changes` | In a repository without commits, a staged file that was then deleted is listed as added. Shared. | Reproduced |
| L47 | `src/IncludeGraph.cpp` | `#import` and `#include_next` are missing from the dependency view. Shared. | Reproduced |
| L48 | `src/Review/Functions.h`, `ReviewLines` | A comment containing `(` on the line before a function hides that function from Changed Functions. Shared. | Reproduced |
| L49 | `src/Review/ProjectTools.cpp`, `location()` | One very long build output line can stall the build log; 149 KB took 9.6 s. Shared. | Reproduced |
| L50 | `src/gtk/Completion.cpp:255`, `ext/tinyexpr` | Typing `=` after an extremely long list or sum on one line overflows the stack. It takes over 100,000 items here. See W67 for the much lower limit on Windows. | Reproduced in the parser |
| L51 | `ext/lexilla/lexers/LexIndent.cxx:50`, `LexBasic.cxx:77` | Upstream highlighters read slightly outside their tables, for example on a text file that starts with blank lines. Several others (LaTeX, NSIS, OCaml and more) failed internal checks on random text; release behaviour was not checked. | Reproduced |
| L52 | `ext/scintilla/gtk/ScintillaGTK.cxx:1136` | The horizontal scroll bar gets a wrong size if the margins are wider than the editor. | Seen in random tests |

---

## Windows

### Critical

<a id="w1"></a>
#### W1. A failed save is treated as successful
- **Where:** `src/DocumentManager.cpp:995-997`, `:1067`; `src/MainWindow.cpp:2901-2914`
- **Check:** Confirmed
- **Cause:** `SaveDoc` ends with `if (!ok) ShowFileSaveError(...); return true;`. The caller then marks the tab clean and calls `ForgetDraft`. The file was already truncated by `CREATE_ALWAYS`.
- **Trigger:** Save when the disk is full or a network share drops. An error appears, but the tab looks saved and closes without a prompt. Moving a tab to another window ignores the failure too: the new window gets a cut-off copy and the original tab is closed.

<a id="w2"></a>
#### W2. A failed administrator save is reported as success
- **Where:** `src/RevPad.cpp:625-652`; `src/DocumentManager.cpp:1035-1051`
- **Check:** Confirmed
- **Cause:** The elevated helper ignores `WriteFile` errors and always deletes the temporary file. The parent takes "temporary file is gone" as success.
- **Trigger:** Save a protected file, accept the prompt, and have the write fail because the file is locked or the disk is full. No error is shown.

<a id="w3"></a>
#### W3. Saving an EUC-JP file empties it
- **Where:** `src/DocumentManager.cpp:381-394`, `:683`, `:929-948`
- **Check:** Code confirmed. That Windows maps EUC-JP to the unsupported code page 51932 comes from documentation.
- **Cause:** On load, the UTF-8 fallback only computes a length; the conversion still uses the unsupported code page. On save, conversion returns 0 characters and writing 0 bytes counts as success.

<a id="w66"></a>
#### W66. Unsaved edits restored at startup are marked as saved and then lost
- **Where:** `src/MainWindow.cpp:4399-4403`, `:4492`, `:2830`; `src/Commands/CmdSession.cpp:142-157`, `:306`
- **Check:** Confirmed. The same sequence of editor calls was also reproduced with the repository's Scintilla on Linux.
- **Cause:** On exit, the session stores the undo history of a tab that has unsaved edits. At the next start that history is applied to the old text from disk, which moves the document off its save point without a notification. Restoring the draft then sets `m_bNeedsSaving = !attached || !sci.Modify()`, which is false, and `m_bIsDirty` was never set.
- **Trigger:** Default settings. Open a saved file, type in the middle, close RevPad without saving, start it again. The edits are there, but Ctrl+S does nothing. The next edit makes the draft timer delete the recovery file, and closing the tab does not ask. Text typed at the very end of the file usually escapes this.

### High

<a id="w4"></a>
#### W4. Opening a file while a dialog is up mixes up two documents
- **Where:** `src/MainWindow.cpp:4787-4802`
- **Check:** Confirmed
- **Cause:** With the window disabled, `OpenFile` leaves the current tab selected but still points the editor at the new document.
- **Trigger:** Leave Settings open, double-click a file in Explorer, close Settings, then type and save. Edits go into the new file's document while RevPad saves the old one, and the edits are marked saved.

<a id="w5"></a>
#### W5. Old undo history is replayed onto different text
- **Where:** `src/MainWindow.cpp:5405-5414`, `:4711`; `src/Commands/CmdSession.cpp`; `src/EditorHistory.h`
- **Check:** Confirmed for reload; session restore traced
- **Cause:** `EditorHistory::Restore` checks lengths, not content. On reload, `doc = docReload` runs before `docReload.m_position.m_undoData = {}`, so only the local copy is cleared.
- **Trigger:** Edit and save A, switch to B, change A with `git pull`, return to A and press Ctrl+Z. Text changes in unrelated places. The same happens when a file changes between sessions.

<a id="w6"></a>
#### W6. Save All edits the active document instead of the one being saved
- **Where:** `src/MainWindow.cpp:2892-2899`, `:2809`; `src/Commands/CmdBlanks.cpp:21`; `src/Commands/CmdFiles.cpp:182`
- **Check:** Confirmed
- **Cause:** `SaveDoc` runs `cmdTrim` and `EnsureNewLineAtEnd`, and both work on the active editor. Save All calls `SaveDoc` for background tabs without activating them.
- **Trigger:** `.editorconfig` sets `trim_trailing_whitespace` or `insert_final_newline`. Edit a background tab, then Save All. The background file is saved without those changes, and the active document is modified instead.

#### W7. ASCII files are locked to a 7-bit code page, damaging later text
- **Where:** `src/DocumentManager.cpp:653-690`; `src/MainWindow.cpp:5315`
- **Check:** Logic confirmed. That Windows maps the detected `US-ASCII` to code page 20127 is likely, not tested.
- **Trigger:** Open a UTF-8 file whose first non-ASCII character comes after 128 KB, or have another program add "é" to an open ASCII file. The text is misread, and saving writes the damage to disk.

#### W8. "Keep our changes" reloads from disk even if the save failed
- **Where:** `src/MainWindow.cpp:5331`
- **Check:** Confirmed

#### W9. Reloading a read-only tab keeps the old text but marks it current
- **Where:** `src/MainWindow.cpp:5385-5415`
- **Check:** Confirmed
- **Cause:** Scintilla refuses `ClearAll` and `AppendText` on a read-only document, yet the new timestamp is taken.

#### W10. Custom styles and extensions are erased by a later settings save
- **Where:** `src/LexStyles.cpp:937-1001`
- **Check:** Confirmed
- **Cause:** User values are merged into the "original" data at load. On save nothing looks different from the original, so the section is deleted.
- **Trigger:** Change a colour, restart, then pick a language for any file.

#### W11. RevPad crashes when `userconfig` cannot be written
- **Where:** `src/LexStyles.cpp:913-916`, `:1025-1028`
- **Check:** Confirmed
- **Trigger:** A portable copy in a folder the user cannot write to; then pick a language for a file.

#### W12. "Download and install" an update quits without asking to save
- **Where:** `src/AppUtils.cpp:276`
- **Check:** Confirmed. Drafts may recover some of the text.

#### W13. Rectangular sort corrupts text and can crash
- **Where:** `src/Commands/CmdSort.cpp`, `CCmdSort::Execute`
- **Check:** Confirmed
- **Cause:** With "Remove duplicates", the list gets shorter but the loop still reads one entry per line, past the end. Separately, each cell is deleted using the new text's length, at positions that are stale after the first length change.
- **Trigger:** Sort a column containing `a`, `ccc`, `bb`, or a column with two equal cells and "Remove duplicates" ticked.

#### W14. Spell check can hit a breakpoint and crash with word wrap on
- **Where:** `src/Commands/CmdSpellcheck.cpp:189-232`
- **Check:** Confirmed, except for how Scintilla clamps positions at the end of the text
- **Cause:** A display line is used as a document line, giving position -1. The loop then reaches an unconditional `DebugBreak()`.
- **Trigger:** Spell check and wrap on, a file with a few long paragraphs, scrolled down.

#### W15. Session restore applies a missing file's state to another document
- **Where:** `src/MainWindow.cpp:4698`, `:4702`; `src/Commands/CmdSession.cpp:237`, `:403`
- **Check:** Confirmed
- **Cause:** `OpenFile` returns `false`, which is 0, and callers read that as the first tab. "Restore last closed tab" has the reverse problem: it treats -1 as success and 0 as failure.
- **Trigger:** Exit with a file open, delete it, restart. Its caret, settings and undo history go to another tab. `RevPad /wait missing.txt` can also wait on the wrong tab.

<a id="w67"></a>
#### W67. Hovering over a long list of numbers crashes RevPad
- **Where:** `src/MainWindow.cpp:4086`, `:4097`; `src/AutoComplete.cpp:592`; recursion in `ext/tinyexpr/tinyexpr.c`
- **Check:** Confirmed. The parser was reproduced crashing with a 1 MB stack, the Windows default; the exact limit on Windows is unknown.
- **Cause:** The text under the mouse goes to an expression parser with no length limit, and that parser recurses once per comma.
- **Trigger:** With default settings, rest the mouse on a line with more than about 10,000 to 20,000 comma-separated numbers without spaces, such as minified JSON.

<a id="w68"></a>
#### W68. Ctrl+opening a file into the current tab gives it the previous file's undo history
- **Where:** `src/MainWindow.cpp:4711-4717`, `:4743-4792`, `:4539`, `:4558`
- **Check:** Confirmed. The editor call sequence was also reproduced on Linux.
- **Cause:** The new document takes over the tab's ID while the editor still shows the old file. The tab change then saves the old file's caret, folds and undo history into the new document's record and restores them onto it.
- **Trigger:** Edit and save A, Ctrl+open B from the file tree, press Ctrl+Z. Text in B is damaged.

<a id="w69"></a>
#### W69. With Auto Save on, RevPad's own dialogs save the file before you answer
- **Where:** `src/Commands/CmdFiles.cpp:400-418`; dialogs in `src/MainWindow.cpp:2863`, `:3272`, `:5320`, `:5355`
- **Check:** Confirmed
- **Cause:** A dialog takes focus from the editor, and losing focus triggers Auto Save.
- **Trigger:** With Auto Save on (off by default), close a changed tab and choose Don't Save: the edits are already on disk. The "file changed outside" prompt overwrites the outside version before you choose. Reload and Save As are affected too. This is the Windows form of L4.

<a id="w70"></a>
#### W70. Closing a background tab whose file was deleted can close a second tab or crash
- **Where:** `src/MainWindow.cpp:3268`, `:4596`, `:5446`; `src/TabBar.cpp:301-316`
- **Check:** Confirmed in the source; the crash itself was not observed
- **Cause:** Activating the tab detects the missing file and closes the tab from inside `CloseTab`. The outer call then continues with the old index.
- **Trigger:** A changed background tab's file is deleted. Click its X, choose Close, then Don't Save. The neighbouring tab can go too. If the tab was the last one, the code erases an invalid iterator.

### Medium

| ID | Where | Problem and trigger | Check |
|---|---|---|---|
| W16 | `src/DocumentManager.cpp:647` | A read error looks like the end of the file. A network drop opens a truncated file with no error, and saving destroys the original. | Confirmed |
| W17 | `src/DocumentManager.cpp:924-951` | The "write as is" fallback is decided per block, so one file can end up with two encodings. | Confirmed |
| W18 | `src/DocumentManager.cpp:929` | Characters are silently replaced by similar ones: "Łódź" saved as Windows-1252 becomes "Lódz". | Confirmed |
| W19 | `src/DocumentManager.cpp:340`, `:858` | Emoji are damaged when loading or saving UTF-32 files. | Confirmed |
| W20 | `src/DocumentManager.cpp:252`, `:283` | An emoji that straddles a 128 KB block in a UTF-16 file is lost. | Confirmed |
| W21 | `src/Commands/CmdFindReplace.cpp:134-153` | `\n` is rewritten inside `[...]` and after `\\`. Replacing `foo[^\n]*` on `foo(a) bar` leaves `(a) bar`. | Confirmed |
| W22 | `src/Commands/CmdFindReplace.cpp:1431` | Find Previous uses a dangling string pointer in regex mode after a folder search. | Confirmed |
| W23 | `src/Commands/CmdFindReplace.cpp:2035` | Folder search shows a message box per unreadable file from its worker thread, and exit hangs while one is open. | Confirmed |
| W24 | `src/Commands/CmdFindReplace.cpp:2093` | Folder function search skips files whose language is detected from content. | Confirmed |
| W25 | `src/LexStyles.cpp:612-630` | The search thread and the UI change the same list without a lock. | Confirmed |
| W26 | `src/Commands/CmdBookmarks.cpp`, `OnDocumentClose` | Closing a background tab stores the active tab's bookmarks under the closed file's name. | Confirmed |
| W27 | `src/Commands/CmdPrint.cpp` | Printing never ends if the margins exceed the page, for example on labels about 2 inches high or less with the default margins. | Confirmed |
| W28 | `src/Commands/CmdClipboard.cpp`, `CCmdCut` | Shift+Cut copies the wrong HTML, because it is built after the cut. | Confirmed |
| W29 | `src/Commands/CmdLanguage.cpp:170`, `:201`; `src/RevPad.cpp:100` | Language packs are downloaded from the v1.5 tag, but the version check compares them with the current app (2.2). The packs in that tag report version 1.5.0, so every download is rejected. | Confirmed |
| W30 | `src/LexStyles.cpp:779-797` | An undefined `$(name)` in a user style file hits `DebugBreak()` on every start. | Confirmed |
| W31 | `src/LexStyles.cpp:457`, `:466` | `DetectionString+` without `DetectionStringExts` crashes at startup. | Confirmed |
| W32 | `src/LexStyles.cpp:361`, `:643` | A user's extension override is ignored for built-in extensions such as `.h`. | Confirmed |
| W33 | `src/AutoComplete.cpp:128`, `:538` | Typing `if c:` and Enter inserts the first entry of `C:\`, even with autocomplete off. | Confirmed |
| W34 | `src/AutoComplete.cpp:301-413` | Suggestions containing a colon, such as `xs:element>`, cannot be accepted. | Confirmed |
| W35 | `src/AppUtils.cpp:156` | The manual update check says "no updates" when automatic checks are off. | Confirmed |
| W36 | `src/FileTree.cpp:614-629` | The tree refreshes endlessly if the active file is under a hidden folder or a junction inside a visible subfolder. | Confirmed |
| W37 | `src/MainWindow.cpp:4295` | RevPad hangs past 2 GB when several URLs are on screen, because of a cast to `int`. | Confirmed |
| W38 | `src/Review/ProjectTools.cpp`, `location()` | A build is killed at its first diagnostic if the path has non-ASCII characters in a legacy code page. | Confirmed |
| W39 | `src/scripting/BasicScriptObject.cpp:1265` | The plugin call `SaveDoc(id, saveAs)` writes both values to the same variable. | Confirmed |
| W40 | `src/scripting/BasicScriptObject.cpp:1602` | A plugin that uses `SciGetLine` without arguments crashes RevPad. | Confirmed |
| W41 | `src/CommandPaletteDlg.cpp:294`, `:602` | Enter may read past the results after filtering. The missing check is confirmed; whether Windows resets the selection mark itself is not. | Likely |
| W42 | `src/Setup/CustomActions/CustomActions.cpp`, `UnregisterSparsePackage` | If `FindPackagesForUser` fails, the code reports it and then loops over an empty object, which crashes the uninstall step. | Confirmed |
| W64 | `src/Commands/CmdTail.cpp:42`, `:113` | Following a file shows nothing new. The document is made read-only and then `AppendText` is called on it, which Scintilla ignores. The new data counts as read, so it is not shown later either. | Confirmed |
| W65 | `src/MainWindow.cpp:1159` | A bad annotation pattern in a user style file throws from `std::regex` inside a timer, and nothing catches it. RevPad crashes when a file of that type is open. | Confirmed |
| W47 | `src/MainWindow.cpp:5267` | Ctrl+dragging a tab onto a folder overwrites an existing file of the same name. The prompt asks about copying but does not say a file will be replaced. | Confirmed |
| W71 | `src/ScintillaWnd.cpp:1549` | Edit Selection does nothing after Find Selected Next on the same word, so typing renames only one occurrence. | Confirmed |
| W72 | `src/ScintillaWnd.cpp:1483`, `:1585-1617` | In large files, Edit Selection can skip all matches before some point, giving a partial rename. A stored search position is reused for other words and tabs. | Confirmed |
| W73 | `src/ScintillaWnd.cpp:1484`, `src/Commands/CmdFindReplace.cpp:2745` | Match highlighting is missing with word wrap or folded code, because display lines are used as document lines. | Confirmed |
| W74 | `src/Commands/CmdLineWrap.h:42-90` | The horizontal scroll bar disappears for unwrapped files after wrap was turned on in another tab, also after a restart. | Confirmed |
| W75 | `src/MainWindow.cpp:2821-2905` | Save does not check whether the file changed on disk since RevPad last looked. A change made while you type is overwritten without a warning. The Linux port checks. | Traced |
| W76 | `src/MainWindow.cpp:4846-4849` | Moving a tab to another window hides a change made on disk, and the next save reverts that change. | Confirmed |
| W77 | `src/MainWindow.cpp:5176`, `:4833` | Moving a tab loses a manually chosen encoding. If detection guesses wrong, saving writes damaged text. | Traced |
| W78 | `src/MainWindow.cpp:5211`, `src/DocumentManager.cpp:1233` | Moving a tab opened with `/wait` ends the wait. Git then continues with an unfinished commit message. | Traced |
| W79 | `src/MainWindow.cpp:5415` | Reloading a file with the read-only attribute makes it editable without asking. | Confirmed |
| W80 | `src/MainWindow.cpp:3303-3323`, `:4558` | Closing a background tab moves the caret in the current tab to an old position. | Confirmed |
| W81 | `src/TabBar.cpp:729`, `:923` | Escape can stop working in every program. A tab drag registers it system-wide, and an interrupted drag never releases it. | Confirmed; how often drags are interrupted was not tested |
| W82 | `src/MainWindow.cpp`, `src/Commands/CmdSession.cpp:80` | Windows shutdown and sign-out are not handled. The old tab list comes back at the next start, and up to 5 seconds of edits are lost. | Likely; no handler exists in `src` |

### Low

| ID | Where | Problem | Check |
|---|---|---|---|
| W43 | `src/ExplorerCommandVerb/dllmain.cpp`, `Title` and `Invoke` | The items returned by `GetItemAt` are never released, so each right-click leaks memory in Explorer. The result is also used without a check. | Confirmed |
| W44 | `src/MainWindow.cpp:5394` | Each reload of a changed file under 2 MB leaks a document. | Confirmed |
| W45 | `src/DocumentManager.cpp:653` | The byte order mark becomes a character in the text after a reload. | Confirmed |
| W46 | `src/RevPad.cpp`, `ForwardToOtherInstance` | Relative paths fail with `/wait` or `/path:` if RevPad is already running. | Confirmed |
| W48 | `src/Commands/CmdFindReplace.cpp:2181` | An empty folder search fills the results with thousands of matches from one file. | Confirmed |
| W49 | `src/Commands/CmdRegexCapture.cpp` | Typo: `(!:` should be `(?:`. `\n` never matches in LF files, and `$1` shifts. | Confirmed |
| W50 | `src/Commands/CmdSpellcheck.cpp:376`, `:397` | Squiggles shift after accented letters, and corrections of words with apostrophes can leave leftovers. | Confirmed |
| W51 | `src/Commands/CmdPrint.cpp` | Cancelling Print to PDF leaves the view settings changed. | Confirmed |
| W52 | `src/Commands/CmdPrevNext.cpp` | Back/Forward records every caret move until Back is first used, and the list grows without limit. | Confirmed |
| W53 | `src/Commands/CmdFindReplace.cpp`, `DoSearchAll` | F3 after Find All uses the previous search options. | Confirmed |
| W54 | `src/Commands` (case conversion, HTML copy) | Case conversion deletes the text after a NUL character. HTML copy does not escape `&`. | Confirmed |
| W55 | `src/Commands/CmdFindReplace.cpp`, search worker | COM is not initialised on the thread, so encodings may be detected differently than in a tab. | Likely |
| W57 | `src/EditorConfigHandler.cpp:45` | Changes to `.editorconfig` need a restart. | Confirmed |
| W58 | `src/AutoComplete.cpp:630` | Typing `</` can freeze the editor in very large XML files. | Confirmed |
| W59 | `src/AutoComplete.cpp:57` | Each snippet edit leaks bitmaps. | Confirmed |
| W60 | `src/CustomLexers/LexSimple.cxx:604` | Line comments fold even with `foldComments` off (missing parentheses). | Confirmed |
| W61 | `src/ReviewTools.cpp`, `cmdMarkReviewed` | "Mark reviewed and advance" may use a stale iterator if a dialog opens meanwhile. | Confirmed |
| W62 | `src/SchemeSource.cpp:517` (uncommitted) | Scheme lookup ignores the workspace if the path's letter case differs. | Confirmed |
| W63 | `plugins/Copy`, `plugins/Calculate` | Copy retries with the wrong text. Calculate uses an undefined variable for hex on Shift-click. | Confirmed |
| W83 | `src/CustomTooltip.cpp:78`, `:91` | Each number or colour tooltip leaks a device context and a font. After several thousand, drawing fails across RevPad. | Confirmed |
| W84 | `src/MainWindow.cpp:4042-4082` | Hovering over a lone comma or bracket shows "Dec: 0". | Confirmed |
| W85 | `src/Commands/CmdLoadEncoding.cpp:69`, `:180` | The list of recently used encodings is reversed after a restart and drops the newest entry. | Traced |
| W86 | `src/ScintillaWnd.cpp:1633`, `:1644` | Brace matching can be skipped after a tab switch if both carets are at the same position. | Traced |
| W87 | `src/MainWindow.cpp:3331-3363` | Cancelling a quit partway does not bring back tabs that were already closed. | Traced |
| W88 | `src/MainWindow.cpp:3391` | Cancel in Close All But Current goes on to the next tab. | Traced |
| W89 | `src/MainWindow.cpp:2926` | Save All leaves the old "New 3" title on a background tab that was just saved under a name. | Traced |
| W90 | `src/MainWindow.cpp:2879`, `:2891` | If the first save of a `/newifmissing` tab fails, the next Ctrl+S no longer asks where to save. | Traced |
| W91 | `src/DocumentManager.cpp:414-431` | If a file in a double-byte code page ends in half a character, that byte is dropped. | Traced |
| W92 | `src/MainWindow.cpp:5485-5510` | After you close a deleted file's tab, the check for outside changes skips the next tab. | Traced |
| W93 | `src/TabBar.cpp:900` | A very short tab drag can open a new window by mistake. | Likely |
| W94 | `src/Commands/CmdSpellcheck.cpp:193` | Visible text near the end of a file may not be spell-checked. | Confirmed |
| W95 | `src/ReviewTools.cpp:272` | "Mark reviewed and advance" stops at a deleted file, an effect of W15. | Confirmed |

## Release tooling

**R1 (medium, Confirmed).** `tools/Release.ps1:99-109`: running `create-release.bat` with no arguments during a coordinated release replaces the draft's notes, which removes the `Release coordination` section, and uploads the Windows files again. The later release checks then fail.

---

## Test results

**Second round**

- **Random use:** a sanitizer build of the Linux app ran about 14,400 random actions in 27 runs. It led to L36, L37, L51 and L52. No AddressSanitizer memory error was reported, and 807 undo, save and text checks passed. Printing, Scheme, build and launch commands were excluded.
- **Git review code:** about 120 random repositories and 2,900 comparisons were checked against Git. Apart from the findings listed, the results matched.
- **Clean areas:** diffing correctness, whitespace and save rules, literal Replace All, undo history storage, drafts, and automatic braces and folding.
- **Disproving pass:** one reviewer tried to refute the findings that had been checked only once. W56 was removed, because no code calls the function it described. L14 was wrong as first written and was replaced by a reproduced variant. L17, W41 and W55 stay undecided and are marked Likely.

**First round**

- The Linux app was built with AddressSanitizer and UndefinedBehaviorSanitizer. The `--core`, `--images`, `--scheme`, `--session`, `--review`, `--projects` and default editor test runs all passed, as did the review regression program. `--command-line` was not run.
- The sanitizers reported only L21 and a function pointer type mismatch in Scintilla's generated GTK code, which is harmless in practice.
- The default run also logged a GTK warning about `gtk_tree_model_foreach`. It comes from the test itself (`tools/fixtures/LinuxEditorRegression.cpp:1005`), not from the app.
- The uncommitted Scheme changes held up: 200,000 random inputs caused no crash or hang. W62 is the only problem found in them.

## Not covered

- **Not read:** about half of `ext/coolsb/coolscroll.cpp`, `src/Document.cpp`, `packaging/`, and the `msbuild.yml` and `codeql.yml` workflows.
- **Partly read:** `src/MainWindow.cpp` lines 1960-2700, plugin callbacks in `src/scripting`, and the drawing code in `src/TabBar.cpp`.
- **Tests:** nothing was run on Windows or macOS, on network drives, or with files over 2 GB. The simple custom highlighter (`LexSimple.cxx`) was not tested with random input.
- **Undecided:** two sets of GTK warnings from the random tests were not traced to a cause.
