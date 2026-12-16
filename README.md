# RevPad

RevPad is a lightweight editor for reviewing C, C++, Rust, and Go changes in a local Git checkout. When a coding agent hands you a patch, open the folder and start with the first change. If you usually assemble your review tools from VS Code extensions, RevPad puts the diff, code navigation, and static analysis in one editor.

> [!NOTE]
> We proudly built RevPad with the help of **OpenAI Codex**.

**[Download RevPad for Windows, Linux, or Apple Silicon Macs](https://github.com/mandala-dev/RevPad/releases/latest)**

- **Read the patch in context.** Step between changed lines, click a deletion marker to see what was removed, and edit the surrounding code. The diff updates as you type.
- **Review another round of edits.** Save a local checkpoint, compare again after the next commit, mark files reviewed, and copy your line notes as Markdown. Open **Review Tools** with Ctrl+F8.
- **Check a change against its callers.** Compare function signatures side by side with Alt+Shift+F8. Use Shift+F12 to find references in C/C++, Rust, or Go with clangd, rust-analyzer, or gopls.
- **Check the code you touched.** Code Review checks C/C++ with Cppcheck, Rust with Cargo Clippy, and Go with `go vet`. Start with findings on changed lines, or show the whole workspace.
- **Build and fix.** Press F7 to build the active project or Shift+F7 to run its tests. In Rust and Go, Alt+Shift+F7 runs the test under the caret. Double-click a diagnostic to open the source line.

The review tools, Rust and Go navigation, and test shortcuts described here are in the development build. See the [changelog](CHANGELOG.md) for what’s in the latest release.

![RevPad stepping through a Git diff, previewing a C++ definition, and exploring header dependencies](RevPad-review.gif)

[Setup, shortcuts, and build instructions](docs/guide.md) · [Release history](CHANGELOG.md) · [License](LICENSE)

RevPad builds on [BowPad](https://github.com/stefankueng/BowPad/tree/2.9.6) by Stefan Küng and contributors.
