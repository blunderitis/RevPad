# RevPad code review: bugs and crashes

Reviewed on 2026-12-24: commit `692d3bac` (v2.2) plus the uncommitted changes in the working tree. No source files were changed.

## How to read this

Each finding has an ID, a location, what triggers it, and a suggested fix. The **Check** label says how far it was verified:

| Label | Meaning |
|---|---|
| **Reproduced** | Triggered in the real Linux app, or in a test program built from the RevPad source |
| **Confirmed** | Source read twice, by the reviewer and again when compiling this report |
| **Traced** | Code path followed by one reviewer, not checked a second time |
| **Likely** | Depends on something that could not be checked here, stated in the finding |

Windows code cannot be built on the Linux machine used, so no Windows finding is marked Reproduced. The `sktoolslib` submodule was not checked out. Line numbers refer to the working tree and will drift as fixes land.

## Fix these first

| | Problem | Platform | Check |
|---|---|---|---|
| [W1](#w1) | A failed save is treated as successful; the draft is deleted and the file is left truncated | Windows | Confirmed |
| [W2](#w2) | A failed administrator save is reported as success | Windows | Confirmed |
| [W3](#w3) | Saving an EUC-JP file empties it | Windows | Confirmed |
| [W4](#w4) | Opening a file while a dialog is up mixes up two documents | Windows | Confirmed |
| [W5](#w5) | Old undo history is replayed onto different text | Windows | Confirmed |
| [W6](#w6) | Save All edits the active document instead of the one being saved | Windows | Confirmed |
| [L1](#l1) | Regex search or the Functions list crashes on a long line | Linux, macOS | Reproduced |
| [L2](#l2) | A New Copy tab can vanish without a prompt | Linux, macOS | Reproduced |
| [L3](#l3) | A second instance takes over the first one's live drafts | Linux, macOS | Confirmed |
| [L4](#l4) | "Discard local edits and reload" overwrites the file with those edits | Linux, macOS | Reproduced |

Three root causes account for several findings each:

1. **Results of saves and opens are ignored** (W1, W2, W8, W15). `OpenFile` also returns `false`, which callers read as tab 0. Return `-1` on failure.
2. **Undo history is restored without checking the text** (W5, W15). The GTK port already stores a content hash (`src/gtk/SessionUndo.cpp`). Moving that check into `EditorHistory::Restore` would protect both ports.
3. **Files are overwritten in place on Windows** (W1, W2, W3). Writing to a temporary file and swapping it in only on success would prevent the worst outcomes.

---

## Linux and macOS

### High

<a id="l1"></a>
#### L1. Regex search or the Functions list crashes on a long line
- **Where:** `src/gtk/FindBar.cpp:109` (`setFlags`); `src/gtk/Functions.cpp:13` through `src/FunctionSignature.h`
- **Check:** Reproduced (segmentation fault in the release build)
- **Cause:** Both use Scintilla's `Cxx11RegEx`, which runs `std::regex` over whole lines. The GCC library version recurses per character and overflows the stack. `catch` cannot stop that.
- **Trigger:** Tick Regex and search `.*` in a file with a 40,000-character line, such as minified JavaScript. A 10,000-character line survived. Opening the Functions list on a `.js` file with 100,000 consecutive spaces on one line also crashes.
- **Fix:** Check the longest line before a regex search and refuse above about 8 KB with a message. Longer term, use GRegex as `RegexCapture.cpp` does. The macOS limit will differ.

<a id="l2"></a>
#### L2. A New Copy tab can vanish without a prompt
- **Where:** `src/gtk/Application.cpp:3166`
- **Check:** Reproduced
- **Cause:** A new copy counts as unsaved only through `unsavedCopy`. After a restart, restoring undo history puts the editor back at its save point, and `unsavedCopy` is set again only `if (file && !tab->file)`. An untitled copy has no `file`, so the tab looks clean and its draft is deleted on close.
- **Trigger:** New Copy, type a character, Undo, quit, start, quit, start. The copy is gone.
- **Fix:** `if (!tab->file) tab->unsavedCopy = true;`

<a id="l3"></a>
#### L3. A second instance takes over the first one's live drafts
- **Where:** `src/gtk/Drafts.cpp:52` (`readDrafts`); `src/gtk/Application.cpp:3150`, `:2920`
- **Check:** Confirmed
- **Cause:** `revpad --multiple` restores every draft in the shared folder and reuses the same draft paths. Nothing marks a draft as in use. The Windows port has `DraftFile::Claim` for this.
- **Trigger:** Type in an untitled tab in A. Start B with `--multiple`, which opens the same draft. Keep typing in A and close it, then close B. B's older text overwrites A's.
- **Fix:** Hold a lock per draft while its tab is open, and skip locked drafts in `readDrafts`.

<a id="l4"></a>
#### L4. "Discard local edits and reload" overwrites the file with those edits
- **Where:** `src/gtk/Application.cpp:1522`; auto-save on focus loss
- **Check:** Reproduced with a simulated focus-out event, because the test display had no window manager
- **Cause:** The confirmation dialog takes focus from the editor. With Auto Save on, losing focus saves the buffer. The reload then reads the edits back and clears the undo history.
- **Trigger:** Turn on Auto Save, edit a file, choose Reload, confirm. The original file content is lost.
- **Fix:** Suppress auto-save while `reload` is running.

### Medium

#### L5. Open Terminal or file manager crashes if the working directory was deleted
- **Where:** `src/gtk/Application.cpp:1409`
- **Check:** Reproduced (`std::filesystem::filesystem_error`, abort)
- **Trigger:** Start RevPad in a folder, delete the folder, then open a terminal from an untitled tab with no workspace.
- **Fix:** Use the `std::error_code` form of `current_path` and fall back to the home folder.

#### L6. A file deleted on disk cannot be saved back to its own path
- **Where:** `src/gtk/Application.cpp:1277`, `:1291`; `src/gtk/FileWatch.cpp:65`
- **Check:** Reproduced for Save; Save As confirmed in the source
- **Cause:** A missing file counts as "changed on disk". The message suggests Reload, which also fails, or Save As, which hits the same check for the same path.
- **Fix:** Skip the check when the user confirmed the path in Save As, and let Save recreate a missing file.

#### L7. Replace All with `^` matches text it has just exposed
- **Where:** `src/ReplaceAll.h` (shared with Windows)
- **Check:** Reproduced
- **Trigger:** Replace `^\t` with nothing. All leading tabs go, not just one. `^a` on `aaab` leaves `b` instead of `aab`.
- **Fix:** Find all matches in the original text first, then replace from last to first.

#### L8. `\u20AC` in a regex replacement inserts one invalid byte
- **Where:** `src/ReplacementEscapes.h` (shared with Windows)
- **Check:** Reproduced (the document is no longer valid UTF-8)
- **Cause:** `result += static_cast<char>(byte)` keeps only the low 8 bits. `\xE9` and `\d233` have the same problem.
- **Fix:** Encode values of 0x80 and above as UTF-8.

#### L9. Escaped backslashes in regex replacements are unescaped twice
- **Where:** `src/gtk/FindBar.cpp:163`
- **Check:** Reproduced
- **Trigger:** Replace with `\\n` to insert a literal `\n`. A line break is inserted.
- **Fix:** Leave `\\` as two characters here, because Scintilla unescapes it afterwards. `RegexCapture.cpp` needs the current behaviour.

#### L10. Closing a tab while it is printing uses freed memory
- **Where:** `src/gtk/Print.cpp` (`draw-page`, and `SetPrintColourMode` after the run)
- **Check:** Likely. The ownership is clear from the code; whether GTK accepts input at that point was not tested.
- **Trigger:** Print several hundred pages and press Ctrl+W while they render.
- **Fix:** Disable the window until printing ends, or print from a separate copy of the document.

#### L11. One unreadable untracked file breaks review progress
- **Where:** `src/Review/Session.cpp:132`, `:454`, `:490` (shared with Windows)
- **Check:** Reproduced in `Session::changes` with an unreadable file
- **Trigger:** The workspace has an untracked file you cannot read, or a log that is being written. Mark Reviewed then fails for every file.
- **Fix:** Catch the error per file and carry on.

#### L12. Files over 2 GB load into a document that uses 32-bit positions
- **Where:** `src/gtk/Application.cpp:2993`, `:1465`
- **Check:** Likely; not run with a file that large
- **Fix:** Refuse such files, or create the document with `SC_DOCUMENTOPTION_TEXT_LARGE`. Catch `Scintilla::Failure` in either case.

### Low

| ID | Where | Problem | Fix | Check |
|---|---|---|---|---|
| L13 | `src/SchemeRuntime.cpp`, `Process::write` | If the Scheme evaluator died while idle, the next evaluation can end RevPad with SIGPIPE. A test showed GLib normally ignores the signal once an application is registered, so this mostly concerns unusual setups. | `signal(SIGPIPE, SIG_IGN)` at startup | Likely |
| L14 | `src/gtk/SortLines.cpp` | Line positions are read before the dialog. If a followed log reloads meanwhile, stale ranges are replaced. | Show the dialog first | Likely |
| L15 | `src/gtk/Application.cpp:1478` | Reloading a `--newifmissing` tab leaves it marked unsaved forever. | Clear `unsavedCopy` and `needsSaveAs` | Traced |
| L16 | `src/gtk/Application.cpp:1472` | The `*` stays in the title after reloading a tab whose only change was its encoding. | Update the title at the end of `reloadBuffer` | Traced |
| L17 | `src/gtk/CodeReview.cpp`, `ScannerLinux.cpp` | Closing the app during a build can leave `make` or `cargo` running. | Wait for jobs at shutdown | Likely |
| L18 | `src/gtk/SchemeConsole.cpp`, `command()` | Cancelling the install prompt discards the typed expression. | Clear it only on success | Traced |
| L19 | `src/Review/Session.cpp:247` | An untracked nested repository blocks checkpoints. Possibly intended. | Skip entries that are not regular files | Traced |
| L20 | `src/GitDiff.cpp`, `src/Review/Editor.h` | Reverting a change in a file with bare CR line endings can lose a blank line. LF and CRLF files showed no errors in 60,000 random cases each; mixes with bare CR failed 1,480 times. | Insert a separator when the restored text would join a CR to an LF | Reproduced in the diff engine |
| L21 | `ext/lexilla/lexers/LexAbaqus.cxx:291` | Bytes above 127 index before the start of a table. Found by the sanitizer run; the wrong read is small. This is upstream code. | Check `c >= 0`, and report it upstream | Reproduced |

---

## Windows

### Critical

<a id="w1"></a>
#### W1. A failed save is treated as successful
- **Where:** `src/DocumentManager.cpp:995-997`, `:1067`; `src/MainWindow.cpp:2901-2914`
- **Check:** Confirmed
- **Cause:** `SaveDoc` ends with `if (!ok) ShowFileSaveError(...); return true;`. The caller then marks the tab clean and calls `ForgetDraft`. The file was already truncated by `CREATE_ALWAYS`.
- **Trigger:** Save when the disk is full or a network share drops. An error appears, but the tab looks saved and closes without a prompt.
- **Fix:** `return ok;`, and make `SaveFile` return false when `SaveDoc` fails. Better, write to a temporary file and swap it in with `ReplaceFile`.

<a id="w2"></a>
#### W2. A failed administrator save is reported as success
- **Where:** `src/RevPad.cpp:625-652`; `src/DocumentManager.cpp:1035-1051`
- **Check:** Confirmed
- **Cause:** The elevated helper ignores `WriteFile` errors and always deletes the temporary file. The parent takes "temporary file is gone" as success.
- **Trigger:** Save a protected file, accept the prompt, and have the write fail because the file is locked or the disk is full. No error is shown.
- **Fix:** Check every read and write, delete the temporary file only on success, and check the helper's exit code.

<a id="w3"></a>
#### W3. Saving an EUC-JP file empties it
- **Where:** `src/DocumentManager.cpp:381-394`, `:683`, `:929-948`
- **Check:** Code confirmed. That Windows maps EUC-JP to the unsupported code page 51932 comes from documentation.
- **Cause:** On load, the UTF-8 fallback only computes a length; the conversion still uses the unsupported code page. On save, conversion returns 0 characters and writing 0 bytes counts as success.
- **Fix:** Map 51932 to 20932, or reject code pages that fail `IsValidCodePage`. Use `CP_UTF8` for the real fallback conversion. Treat an empty result from non-empty text as an error.

### High

<a id="w4"></a>
#### W4. Opening a file while a dialog is up mixes up two documents
- **Where:** `src/MainWindow.cpp:4787-4802`
- **Check:** Confirmed
- **Cause:** With the window disabled, `OpenFile` leaves the current tab selected but still points the editor at the new document.
- **Trigger:** Leave Settings open, double-click a file in Explorer, close Settings, then type and save. Edits go into the new file's document while RevPad saves the old one, and the edits are marked saved.
- **Fix:** Do not touch `m_editor` while the window is disabled. Queue the open instead.

<a id="w5"></a>
#### W5. Old undo history is replayed onto different text
- **Where:** `src/MainWindow.cpp:5405-5414`, `:4711`; `src/Commands/CmdSession.cpp`; `src/EditorHistory.h`
- **Check:** Confirmed for reload; session restore traced
- **Cause:** `EditorHistory::Restore` checks lengths, not content. On reload, `doc = docReload` runs before `docReload.m_position.m_undoData = {}`, so only the local copy is cleared.
- **Trigger:** Edit and save A, switch to B, change A with `git pull`, return to A and press Ctrl+Z. Text changes in unrelated places. The same happens when a file changes between sessions.
- **Fix:** Store a content hash with the history and discard it on a mismatch. Clear it whenever content is replaced.

<a id="w6"></a>
#### W6. Save All edits the active document instead of the one being saved
- **Where:** `src/MainWindow.cpp:2892-2899`, `:2809`; `src/Commands/CmdBlanks.cpp:21`; `src/Commands/CmdFiles.cpp:182`
- **Check:** Confirmed
- **Cause:** `SaveDoc` runs `cmdTrim` and `EnsureNewLineAtEnd`, and both work on the active editor. Save All calls `SaveDoc` for background tabs without activating them.
- **Trigger:** `.editorconfig` sets `trim_trailing_whitespace` or `insert_final_newline`. Edit a background tab, then Save All. The background file is saved without those changes, and the active document is modified instead.
- **Fix:** Attach the document being saved to the scratch editor and edit it there.

#### W7. ASCII files are locked to a 7-bit code page, damaging later text
- **Where:** `src/DocumentManager.cpp:653-690`; `src/MainWindow.cpp:5315`
- **Check:** Logic confirmed. That Windows maps the detected `US-ASCII` to code page 20127 is likely, not tested.
- **Trigger:** Open a UTF-8 file whose first non-ASCII character comes after 128 KB, or have another program add "é" to an open ASCII file. The text is misread, and saving writes the damage to disk.
- **Fix:** Treat 20127 as UTF-8, and detect again on automatic reload unless the user chose the encoding.

#### W8. "Keep our changes" reloads from disk even if the save failed
- **Where:** `src/MainWindow.cpp:5331`
- **Check:** Confirmed
- **Fix:** `if (!SaveDoc(docID)) return false;`. This works only once W1 is fixed.

#### W9. Reloading a read-only tab keeps the old text but marks it current
- **Where:** `src/MainWindow.cpp:5385-5415`
- **Check:** Confirmed
- **Cause:** Scintilla refuses `ClearAll` and `AppendText` on a read-only document, yet the new timestamp is taken.
- **Fix:** Turn read-only off before replacing the text and restore it afterwards.

#### W10. Custom styles and extensions are erased by a later settings save
- **Where:** `src/LexStyles.cpp:937-1001`
- **Check:** Confirmed
- **Cause:** User values are merged into the "original" data at load. On save nothing looks different from the original, so the section is deleted.
- **Trigger:** Change a colour, restart, then pick a language for any file.
- **Fix:** Keep a separate copy of the built-in values and compare against that.

#### W11. RevPad crashes when `userconfig` cannot be written
- **Where:** `src/LexStyles.cpp:913-916`, `:1025-1028`
- **Check:** Confirmed
- **Trigger:** A portable copy in a folder the user cannot write to; then pick a language for a file.
- **Fix:** Return if `_wfopen_s` fails.

#### W12. "Download and install" an update quits without asking to save
- **Where:** `src/AppUtils.cpp:276`
- **Check:** Confirmed. Drafts may recover some of the text.
- **Fix:** Close through `WM_CLOSE`, and start the installer only if the close went ahead.

#### W13. Rectangular sort corrupts text and can crash
- **Where:** `src/Commands/CmdSort.cpp`, `CCmdSort::Execute`
- **Check:** Confirmed
- **Cause:** With "Remove duplicates", the list gets shorter but the loop still reads one entry per line, past the end. Separately, each cell is deleted using the new text's length, at positions that are stale after the first length change.
- **Trigger:** Sort a column containing `a`, `ccc`, `bb`, or a column with two equal cells and "Remove duplicates" ticked.
- **Fix:** Store the start and end of each cell, pad the list with empty strings, and replace from the bottom up.

#### W14. Spell check can hit a breakpoint and crash with word wrap on
- **Where:** `src/Commands/CmdSpellcheck.cpp:189-232`
- **Check:** Confirmed, except for how Scintilla clamps positions at the end of the text
- **Cause:** A display line is used as a document line, giving position -1. The loop then reaches an unconditional `DebugBreak()`.
- **Trigger:** Spell check and wrap on, a file with a few long paragraphs, scrolled down.
- **Fix:** Convert with `DocLineFromVisible`, clamp both ends, and remove `DebugBreak()`.

#### W15. Session restore applies a missing file's state to another document
- **Where:** `src/MainWindow.cpp:4698`, `:4702`; `src/Commands/CmdSession.cpp:237`, `:403`
- **Check:** Confirmed
- **Cause:** `OpenFile` returns `false`, which is 0, and callers read that as the first tab. "Restore last closed tab" has the reverse problem: it treats -1 as success and 0 as failure.
- **Trigger:** Exit with a file open, delete it, restart. Its caret, settings and undo history go to another tab. `RevPad /wait missing.txt` can also wait on the wrong tab.
- **Fix:** Return -1 on failure and test `>= 0` in callers.

### Medium

| ID | Where | Problem and trigger | Fix | Check |
|---|---|---|---|---|
| W16 | `src/DocumentManager.cpp:647` | A read error looks like the end of the file. A network drop opens a truncated file with no error, and saving destroys the original. | Report the error and do not open the file | Confirmed |
| W17 | `src/DocumentManager.cpp:924-951` | The "write as is" fallback is decided per block, so one file can end up with two encodings. | Check the whole document first | Confirmed |
| W18 | `src/DocumentManager.cpp:929` | Characters are silently replaced by similar ones: "Łódź" saved as Windows-1252 becomes "Lódz". | Use `WC_NO_BEST_FIT_CHARS` and warn | Likely |
| W19 | `src/DocumentManager.cpp:340`, `:858` | Emoji are damaged when loading or saving UTF-32 files. | Use the actual output counts | Confirmed |
| W20 | `src/DocumentManager.cpp:252`, `:283` | An emoji that straddles a 128 KB block in a UTF-16 file is lost. | Carry the first half over | Confirmed |
| W21 | `src/Commands/CmdFindReplace.cpp:134-153` | `\n` is rewritten inside `[...]` and after `\\`. Replacing `foo[^\n]*` on `foo(a) bar` leaves `(a) bar`. | Skip escaped pairs and character classes | Confirmed |
| W22 | `src/Commands/CmdFindReplace.cpp:1431` | Find Previous uses a dangling string pointer in regex mode after a folder search. | Set the pointer after the rewrite | Confirmed |
| W23 | `src/Commands/CmdFindReplace.cpp:2035` | Folder search shows a message box per unreadable file from its worker thread, and exit hangs while one is open. | Add a quiet mode to `LoadFile` | Confirmed |
| W24 | `src/Commands/CmdFindReplace.cpp:2093` | Folder function search skips files whose language is detected from content. | Reattach the document afterwards | Confirmed |
| W25 | `src/LexStyles.cpp:612-630` | The search thread and the UI change the same list without a lock. | Add a mutex | Likely |
| W26 | `src/Commands/CmdBookmarks.cpp`, `OnDocumentClose` | Closing a background tab stores the active tab's bookmarks under the closed file's name. | Read them from the closing document | Confirmed |
| W27 | `src/Commands/CmdPrint.cpp` | Printing never ends if the margins exceed the page, for example on a label printer. | Stop when the position does not advance | Likely |
| W28 | `src/Commands/CmdClipboard.cpp`, `CCmdCut` | Shift+Cut copies the wrong HTML, because it is built after the cut. | Build it first | Confirmed |
| W29 | `src/Commands/CmdLanguage.cpp:170`, `:201`; `src/RevPad.cpp:100` | Language packs are downloaded from the v1.5 tag, but the version check compares them with the current app (2.2). The packs in that tag report version 1.5.0, so every download is rejected. | Build the URL from the current version | Confirmed |
| W30 | `src/LexStyles.cpp:779-797` | An undefined `$(name)` in a user style file hits `DebugBreak()` on every start. | Remove it and skip the variable | Confirmed |
| W31 | `src/LexStyles.cpp:457`, `:466` | `DetectionString+` without `DetectionStringExts` crashes at startup. | Pass `L""` as the default | Likely |
| W32 | `src/LexStyles.cpp:361`, `:643` | A user's extension override is ignored for built-in extensions such as `.h`. | Look in the user map first | Confirmed |
| W33 | `src/AutoComplete.cpp:128`, `:538` | Typing `if c:` and Enter inserts the first entry of `C:\`, even with autocomplete off. | Require a slash and honour the setting | Confirmed |
| W34 | `src/AutoComplete.cpp:301-413` | Suggestions containing a colon, such as `xs:element>`, cannot be accepted. | Cancel only for known snippets | Confirmed |
| W35 | `src/AppUtils.cpp:156` | The manual update check says "no updates" when automatic checks are off. | Test `force \|\| auto` | Confirmed |
| W36 | `src/FileTree.cpp:614-629` | The tree refreshes endlessly if the active file is under a hidden folder or a junction. | Do not refresh the folder just refreshed | Traced |
| W37 | `src/MainWindow.cpp:4295` | RevPad hangs past 2 GB when several URLs are on screen, because of a cast to `int`. | Remove the cast | Confirmed |
| W38 | `src/Review/ProjectTools.cpp`, `location()` | A build is killed at its first diagnostic if the path has non-ASCII characters in a legacy code page. | Catch the conversion error | Likely |
| W39 | `src/scripting/BasicScriptObject.cpp:1265` | The plugin call `SaveDoc(id, saveAs)` writes both values to the same variable. | Use `p1` and `p2` | Confirmed |
| W40 | `src/scripting/BasicScriptObject.cpp:1602` | A plugin that uses `SciGetLine` without arguments crashes RevPad. | Check the argument count every time | Confirmed |
| W41 | `src/CommandPaletteDlg.cpp:294`, `:602` | Enter may read past the results after filtering. The missing check is confirmed; whether Windows resets the selection mark itself is not. | Check the index against the size | Likely |
| W42 | `src/Setup/CustomActions/CustomActions.cpp`, `UnregisterSparsePackage` | If `FindPackagesForUser` fails, the code reports it and then loops over an empty object, which crashes the uninstall step. | Return after reporting | Confirmed |
| W64 | `src/Commands/CmdTail.cpp:42`, `:113` | Following a file shows nothing new. The document is made read-only and then `AppendText` is called on it, which Scintilla ignores. The new data counts as read, so it is not shown later either. | Turn read-only off around the append | Confirmed |
| W65 | `src/MainWindow.cpp:1159` | A bad annotation pattern in a user style file throws from `std::regex` inside a timer, and nothing catches it. RevPad crashes when a file of that type is open. | Compile the patterns once at load, inside a `try` | Confirmed |

### Low

| ID | Where | Problem | Check |
|---|---|---|---|
| W43 | `src/ExplorerCommandVerb/dllmain.cpp`, `Title` and `Invoke` | The items returned by `GetItemAt` are never released, so each right-click leaks memory in Explorer. The result is also used without a check. Use `ComPtr` and test it. | Confirmed |
| W44 | `src/MainWindow.cpp:5394` | Each reload of a changed file under 2 MB leaks a document. | Traced |
| W45 | `src/DocumentManager.cpp:653` | The byte order mark becomes a character in the text after a reload. | Traced |
| W46 | `src/RevPad.cpp`, `ForwardToOtherInstance` | Relative paths fail with `/wait` or `/path:` if RevPad is already running. | Traced |
| W47 | `src/MainWindow.cpp:5267` | Ctrl+dragging a tab onto a folder may overwrite an existing file without a specific warning. | Likely |
| W48 | `src/Commands/CmdFindReplace.cpp:2181` | An empty folder search fills the results with thousands of matches from one file. | Traced |
| W49 | `src/Commands/CmdRegexCapture.cpp` | Typo: `(!:` should be `(?:`. `\n` never matches in LF files, and `$1` shifts. | Traced |
| W50 | `src/Commands/CmdSpellcheck.cpp:376`, `:397` | Squiggles shift after accented letters, and corrections of words with apostrophes can leave leftovers. | Traced |
| W51 | `src/Commands/CmdPrint.cpp` | Cancelling Print to PDF leaves the view settings changed. | Traced |
| W52 | `src/Commands/CmdPrevNext.cpp` | Back/Forward records every caret move until Back is first used. | Traced |
| W53 | `src/Commands/CmdFindReplace.cpp`, `DoSearchAll` | F3 after Find All uses the previous search options. | Traced |
| W54 | `src/Commands` (case conversion, HTML copy) | Case conversion cuts the text at a NUL character. HTML copy does not escape `&`. | Traced |
| W55 | `src/Commands/CmdFindReplace.cpp`, search worker | COM is not initialised on the thread, so encodings may be detected differently than in a tab. | Likely |
| W56 | `src/KeyboardShortcutHandler.cpp`, `Reload` | Plugin shortcuts stop working after a reload, and removed shortcuts stay active. | Traced |
| W57 | `src/EditorConfigHandler.cpp:45` | Changes to `.editorconfig` need a restart. | Traced |
| W58 | `src/AutoComplete.cpp:630` | Typing `</` can freeze the editor in very large XML files. | Traced |
| W59 | `src/AutoComplete.cpp:57` | Each snippet edit leaks bitmaps. | Traced |
| W60 | `src/CustomLexers/LexSimple.cxx:604` | Line comments fold even with `foldComments` off (missing parentheses). | Traced |
| W61 | `src/ReviewTools.cpp`, `cmdMarkReviewed` | "Mark reviewed and advance" may use a stale iterator if a dialog opens meanwhile. | Likely |
| W62 | `src/SchemeSource.cpp:517` (uncommitted) | Scheme lookup ignores the workspace if the path's letter case differs. | Traced |
| W63 | `plugins/Copy`, `plugins/Calculate` | Copy retries with the wrong text. Calculate uses an undefined variable for hex on Shift-click. | Traced |

## Release tooling

**R1 (medium, Traced).** `tools/Release.ps1:119-127`: running `create-release.bat` with no arguments during a coordinated release replaces the draft's notes, which removes the `Release coordination` section, and uploads the Windows files again. The later release checks then fail. Refuse to continue when the draft body contains that section, or make packaging the default.

---

## Test results

- The Linux app was built with AddressSanitizer and UndefinedBehaviorSanitizer. The `--core`, `--images`, `--scheme`, `--session`, `--review`, `--projects` and default editor test runs all passed, as did the review regression program. `--command-line` was not run.
- The sanitizers reported only L21 and a function pointer type mismatch in Scintilla's generated GTK code, which is harmless in practice.
- The default run also logged one GTK warning, `gtk_tree_model_foreach: assertion 'GTK_IS_TREE_MODEL (model)' failed`. It was not investigated.
- The uncommitted Scheme changes held up: 200,000 random inputs caused no crash or hang. W62 is the only problem found in them.

Suggested regression tests: L1, L2, L5, L6, L7, L8 and L9 can each be added to `tools/fixtures/LinuxEditorRegression.cpp` in a few lines.

## Not covered

- **Not read:** `src/Theme.cpp`, `src/DocScroll.cpp`, `src/TabBtn.cpp`, `src/CustomTooltip.cpp`, `src/ProgressBar.cpp`, `src/Commands/CmdFont.cpp`, `src/CustomLexers/LexAHK.cxx`, `src/CustomLexers/LexLog.cxx`, `ext/coolsb`, `packaging/`, and the `msbuild.yml` and `codeql.yml` workflows.
- **Partly read:** `src/ScintillaWnd.cpp` (brace and tag matching), `src/Commands/CmdSelectTab.cpp`, `src/Commands/CmdLoadEncoding.cpp`, the end of `src/Commands/CmdHeaderSource.cpp`.
- **Tests:** nothing was run on Windows or macOS.
