# RevPad guide

RevPad is especially suited to editing and reviewing **C, C++, Rust, Go, and Scheme**. All five support syntax highlighting, Git change navigation, checkpoints, and review notes. For Scheme, open a `.scm` file or a `.sld` library and press F9 to jump to a change. RevPad can also recognize an extensionless script from its interpreter line or a form such as `(define-library …)`.

[Install RevPad](#install) · [Build from source](#build)

**Online help.** Press **F1** or choose **Online Help** in the command palette to open the [RevPad user guide](https://blunderitis.github.io/revpad/docs/) in your default browser. The Windows ribbon’s question mark and the Mac Help menu open the same guide.

**Preferences.** Open Preferences from the compact toolbar or press Ctrl+Alt+Comma (Command+Option+Comma on macOS). Type part of a setting name and click its checkbox to change it. Changes are saved immediately.

**Review changes.** Git markers in the workspace and tabs show which files changed. The editor highlights changes against HEAD by default, including unsaved edits. Use F9 and F10 to move between changes within the file without wrapping. Shift+F9 opens the next file in the workspace’s Git Changes list and Shift+F10 opens the previous one. Both wrap around and skip deleted files except for images, which still have a before view. Click a deletion marker to read the removed lines. Press F8 on a C/C++ file to explore incoming and outgoing include chains. Click a workspace path in the diagram to open it. [Watch the demo of Git change review, C++ definition lookup, and file dependencies](../RevPad-review.gif).

**Compare images.** Select a changed PNG, JPEG, GIF, BMP, TIFF or ICO in **Git Changes**. The modal shows the base image on the left and the working file on the right. In **Staged** mode the right panel shows the staged version. The two sides use the same scale. The checkerboard shows transparency. The labels include dimensions and file size.

Press **Esc** or use the window’s close button to return to the editor. Shift+F9 and Shift+F10 continue through the file list. Preview availability depends on the platform’s image loaders. Multi-frame images use a still preview. SVG files open as text.

![Two versions of an application icon in the image comparison dialog](image-comparison.png)

**Review another round of edits.** Open a Git workspace and press **Ctrl+F8** or click the comparison and progress count above the file list. Choose the working tree against HEAD, the index against HEAD, the working tree against HEAD~1, the common ancestor with main, a specific commit or ref, or your last local checkpoint. The file list, navigation, gutter, Changed Functions, Signature Changes, and changed-line findings use that comparison. Previous commit, branch point, and specific ref resolve when you select them. Choose again to refresh the base. In staged mode the gutter maps staged lines into the open document, and analysis still runs on saved files.

For example, after a first review, save your edits and press **Ctrl+Shift+F8**. RevPad replaces the workspace’s previous checkpoint and immediately compares against the new one. Make another edit or let a coding agent commit a patch. **Git Changes** now lists the differences since that checkpoint. After reopening the workspace, choose **Last checkpoint** to continue. RevPad records the base commit and local copies of saved changes, including untracked files that Git doesn’t ignore. It leaves the working files and index alone. The base commit must remain available locally. Changed symlinks, submodules, and individual files over 256 MiB cannot be checkpointed.

| Shortcut | Review action |
| --- | --- |
| Ctrl+F8 | Select a comparison or review tool |
| Ctrl+Shift+F8 | Save and select a checkpoint |
| Ctrl+F9 | Mark the current saved file reviewed and advance to the next unreviewed file. Use it again on a reviewed file to reopen it. |
| Ctrl+Shift+F9 | Hide or show reviewed files |
| Ctrl+F7 | Search changed functions by name or path and jump to a definition |
| Alt+Shift+F8 | Compare function signatures before and after the change |
| Ctrl+Shift+F7 | Revert the change at the caret in the editor. Undo with Ctrl+Z. |
| Ctrl+F10 | Add or edit a local line note. Submit an empty note to remove it. |
| Ctrl+Shift+F10 | Copy the workspace’s notes with relative paths and line numbers as Markdown |
| Shift+F7 | Run project tests and open Test Output |
| Alt+Shift+F7 | Run the Rust or Go test under the caret |

**Check a change against its callers.** Suppose a patch changes the type of a retry limit. Press **Alt+Shift+F8**, filter by the original type or function name, and read the declarations side by side. Open the new declaration, put the caret on its name, and press **Shift+F12** to see how callers pass that value. Inspect a boundary case and leave a line note with **Ctrl+F10**. Save a checkpoint before sending feedback. On the next pass, compare the response against that checkpoint.

Signature Changes reads saved C/C++, Rust, and Go files, including declarations that span multiple lines. It skips binary files and individual versions over 8 MiB. If the combined source text exceeds 64 MiB, open a smaller workspace folder. Staged mode compares HEAD with the index, even when the editor has newer edits. Jumping opens the working file, where line numbers may have moved. Removed functions remain visible for comparison. RevPad pairs matching names within a file and lists ambiguous overloads separately as removals and additions. It uses the editor’s function patterns, so unusual formatting, macros, and complex declarations can be missed. A signature match alone cannot establish compatibility.

The workspace shows a colored word beside each changed file. **New** means Git has yet to track the file. **Added** means the file has been added to Git. **Modified**, **Deleted**, **Renamed**, and **Conflict** describe changes to tracked files. Hover over a file for its path, staging details, and available line counts.

A checkmark means the current version was reviewed. A circular arrow flags a file that has changed since review. **Toggle reviewed by filename** also covers deleted files. Progress is local to the workspace and comparison. Notes belong to the workspace and stay on this computer until you copy and share them. Their line numbers follow edits saved from the open document. External rewrites can move code away from a saved line.

Hover over the Git gutter beside a saved line for its author, date, commit, and subject. Right-click the gutter to add a note or revert a change. Reverting edits the open buffer, leaving the index untouched. Switch to **Working tree** before reverting when the staged and open versions differ. The workspace list and function search use saved files. Save first to include pending editor changes.

**Review code.** Main > Code Review checks saved files. C/C++ review reports duplicate function bodies, magic numbers in conditions, and selected Cppcheck diagnostics. Cargo projects use `cargo clippy --all-targets`; Go modules use `go vet ./...`. Git workspaces initially show findings on changed lines. Enable **Show all findings** to see the rest. Rust and Go use the toolchains on your PATH, including the Clippy component for Cargo review. Cargo runs the project's build scripts as part of analysis.

**Build a project.** Save your edits and press **F7** (Build Project). In a workspace containing multiple languages, open a source file to select its project. Rust uses `cargo build` and Go uses `go build ./...`. C/C++ supports CMake and Makefiles, and Windows also supports Visual Studio solutions with MSBuild on PATH. CMake reuses a configured `build/` directory or its single configured child, or configures `build/` on first use. For a standalone source file, RevPad can invoke the compiler directly. Double-click a diagnostic in **Build Output**, or select it and press Enter, to jump to the reported line.

**Run project tests.** Press **Shift+F7** in a CMake, Make, Cargo, or Go project. RevPad builds CMake targets before running CTest with failure output, or runs `make test`, `cargo test`, or `go test ./...` as appropriate. Use **Stop tests** to cancel. Double-click a reported file and line to jump to the failure. Run build and test commands only in projects you trust.

**Run one test.** Save the file, put the caret in a Rust `#[test]` function or a Go `Test…` function in a `_test.go` file, and press **Alt+Shift+F7**. In Rust, RevPad asks Cargo for the module-qualified test name and runs it with `--exact`. If several tests share that name, it stops so you can choose how to proceed. In Go, it runs the named test and its subtests in the current package with caching disabled. A skipped or excluded test does not count as a pass. Use **Shift+F7** for the full suite.

**Follow definitions and references.** **F12** opens a definition, **Alt+F12** previews it, and **Shift+F12** lists references. With a saved source file open, RevPad selects the language server and includes edits from open files. Install the optional server on the PATH visible to RevPad. Signature comparison and running tests work without it.

| Language | Server | Project setup |
| --- | --- | --- |
| C/C++ | [clangd](https://clangd.llvm.org/) | Provide `compile_commands.json` and SDK headers. Ctrl+hover also previews a definition. |
| Rust | [rust-analyzer](https://rust-analyzer.github.io/book/installation.html) | Open a Cargo project. Lookups wait up to 30 seconds while rust-analyzer loads the project. If it needs longer, RevPad says so and loading continues, so you can try again. RevPad disables build scripts and procedural macros during navigation, so generated code may be missing. |
| Go | [gopls](https://go.dev/gopls/) | Open a module with `go.mod` or a workspace with `go.work`. |

**Reopen saved tabs.** By default, RevPad reopens files from your previous session and selects the tab you were using. Files that no longer exist are skipped. To disable this, open **Preferences**, search for **Reopen Saved Tabs on Startup**, and clear the checkbox. You can still use **Other > Load Last Session**. Workspace restoration and draft recovery are independent of this setting.

**Recover unsaved edits.** RevPad snapshots edited tabs every five seconds, including untitled tabs and files you have opened. On restart, you can continue editing where you left off. If the original file changed on disk or disappeared, your edits open in a separate recovered tab. Saving or explicitly discarding a draft clears its recovery copy. Installed copies normally keep drafts in `%APPDATA%\RevPad\drafts`. Portable copies keep them beside the executable in `drafts`.

**Switch workspaces.** Open or drop a folder to add it to the workspace pane. Select a folder header to move it below the other headers and show its files. Select the active header again to fold or expand it. Switching preserves open editor tabs. Git Changes and changed-file navigation use the active folder. RevPad restores existing workspace folders on startup and silently removes missing ones.

**Close a workspace.** Select the **×** at the right end of its header. Your tabs, unsaved edits, and recent folders stay intact. Closing the active folder opens the most recently used remaining workspace. Closing the last one hides the pane. Closed workspaces stay closed when you restart RevPad.

**Edit and browse.** Open a workspace file with one click, drop a folder to browse it, or reopen recent folders and files from the ribbon. RevPad starts in dark mode, highlights over 100 languages and file types, and supports large files and multiple encodings.

**Choose syntax highlighting.** When RevPad doesn’t recognize a filename or extension, it checks the first 8 KiB for an interpreter line such as `#!/usr/bin/env python3` or distinctive C/C++, Rust, Go, Python, and Scheme code. In dark mode, Scheme libraries (`.sld`) and scripts (`.scm`) use colors inspired by VS Code’s Dark+ theme for Clojure.

On Linux and macOS, use **Syntax Language** to correct a guess or select **Automatic** to restore detection. On Windows, choose a language from **Lexer**.

**Show notes on matching lines (Windows).** A custom style file can show a note at the end of every line that matches a regular expression. Add the rules to `userconfig` or a `.bplex` file in RevPad’s data folder, then restart RevPad. The folder is normally `%APPDATA%\RevPad` for installed copies, or the folder containing `RevPad.exe` for portable ones. This example marks Python lines that contain either emoji:

```ini
[SCLEX_PYTHON]
Lexer=2
LexerName=python
ann001regex=.*(?:🔥|🐛).*
ann001text=Check this line
```

Number each rule with three digits, from `000` to `999`. The expression must match the whole line and ignores case for ASCII letters only.

Emoji and other non-ASCII characters work in the note and as literal text in the expression. However, matching works on UTF-8 bytes, so the expression sees each of these characters as several:

- Use `(?:🔥|🐛)` instead of `[🔥🐛]`. Brackets can miss these characters or match the wrong ones.
- Put the character in a group before `+`, `*`, `?` or a count, as in `(?:🔥)+`.
- `.` matches only part of the character, although `.*` can match all of it. `\w` doesn’t match accented letters.
- Some emoji include invisible characters, so two that look the same may not match. Copy the emoji from the file you want to match.

## Scheme

Open a `.scm` script or a `.sld` library. For a new tab, select **Scheme** in Syntax Language or Lexer. Use Command in place of Ctrl and Option in place of Alt on macOS.

### Evaluate a change

Paste the following into a Scheme tab and press **Ctrl+Shift+Enter**.

```scheme
(import (scheme base) (scheme write))

(define (squared n)
  (* n n))

(define (sum-of-squares numbers)
  (apply + (map squared numbers)))

(define sample '(3 4 5))
(display (map squared sample))
(newline)

(sum-of-squares sample)
```

The console shows `(9 16 25)` and `50`. Enter `(sum-of-squares '(5 12))` in the console to get `169`. Edit the procedure and press **Alt+Shift+F7** inside its body to replace the definition. Then repeat the call. The console accepts a form across multiple lines when a list is still open.

![RevPad on Linux evaluating a Scheme document and then calling sum-of-squares with another list](scheme-console.png)

### Choose the interpreter

The first evaluation offers **Install**, **Use Existing** or **Cancel**. On Windows choose Yes to install or No to select an executable. Editing, navigation and Git review work offline without the tools.

- **Install Plague Scheme** downloads the [editor-v1 package](https://github.com/blunderitis/plague-scheme/releases/tag/editor-v1) for Windows x86, x64 or ARM64, Linux x64, or Apple Silicon. RevPad uses curl and tar, checks the archive against the SHA-256 digest built into the editor and installs both executables in its data directory under `scheme/editor-v1`. The Mac tools are ad hoc signed and have no Apple notarization.
- **Choose Scheme Interpreter** selects an existing `pscm-eval` with `--editor` support. Keep the matching `pscm` beside it for F7. RevPad checks your selection, its managed tools and then PATH. Both commands are in the command palette under **Ctrl+Shift+P**.
- A session keeps definitions for each workspace until you reset it, replace the interpreter or quit. Without an open folder, the script’s directory identifies the session. **Clear** erases the visible history. **Reset** forgets definitions. **Stop** interrupts execution and ends the interrupted evaluator session.
- Run only code you trust. Scheme runs in a separate process with your account’s file permissions. Evaluation has a five-million-step budget, a 30-second timeout and a 1 MiB submission limit including source offsets. Standalone source files, libraries and includes use Plague Scheme’s 64 KiB file limit. Enter expressions in the console. Scheme `read` on standard input sees end of file.

### Editor and review shortcuts

| Shortcut | Action in a Scheme tab |
| --- | --- |
| Ctrl+Shift+F6 | Show or hide the console |
| Ctrl+Enter | Evaluate the selection or enclosing expression in the workspace session |
| Ctrl+Shift+Enter | Evaluate the entire buffer, including unsaved edits |
| Alt+Enter | Show the result at the caret |
| Alt+Shift+F7 | Evaluate the top-level form at the caret |
| Ctrl+F6 | Run the buffer as a program in a fresh process. Use `display` or `write` for output |
| F7 | Compile the saved file to C and open the generated file |
| Shift+F7 | Run saved `tests/*.scm` scripts in name order, or `test.scm` if there are none. Stop on the first failure |
| Ctrl+Alt+Up | Expand selection by one enclosing form |
| Ctrl+Alt+[ and Ctrl+Alt+] | Move to the previous or next list |
| F12 or F2 | Go to a definition or follow an imported library to its declaration |
| Alt+F12 | Preview a signature or built-in help |
| Shift+F12 | List references in the workspace |
| Ctrl+Shift+F12 | Find potential callers of the name at the caret |
| Ctrl+Alt+G | Check the current buffer for structural errors without running it |
| Ctrl+F7 | List changed definitions, macros, libraries and exports |
| Alt+Shift+F8 | Compare signatures and exports and jump to potential callers |

Type a space after a procedure name to see its signature. Completion uses the current buffer and a background index of the workspace. Nested lists use alternating delimiter colors. RevPad skips quoted data and comments in name searches. The lookup is structural, so local bindings, macros and imports can make a same-name match refer to a different procedure.

Press **F9** to jump to a change, **Alt+Shift+F7** to evaluate the surrounding definition and **Alt+Enter** on a call to check the result. For source errors, use the console’s line button to jump to the diagnostic. F7 generates C source only. Building a native executable from that source requires the Plague Scheme runtime and a C toolchain.

### Find code affected by a signature change

Open a Git workspace and press **Alt+Shift+F8**. In the example below, `scale` gained a required `factor` argument in `numbers.sld`. Choose **Caller of scale** to open the existing call in `plot.scm`. Check whether it still supplies the right number of arguments. The caller can be in an unchanged file. RevPad searches the saved workspace for these calls.

![Signature Changes comparing scale before and after the edit, with a caller in plot.scm](scheme-review.png)

## Install

[Download RevPad from GitHub](https://github.com/blunderitis/RevPad/releases/latest) or choose a package [listed on FossHub](https://www.fosshub.com/RevPad.html). Before opening it, [verify the SHA-256 checksum](https://blunderitis.github.io/revpad/docs/install/#verify) for the exact filename. Git review requires Git on your PATH. Run `git --version` to check.

### Windows

On x64, run `RevPad-2.4-x64-Setup.exe` and select **Install C/C++ navigation** if you want clangd. To run without installing, extract `RevPad-2.4-x64-portable.zip` into a writable directory and start `RevPad.exe`. Portable copies can use clangd on PATH or in `clangd/bin/` beside `RevPad.exe`. Standalone editor MSIs and portable ZIPs are available for x64, x86 and ARM64.

### Linux x64

Extract `RevPad-2.4-linux-x64.tar.gz` and run `RevPad/bin/revpad`. Keep the extracted directory together so Code Review can find its bundled Cppcheck engine. The package requires GTK 3, json-c, Hunspell 1.7 and TinyXML-2 (`libtinyxml2.so.10`) runtimes compatible with Ubuntu 24.04. Install a Hunspell dictionary for each spelling language you use.

### macOS preview

On an Apple Silicon Mac running macOS 26, extract `RevPad-2.4-macos-arm64.zip` and move `RevPad.app` to Applications. The preview is ad hoc signed and has no Apple notarization. macOS may block it.

## Using RevPad on Linux and macOS

On macOS, RevPad shares the Linux GTK 3 editor and runs through GTK’s Quartz backend. The Apple Silicon build produces a Finder-launchable `RevPad.app` with a system menu bar and Open With support. Use ⌘ for standard shortcuts such as Open, Save, and Find. Replace uses ⌘⇧H. RevPad’s two-key editor shortcuts still use Control.

Known tool and workflow differences are tracked in [Linux and Windows differences](../LINUX-DIFFERENCES.md).

Every command on the GTK ribbon has a keyboard shortcut that also works with the ribbon hidden. Hover over a command or open the command palette with Ctrl+Shift+P (Command+Shift+P on macOS) to see its default binding. Ctrl+F1 (Command+F1 on macOS) shows or hides the ribbon.

Open Recent lists folders first, then files, with pinned entries at the top of each group. At startup RevPad reopens the last workspace folder if it still exists. A folder supplied at launch takes precedence. Press Ctrl+R for **Open Recent** or Ctrl+Shift+O for **Open Folder** (use Command on macOS), or pass a folder on the command line. To open a file at a specific line, run `revpad --line 42 file.cpp` or `revpad /line:42 "/path:file.cpp"`. Pass `--multiple` or `/multiple` to open a separate RevPad instance. Use `--newifmissing` or `/newifmissing` to open a missing path as an unsaved document. For tools that launch an external editor, `revpad --wait FILE` (or `/wait`) returns after the requested tabs close. Alt+Shift+N toggles line numbers. Ctrl+Shift+D toggles the workspace pane (Command+Shift+D on macOS). Opening a folder selects **Git Changes** if that folder has staged or unstaged tracked changes, and **All Files** otherwise. Its **Git Changes** view groups staged, unstaged, and untracked files by their full workspace-relative folder. On Linux and macOS, choose **All Files** at the top to browse the complete tree. On Windows, **Other > File Tree > Git Changes Only** switches between the full tree and a list of changed files with workspace-relative paths. Ctrl+F searches the current document, Ctrl+H replaces text, and Ctrl+Shift+F searches saved workspace files with ripgrep. Enable **Regex** in the document search bar to match patterns and use capture groups such as `\1` in replacements.

The editor reads RevPad's syntax definitions, follows EditorConfig indentation settings, and preserves UTF-8, UTF-16, and UTF-32 byte-order marks. The gutter shows edits against Git HEAD, including unsaved changes. F9 and F10 navigate changes. F12 goes to a C/C++, Rust, or Go definition, Alt+F12 previews a definition, and Shift+F12 lists references. Alt+Left and Alt+Right revisit navigation locations. **Main > Functions** lists signatures from the current buffer using RevPad’s language definitions, including unsaved edits. F4 switches between a source file and its header. F8 shows the current file’s include relationships. **Main > Code Review** checks saved C/C++, Rust, and Go code.

**Other > Document Format** changes the current document’s encoding and line endings. Saving honors EditorConfig trailing whitespace and final newline settings. Ctrl+P prints the current document or exports a PDF through the GTK print dialog.

**Other > Misc > Use System Theme** follows the desktop light or dark preference. The default is dark. **Other > Editor Font** sets the typeface and size for all tabs. The setting is remembered across restarts.

Ctrl+Shift+T reopens a closed tab. **Other > Load Last Session** restores the files, active tab, selections, and workspace from your last clean exit. **Reopen Saved Tabs on Startup** is on by default.

Modified documents are snapshotted every five seconds under `$XDG_DATA_HOME/revpad/drafts` (normally `~/.local/share/revpad/drafts`). Choose **Keep Draft** on close to resume next time. Recovery opens a separate copy if the original changed on disk.

## Build

### Windows build

Open `RevPad.sln` in Visual Studio 2022 and build Release x64. The editor is written to `bin/Release64/bin/RevPad.exe`. To index RevPad itself, run `tools/ClangDatabase.ps1` after building. To build the Windows distribution packages, run `create-release.bat --package-only` from a checkout with submodules and the x64, x86, and ARM64 C++ tools installed.

### Linux preview

The Linux x64 CI artifact calls the packaged archive `RevPad-Linux.tar.gz`.

Install Clang, CMake, Ninja, Python 3, pkg-config, GLib’s `glib-compile-resources` tool, and the development packages for GTK 3, json-c, Hunspell 1.7, and TinyXML-2. The first Linux build downloads and builds the pinned Cppcheck engine. Incremental builds reuse it. Git, ripgrep, and the optional language servers above are used by their respective features at runtime. Build from the repository root:

```sh
git submodule update --init ext/lexilla ext/compact_enc_det ext/tinyexpr
CC=clang CXX=clang++ cmake -S . -B build/linux -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/linux
./build/linux/revpad path/to/file
```

To run the Linux regression suite, install Git and ripgrep, then build with tests enabled. The suite also exercises source/header navigation with clangd and cross-file Rust and Go lookups when the corresponding toolchains and language servers are available. On a headless machine, run CTest under Xvfb.

```sh
cmake -S . -B build/linux -DREVPAD_BUILD_TESTS=ON
cmake --build build/linux
xvfb-run -a ctest --test-dir build/linux --output-on-failure
```

To run the suite with Clang's AddressSanitizer and UndefinedBehaviorSanitizer, install `llvm` for readable stack traces and use a separate build. A sanitizer report fails the test. Known problems in bundled libraries are listed in `tools/SanitizerIgnore.txt`.

```sh
CC=clang CXX=clang++ cmake -S . -B build/sanitizers -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DREVPAD_BUILD_TESTS=ON -DREVPAD_SANITIZERS=ON
cmake --build build/sanitizers
xvfb-run -a ctest --test-dir build/sanitizers --output-on-failure
```

Optional libFuzzer targets feed random input to RevPad's own lexers and the EditorConfig parser. They are off by default and do not run in CI. Each stops at the first problem and saves the input that caused it in the current folder. Pass that file to the target as its only argument to reproduce the problem. Leak checks are off for EditorConfig, because the library leaks a little memory on every syntax error. The `corpus` folders keep useful inputs for the next run.

```sh
CC=clang CXX=clang++ cmake -S . -B build/fuzz -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DREVPAD_SANITIZERS=ON -DREVPAD_BUILD_FUZZERS=ON
cmake --build build/fuzz --target revpad_fuzzers
cd build/fuzz
mkdir -p corpus/lexers corpus/editorconfig
./revpad_fuzz_lexers corpus/lexers ../../tools/fuzz/seeds/lexers -max_total_time=600 -timeout=10
./revpad_fuzz_editorconfig corpus/editorconfig ../../tools/fuzz/seeds/editorconfig -max_total_time=600 -timeout=10
```

To build the relocatable archive with the same Cppcheck revision as Windows, run `tools/BuildLinuxBundle.sh build/linux` after the CMake build.

To install the executable, desktop entry, and application icons for your account, run `cmake --install build/linux --prefix "$HOME/.local"`.

### macOS build

Install the Xcode Command Line Tools and Homebrew, then build and package the app:

```sh
brew install cmake pkgconf gtk+3 hunspell json-c tinyxml2 librsvg shared-mime-info
git submodule update --init ext/lexilla ext/compact_enc_det ext/tinyexpr
cmake -S . -B build/macos -DCMAKE_BUILD_TYPE=Release -DREVPAD_BUILD_TESTS=ON
cmake --build build/macos
cmake --install build/macos --prefix "$PWD/build/macos/package"
open build/macos/package/RevPad.app
```

The packaged app includes the GTK runtime and is ad hoc signed for local testing. The preview targets Apple Silicon on macOS 26. The app bundles Cppcheck 2.22.0 for C/C++ Code Review. Folder search uses ripgrep. Hunspell reads `.aff` and `.dic` pairs from `~/Library/Spelling`, `/Library/Spelling`, or `DICPATH`.

To open a file in the running app, use Finder’s **Open With** or `open -a /path/to/RevPad.app /path/to/file`. To pass a line number or wait for a newly launched editor’s tabs to close, invoke `RevPad.app/Contents/MacOS/RevPad` with `--line NUMBER` or `--wait`. Command-line invocations use a separate process when no GLib session bus is available.

Run the shared GTK regression tests from a logged-in macOS desktop with Git and ripgrep installed:

```sh
XDG_DATA_DIRS="$(brew --prefix)/share:/usr/local/share:/usr/share" \
  ctest --test-dir build/macos --output-on-failure
```

## Project

RevPad is independently maintained by blunderitis and developed using OpenAI Codex. It is a fork of BowPad 2.9.6 by Stefan Küng and contributors and retains BowPad's GPLv3 license. [BowPad](https://github.com/stefankueng/BowPad/tree/2.9.6) · [Release history](../CHANGELOG.md) · [License](../LICENSE)

Code Review uses Cppcheck 2.22.0 by the Cppcheck team for C/C++ analysis. RevPad uses its token and symbol data to find possible duplicate functions and flag magic numbers in conditions. [Cppcheck source](https://github.com/cppcheck-opensource/cppcheck/tree/a436ca35ed1887bee789765122b65ed2d7a7e045)
