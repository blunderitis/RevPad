# RevPad

RevPad is a lightweight editor for reviewing Git changes in **C, C++, Rust, Go and Scheme**. Open a local checkout, step through a patch and fix what you find. Save a checkpoint to see what changed since your last review, even across commits.

RevPad is free and open source under the [GPL v3](LICENSE). You can edit and review code offline without an account.

**[Download RevPad for Windows, Linux or Apple Silicon Macs](https://github.com/blunderitis/RevPad/releases/latest)**

[Windows x64 portable ZIP](https://github.com/blunderitis/RevPad/releases/download/v2.4/RevPad-2.4-x64-portable.zip) · [Installation and checksums](https://blunderitis.github.io/revpad/docs/install/#verify) · [Listed on FossHub](https://www.fosshub.com/RevPad.html)

![RevPad stepping through a Git diff, previewing a C++ definition, and exploring header dependencies](RevPad-review.gif)

> [!NOTE]
> We proudly built RevPad with the help of **OpenAI Codex**.

## Review a patch

When a teammate or a coding agent hands you a patch, start with the first change. If you usually assemble your review tools from VS Code extensions, RevPad puts the diff, code navigation and static analysis in one editor.

- **Read the patch in context.** Step between changed lines, click a deletion marker to see what was removed, and edit the surrounding code. The diff updates as you type.
- **Compare images.** Open a changed image in Git Changes to see both versions at the same scale, including transparency, dimensions and file sizes. [View an example](docs/image-comparison.png).
- **Work with Scheme.** Press Ctrl+Enter to evaluate a selection or the expression at the caret in the workspace console. RevPad can install [Plague Scheme](https://github.com/blunderitis/plague-scheme) on demand. [See the console, shortcuts and review workflow](docs/guide.md#scheme).
- **Review another round of edits.** Save a local checkpoint, compare again after the next commit, mark files reviewed, and copy your line notes as Markdown. Open **Review Tools** with Ctrl+F8.
- **Check a change against its callers.** Compare function signatures side by side with Alt+Shift+F8. Use Shift+F12 to find references in C/C++, Rust, or Go with clangd, rust-analyzer, or gopls.
- **Check the code you touched.** Code Review checks C/C++ with Cppcheck, Rust with Cargo Clippy, and Go with `go vet`. Start with findings on changed lines, or show the whole workspace.
- **Build and fix.** Press F7 to build the active project or Shift+F7 to run its tests. In Rust and Go, Alt+Shift+F7 runs the test under the caret. Double-click a diagnostic to open the source line.

RevPad reopens your saved tabs on startup by default. To turn this off, clear **Reopen Saved Tabs on Startup** in Preferences. Unsaved draft recovery is separate.

See the [review guide](https://blunderitis.github.io/revpad/docs/) for a walkthrough and the [v2.4 changelog](CHANGELOG.md#v24) for the full list of changes.

[Setup, shortcuts, and build instructions](docs/guide.md) · [Release history](CHANGELOG.md) · [License](LICENSE)

RevPad builds on [BowPad](https://github.com/stefankueng/BowPad/tree/2.9.6) by Stefan Küng and contributors.
