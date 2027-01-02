# RevPad fixed buffer review, 2 January 2027

> This report describes the original checkout at `2d392b93`. Line numbers and reproduction results refer to that revision. See [Unreleased](CHANGELOG.md#unreleased) for the subsequent fixes. Native Windows and macOS verification remains pending.

Reviewed `2d392b93`. The inventory covers 69 mutable C and C++ character or byte arrays in first-party application and fixture code, counting both brace arrays and the GTK document reader's std::array. Related fixed storage is listed separately. Locations use source line numbers at the reviewed commit. Read-only literals, generated resources, vendored code and external submodules are outside that count. I checked library implementations where RevPad depends on their copy behavior. This is a source review except where a test is identified.

## Findings in priority order

1. **Windows formatted clipboard.** [CmdClipboard.cpp lines 41–42 and 94](src/Commands/CmdClipboard.cpp#L41) use one 40-byte array for font names. Scintilla returns the complete UTF-8 family name. Use the existing string-returning overload for both reads. See [finding 2](CODE-REVIEW-2027-01-02.md) for the call chain. In an isolated Linux GTK editor the string overload round-tripped a 45-byte family name. Formatted Cut of multilingual text produced the expected clipboard text and Undo restored the document. Windows formatted copy and cut were not executed.
2. **Windows tab drawing.** [TabBar.cpp line 1106](src/TabBar.cpp#L1106) requests up to 254 wide characters including termination in a 256-element array. [Drawing at line 1209](src/TabBar.cpp#L1209) supplies DT_MODIFYSTRING. [Microsoft documents up to four additional characters](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-drawtextw). The two spare elements do not meet that contract for maximum-length titles. The modified string is unused. Remove the flag and test a long title in a narrow tab. No crash was reproduced.
3. **Windows title truncation.** [GetTitle](src/TabBar.cpp#L200) requests 99 elements in a 100-element array and returns its local copy. Two filenames differing only after the copied prefix can look identical in the [tab menu](src/WindowEvents.cpp#L176), [close prompt](src/WindowDocuments.cpp#L902) and [script results](src/scripting/BasicScriptObject.cpp#L1061). The menu retains distinct indices. Use a full title in the model and shorten only when drawing. Exercise two long names in the same folder and drag them between tabs.
4. **Windows long paths.** [AppUtils.cpp](src/AppUtils.cpp#L80) treats a registry value that does not fit MAX_PATH as a missing installation and selects the portable settings location. [ReviewTools.cpp](src/ReviewTools.cpp#L612) silently returns on a failed Scheme interpreter picker, including an insufficient buffer. [CmdFindReplace.cpp](src/Commands/CmdFindReplace.cpp#L83) loses the USERPROFILE fallback for long paths. Query required lengths and distinguish picker errors from cancellation. Test paths beyond the current limits.
5. **Windows locale and label failures.** [ScintillaWnd.cpp](src/ScintillaWnd.cpp#L1074) converts the locale buffer without checking success. [CmdPrint.cpp](src/Commands/CmdPrint.cpp#L117) uses the measurement setting without checking success. Both arrays start uninitialized. Use explicit defaults on failure. [PropertySet.cpp](src/PropertySet.cpp#L30) ignores truncation on both label copies. Keep full labels or handle truncation explicitly.
6. **Windows scripting.** [SciGetCharAt](src/scripting/BasicScriptObject.cpp#L1517) converts one Scintilla byte into a Unicode string. A multibyte character cannot round-trip this way. Clarify the byte-position contract and provide a complete character read for scripts. Check accented, CJK and supplementary characters, plus end of document.
7. **Language server headers.** [Windows](src/ClangNavigation.cpp#L160) rejects a line when its CRLF does not fit the 256-byte read. [GTK](src/gtk/ClangLookup.cpp#L256) reads an entire line before parsing. The [shared parser](src/ClangProtocol.h#L158) limits message size but lacks a common header budget. Use the same byte and line limits and surface a protocol error consistently.
8. **Process output.** [OutputCapture.h](src/Review/OutputCapture.h#L50) respects the 8 KiB read size but accumulates an unfinished line across polls without a limit. Both platform runners use it. A compiler emitting a very long line can consume substantial memory. Bound retained text, keep draining the pipe and signal truncation.

## Inventory

The numbers in parentheses count declarations. All sizes below are elements unless stated otherwise. The table distinguishes intentional limits and checked reads from the findings above.

| Sites | Review result |
|---|---|
| AppUtils.cpp 80, 172 (2) | Installation path issue above. Manifest uses 8,193 bytes to detect input above the 8,192-byte parser limit. Reads use remaining capacity. |
| AutoBraces.h 33 and AutoComplete.cpp 349, 375, 1186 (5) | Each temporary holds one byte and a terminator. Completion emits individual bytes, so test multibyte snippet edits and undo as a unit. |
| AutoComplete.cpp 922, ExplorerCommandVerb/dllmain.cpp 184, ColorButton.cpp 32, MainWindow.cpp 182, 647, 1060, TabBar.cpp 449, 1221, Theme.cpp 229 (9) | Class-name queries pass array capacities. Short buffers can truncate long class names during comparison. These uses do not store document paths. |
| ClangNavigation.cpp 160 (1) | Header limit differs across platforms as described above. |
| ColorButton.cpp 161 (1) | Three RGB entries. Checks edit count, conversion and byte range. |
| Commands/CmdClipboard.cpp 41 (1) | Two font reads share this storage. See finding 1. |
| Commands/CmdCodeStyle.cpp 64 and CmdSpellcheck.cpp 489, 504 (3) | Single-letter categories include a terminator. Localized display name lookup checks its return value. |
| Commands/CmdFindReplace.cpp 83, ReviewTools.cpp 612, SchemeRuntime.cpp 80 (3) | First two have path limitations. System directory lookup checks the returned count before use. |
| Commands/CmdOpenSelection.cpp 94, Commands/cmdTabList.cpp 158, WindowEvents.cpp 187 (3) | Compact paths are presentation strings. Failed compaction can leave a blank label. The actual path is separate. |
| Commands/CmdPrint.cpp 117 and ScintillaWnd.cpp 1074 (2) | Unchecked locale calls. See finding 5. |
| ControlCharacterDisplay.h 14, 22 (2) | The configured code ranges use at most two UTF-8 bytes plus termination. The hexadecimal label fits four bytes. |
| CustomLexers/LexAHK.cxx 300 and LexSimple.cxx 429–430 (3) | Lexilla limits the copied range and zero-fills it. Classification sees at most 255 or 999 bytes. Very long identifiers can be compared by prefix. |
| DocumentManager.h 135 (1) | Read and follow paths subtract carry from the 128 KiB request. WindowsEncoding.h bounds carry relative to the preceding block. |
| DraftFile.cpp 53, RevPad.cpp 520, Review/ScannerWin.cpp 26, WindowsFile.h 40 (4) | GUID arrays hold 39 or 40 wide characters. ScannerWin should check conversion success before consuming its uninitialized array. |
| FileTree.cpp 1093 (1) | Parent label is initialized with two dots and termination. |
| GitStatus.cpp 71 and gtk/GitCommand.cpp 14 (2) | Counted 8 and 16 KiB reads. Both runners check aggregate output size. |
| KeyboardShortcutHandler.cpp 476 (1) | Counted key-name requests with checked return values and a terminated single-key fallback. |
| PathWatcher.cpp 78 (1) | Aligned notification storage. Checks returned bytes, record offsets, alignment and filename lengths. Falls back to refresh on an incomplete batch. |
| PropertySet.h 64 (1) | Both initializers ignore the result of the 256-element label copy. |
| Review/OutputCapture.h 50 (1) | Counted reads using gcount. See finding 8 for accumulation. |
| Review/ReviewWindow.cpp 162 and TabBtn.cpp 118 (2) | Button labels use bounded reads into 80 and 20 elements. Initialize them and check GetWindowText before drawing. |
| Review/Session.cpp 732 (1) | Date formatting checks the result before using the 16-byte output. |
| SciTextReader.h 57 (1) | A 4,000-byte target plus terminator. Fill clamps to document length. SafeGetCharAt rechecks the requested position. |
| Setup/CustomActions/CustomActions.cpp 53, 95 (2) | One-element empty values are MSI length probes. Actual reads use allocated storage. Check both query and read status before constructing package paths. |
| TabBar.cpp 202, 1106, 1267–1268 (4) | Retrieval and drawing are covered above. Dragging copies titles through two 256-element items and can shorten longer custom titles. |
| Theme.cpp 553, 645 (2) | Owner-drawn combo and list text use bounded 1,024 and 256 element arrays. Long labels can be shortened for rendering. |
| WindowDocuments.cpp 495 (1) | File size display passes its capacity and starts empty. A formatting failure can leave the label blank. |
| WindowsFile.h 86 (1) | Administrator copy uses the actual byte count and a checked write loop. |
| gtk/Completion.cpp 258, gtk/FormattedClipboard.cpp 22, gtk/StyleConfig.cpp 11 (3) | Finite double formatting has room for the integer and fraction. RGB formatters mask each component and reserve termination. |
| gtk/DocumentFile.cpp 140 (1) | Remote reads use the 65,536-byte array size and check cumulative length and stream errors. |
| gtk/Language.cpp 512 (1) | Lexilla returns an empty string if a name cannot fit. A GTK probe read all 143 registered names. The longest was 15 bytes in the 128-byte array. |
| scripting/BasicScriptObject.cpp 1523 (1) | The three-byte array receives only one character byte. See finding 6. |
| tools/fixtures/LinuxEditorRegression.cpp 932 and ReviewFixes.cpp 93 (2) | Scintilla receives the 64-byte capacity. The three-byte extended attribute is compared as counted data. |

Related fixed storage checked separately includes the two eight-word draft headers, the 32-byte Windows digest output, the GTK print style bitmap indexed by an unsigned byte, the script argument arrays, and the two launcher socket descriptors. Fixed lookup tables, color palettes and dialog button lists are not input text buffers.
