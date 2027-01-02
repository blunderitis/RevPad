#include "stdafx.h"
#include "MainWindow.h"
#include "RevPad.h"
#include "RevPadUI.h"
#include "LexStyles.h"
#include "UnicodeUtils.h"
#include "Theme.h"
#include "Review/Editor.h"
#include "SchemeEditor.h"
#include "DPIAware.h"
#include "AppUtils.h"
#include "OnOutOfScope.h"
#include "Review/Functions.h"
#include "Review/Work.h"
#include "Review/Scanner.h"
#include <shlwapi.h>

namespace
{
INT_PTR CALLBACK reviewProgress(HWND dlg, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_INITDIALOG)
    {
        SetWindowLongPtrW(dlg, DWLP_USER, lParam);
        const auto* work = reinterpret_cast<Review::Work*>(lParam);
        CTheme::Instance().SetThemeForDialog(dlg, CTheme::Instance().IsDarkTheme());
        SetWindowTextW(dlg, L"Review Tools");
        SetDlgItemTextW(dlg, IDC_FILTER, work->operation == Review::Work::Job::Checkpoint ?
                        L"Saving review checkpoint..." : L"Reading changes...");
        SendDlgItemMessageW(dlg, IDC_FILTER, EM_SETREADONLY, TRUE, 0);
        ShowWindow(GetDlgItem(dlg, IDOK), SW_HIDE);
        SetTimer(dlg, 1, 75, nullptr);
        return TRUE;
    }
    auto* work = reinterpret_cast<Review::Work*>(GetWindowLongPtrW(dlg, DWLP_USER));
    if (!work) return FALSE;
    if (message == WM_TIMER && work->ready())
        EndDialog(dlg, IDOK);
    else if (message == WM_COMMAND && LOWORD(wParam) == IDCANCEL)
        work->stop = true;
    else return FALSE;
    return TRUE;
}

bool completeReviewWork(HWND parent, Review::Work& work)
{
    if (!work.quick() && DialogBoxParamW(g_hInst, MAKEINTRESOURCEW(IDD_REVIEW_TEXT), parent,
                                         reviewProgress, reinterpret_cast<LPARAM>(&work)) != IDOK)
        work.stop = true;
    return work.finish();
}

struct ReviewDialog
{
    const wchar_t* title;
    std::vector<std::wstring> choices;
    std::wstring text;
    int selected = 0;
    std::vector<std::pair<std::wstring, std::wstring>> comparisons;

    void preview(HWND dlg) const
    {
        if (comparisons.empty()) return;
        auto list = GetDlgItem(dlg, IDC_SETTINGSLIST);
        const auto row = SendMessageW(list, LB_GETCURSEL, 0, 0);
        const auto index = row == LB_ERR ? LB_ERR : SendMessageW(list, LB_GETITEMDATA, row, 0);
        const auto* change = static_cast<size_t>(index) < comparisons.size() ? &comparisons[index] : nullptr;
        SetDlgItemTextW(dlg, IDC_SIGNATURE_BEFORE, !change ? L"" : change->first.empty() ? L"New function" : change->first.c_str());
        SetDlgItemTextW(dlg, IDC_SIGNATURE_AFTER, !change ? L"" : change->second.empty() ? L"Removed" : change->second.c_str());
        EnableWindow(GetDlgItem(dlg, IDOK), change && !change->second.empty());
    }

    static INT_PTR CALLBACK procedure(HWND dlg, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == WM_INITDIALOG)
        {
            SetWindowLongPtrW(dlg, DWLP_USER, lParam);
            auto& dialog = *reinterpret_cast<ReviewDialog*>(lParam);
            CTheme::Instance().SetThemeForDialog(dlg, CTheme::Instance().IsDarkTheme());
            SetWindowTextW(dlg, dialog.title);
            if (dialog.choices.empty())
                SetDlgItemTextW(dlg, IDC_FILTER, dialog.text.c_str());
            else
            {
                SendDlgItemMessageW(dlg, IDC_FILTER, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Filter\u2026"));
                dialog.filter(dlg);
                SendDlgItemMessageW(dlg, IDC_SETTINGSLIST, LB_SETCURSEL, dialog.selected, 0);
            }
            return TRUE;
        }
        auto* dialog = reinterpret_cast<ReviewDialog*>(GetWindowLongPtrW(dlg, DWLP_USER));
        if (!dialog || message != WM_COMMAND) return FALSE;
        const auto id = LOWORD(wParam);
        if (id == IDCANCEL) EndDialog(dlg, IDCANCEL);
        else if (id == IDC_FILTER && HIWORD(wParam) == EN_CHANGE)
        {
            auto edit = GetDlgItem(dlg, IDC_FILTER);
            auto size = GetWindowTextLengthW(edit);
            dialog->text.resize(static_cast<size_t>(size) + 1);
            GetWindowTextW(edit, dialog->text.data(), size + 1);
            dialog->text.resize(size);
            if (!dialog->choices.empty()) dialog->filter(dlg);
        }
        else if (id == IDC_SETTINGSLIST && HIWORD(wParam) == LBN_SELCHANGE)
            dialog->preview(dlg);
        else if (id == IDOK || (id == IDC_SETTINGSLIST && HIWORD(wParam) == LBN_DBLCLK))
        {
            if (!IsWindowEnabled(GetDlgItem(dlg, IDOK))) return TRUE;
            if (!dialog->choices.empty())
            {
                auto list = GetDlgItem(dlg, IDC_SETTINGSLIST);
                auto row = SendMessageW(list, LB_GETCURSEL, 0, 0);
                if (row == LB_ERR) return TRUE;
                dialog->selected = static_cast<int>(SendMessageW(list, LB_GETITEMDATA, row, 0));
                if (dialog->selected < 0 || static_cast<size_t>(dialog->selected) >= dialog->choices.size()) return TRUE;
            }
            EndDialog(dlg, IDOK);
        }
        else return FALSE;
        return TRUE;
    }

    void filter(HWND dlg) const
    {
        auto list = GetDlgItem(dlg, IDC_SETTINGSLIST);
        SendMessageW(list, LB_RESETCONTENT, 0, 0);
        for (size_t i = 0; i < choices.size(); ++i)
        {
            if (!text.empty() && !StrStrIW(choices[i].c_str(), text.c_str()) &&
                (comparisons.empty() || (!StrStrIW(comparisons[i].first.c_str(), text.c_str()) &&
                                         !StrStrIW(comparisons[i].second.c_str(), text.c_str())))) continue;
            auto row = SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(choices[i].c_str()));
            if (row >= 0) SendMessageW(list, LB_SETITEMDATA, row, static_cast<LPARAM>(i));
        }
        SendMessageW(list, LB_SETCURSEL, 0, 0);
        preview(dlg);
    }

    bool show(HWND parent)
    {
        auto resource = !comparisons.empty() ? IDD_SIGNATURE_CHANGES : choices.empty() ? IDD_REVIEW_TEXT : IDD_REVIEW_TOOLS;
        return DialogBoxParamW(g_hInst, MAKEINTRESOURCEW(resource), parent, procedure, reinterpret_cast<LPARAM>(this)) == IDOK;
    }
};
}

void CMainWindow::EndBlame()
{
    if (m_hoverStop) *m_hoverStop = true;
    if (m_showingBlame) m_editor.Scintilla().CallTipCancel();
    m_showingBlame = false;
}

void CMainWindow::StartBlame(int line)
{
    EndBlame();
    auto id = m_tabBar.GetCurrentTabId();
    if (m_hoverJob.valid() || !m_docManager.HasDocumentID(id) || m_editor.Scintilla().CallTipActive()) return;
    auto path = m_docManager.GetDocumentFromID(id).m_path;
    if (path.empty() || line < 0) return;
    if (m_editor.Scintilla().Modify())
    {
        m_editor.Scintilla().CallTipShow(m_editor.Scintilla().PositionFromLine(line), "Save to refresh line history");
        m_showingBlame = true;
        return;
    }
    m_hoverLine = line;
    m_hoverStop = std::make_shared<std::atomic_bool>(false);
    m_hoverJob = std::async(std::launch::async, [path, line, stop = m_hoverStop]() -> std::string {
        try { return Review::blame(path, line + 1, *stop); }
        catch (const std::exception&) { return {}; }
    });
}

void CMainWindow::ReviewCaption()
{
    int total = 0, reviewed = 0;
    for (const auto& [path, mark] : m_gitMarks)
    {
        if (mark.folder || !m_review.contains(path)) continue;
        ++total;
        if (mark.review.reviewed) ++reviewed;
    }
    auto label = Wide(m_review.label()) + L"   " + std::to_wstring(reviewed) + L"/" + std::to_wstring(total) +
                 (m_review.hideReviewed ? L"  (filtered)" : L"") + L"  \u25be";
    SetWindowTextW(m_reviewButton, label.c_str());
}

void CMainWindow::ReviewCommand(UINT id)
{
    try
    {
        auto& sci = m_editor.Scintilla();
        auto doc = m_tabBar.GetCurrentTabId();
        std::filesystem::path path;
        if (m_docManager.HasDocumentID(doc)) path = m_docManager.GetDocumentFromID(doc).m_path;
        int line = static_cast<int>(sci.LineFromPosition(sci.CurrentPos()));
        if (id == cmdRevertChange)
        {
            if (m_drawnVersion != m_overlayVersion || !Review::revert(sci, m_overlay, line))
                throw std::runtime_error("Choose a current, editable change. For mixed staged and unstaged edits, switch to Working tree.");
            return;
        }
        if (m_review.root.empty()) throw std::runtime_error("Open a Git workspace first.");
        if (id == cmdReviewTools)
        {
            ReviewDialog dialog{L"Review Tools", {
                L"Working tree against HEAD", L"Staged changes against HEAD", L"Previous commit (HEAD~1)",
                L"Branch point with main", L"Specific commit, tag or branch...", L"Last checkpoint",
                L"Save checkpoint from saved files", L"Mark reviewed and advance",
                m_review.hideReviewed ? L"Show reviewed files" : L"Hide reviewed files",
                L"Changed functions", L"Edit review note", L"Copy review as Markdown", L"Run tests", L"Run test at caret", L"Signature changes",
                L"Toggle reviewed by filename (including deleted files)"}};
            dialog.selected = static_cast<int>(m_review.mode);
            if (!dialog.show(*this)) return;
            if (dialog.selected == static_cast<int>(dialog.choices.size()) - 1)
            {
                Review::Work work(m_review, Review::Work::Job::Files);
                if (!completeReviewWork(*this, work) || work.session.root != m_review.root) return;
                const auto& files = work.files;
                ReviewDialog paths{L"Toggle reviewed by filename"};
                for (const auto& [name, change] : files)
                    paths.choices.push_back(name.wstring() + L"   " + Wide(change.label(change.kind)));
                if (paths.choices.empty()) throw std::runtime_error("No changed files.");
                if (!paths.show(*this)) return;
                auto& [name, change] = *std::next(files.begin(), paths.selected);
                m_review.mark(name, change, !change.reviewed);
                ++m_reviewVersion;
                m_gitRefreshNeeded = true;
                RefreshGitStatus();
                return;
            }
            if (dialog.selected >= Review::comparisonCount)
            {
                constexpr UINT actions[] = {cmdSaveCheckpoint, cmdMarkReviewed, cmdHideReviewed, cmdChangedFunctions,
                                            cmdReviewNote, cmdCopyReview, cmdRunTests, cmdRunTestAtCaret, cmdSignatureChanges};
                DoCommand(actions[dialog.selected - Review::comparisonCount], 0);
                return;
            }
            auto mode = static_cast<Review::Mode>(dialog.selected);
            ReviewDialog input{L"Compare with commit, tag or branch"};
            if (mode == Review::Mode::Commit && !input.show(*this)) return;
            m_review.select(mode, CUnicodeUtils::StdGetUTF8(input.text));
        }
        else if (id == cmdSaveCheckpoint)
        {
            Review::Work work(m_review, Review::Work::Job::Checkpoint);
            if (!completeReviewWork(*this, work) || work.session.root != m_review.root) return;
            m_review = std::move(work.session);
        }
        else if (id == cmdHideReviewed)
            m_review.hideReviewed = !m_review.hideReviewed;
        else if (id == cmdMarkReviewed)
        {
            auto found = m_gitMarks.find(path.wstring());
            if (!m_review.contains(path) || found == m_gitMarks.end() || found->second.folder)
                throw std::runtime_error("Open a changed file in this workspace first.");
            if (sci.Modify()) throw std::runtime_error("Save the file before marking it reviewed.");
            auto& change = found->second.review;
            m_review.mark(path.lexically_relative(m_review.root), change, !change.reviewed);
            change.reviewed = !change.reviewed;
            change.outdated = false;
            found->second.hidden = m_review.hideReviewed && change.reviewed;
            if (change.reviewed)
            {
                std::vector<std::wstring> candidates;
                auto it = found;
                while (true)
                {
                    if (++it == m_gitMarks.end()) it = m_gitMarks.begin();
                    if (it == found) break;
                    if (!it->second.folder && !it->second.review.reviewed && m_review.contains(it->first))
                        candidates.push_back(it->first);
                }
                for (const auto& candidate : candidates)
                {
                    if (!m_review.contains(candidate) || !m_gitMarks.contains(candidate)) continue;
                    if (m_fileTree.PreviewImage(candidate) ||
                        OpenFile(candidate, OpenFlags::AddToMRU | OpenFlags::IgnoreIfMissing) >= 0) break;
                }
            }
        }
        else if (id == cmdReviewNote)
        {
            if (!m_review.contains(path)) throw std::runtime_error("Choose a file in the active workspace.");
            auto file = path.lexically_relative(m_review.root);
            ReviewDialog input{L"Review note (leave blank to remove)", {}, Wide(m_review.notes()[{file, line + 1}])};
            if (input.show(*this))
            {
                m_review.note(file, line + 1, CUnicodeUtils::StdGetUTF8(input.text));
                Review::paintNotes(sci, m_review, path);
            }
            return;
        }
        else if (id == cmdCopyReview)
        {
            auto text = m_review.markdown();
            if (text.empty()) throw std::runtime_error("Add a review note first.");
            sci.CopyText(static_cast<Scintilla::Position>(text.size()), text.c_str());
            return;
        }
        else if (id == cmdChangedFunctions || id == cmdSignatureChanges)
        {
            const bool signatures = id == cmdSignatureChanges;
            Review::Work work(m_review, signatures ? Review::Work::Job::Signatures : Review::Work::Job::Ranges);
            if (!completeReviewWork(*this, work) || work.session.root != m_review.root) return;
            CScintillaWnd scratch(g_hRes);
            if (!scratch.InitScratch(g_hRes)) throw std::runtime_error("Cannot initialize function search.");
            auto lookup = [](const auto& file) {
                auto& styles = CLexStyles::Instance();
                auto lang = styles.GetLanguageForPath(file.wstring());
                return std::pair{styles.GetFunctionRegexForLang(lang), styles.GetFunctionRegexTrimForLang(lang)};
            };
            auto functions = signatures ? Review::changedSignatures(work.sources, scratch.Scintilla(), lookup, work.callers)
                                        : Review::changedFunctions(m_review, work.ranges, scratch.Scintilla(), lookup);
            if (functions.empty()) throw std::runtime_error(signatures ? "No signature changes found in C/C++, Rust, Go or Scheme."
                                                                       : "No changed functions found in saved files.");
            ReviewDialog dialog{signatures ? L"Signature Changes" : L"Changed Functions"};
            for (const auto& fn : functions)
            {
                dialog.choices.push_back(Wide(fn.label) + L"    " + fn.file.wstring() +
                                         (fn.line ? L":" + std::to_wstring(fn.line) : L""));
                if (signatures) dialog.comparisons.emplace_back(Wide(fn.before), Wide(fn.after));
            }
            if (!dialog.show(*this)) return;
            const auto& fn = functions[dialog.selected];
            if (fn.line <= 0) return;
            if (OpenFile((m_review.root / fn.file).wstring(), OpenFlags::AddToMRU | OpenFlags::IgnoreIfMissing) >= 0)
                sci.GotoLine(fn.line - 1);
            return;
        }
        ++m_reviewVersion;
        m_gitRefreshNeeded = true;
        m_fileTree.SetChangesOnly(true);
        ClearGitOverlay();
        ReviewCaption();
        RefreshGitStatus();
        SetFocus(m_editor);
    }
    catch (const std::exception& e)
    {
        MessageBoxW(*this, Wide(e.what()).c_str(), L"Review Tools", MB_OK | MB_ICONINFORMATION);
    }
}

namespace
{
INT_PTR CALLBACK SchemePanelProc(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_INITDIALOG)
    {
        SetWindowLongPtrW(dialog, DWLP_USER, lParam);
        CTheme::Instance().SetThemeForDialog(dialog, CTheme::Instance().IsDarkTheme());
        SendDlgItemMessageW(dialog, IDC_SCHEME_LOG, EM_SETLIMITTEXT, 3 * 1024 * 1024, 0);
        SendDlgItemMessageW(dialog, IDC_SCHEME_INPUT, EM_SETCUEBANNER, TRUE,
                            reinterpret_cast<LPARAM>(L"Evaluate Scheme - Enter to submit"));
        EnableWindow(GetDlgItem(dialog, IDC_SCHEME_GO), FALSE);
        EnableWindow(GetDlgItem(dialog, IDC_SCHEME_STOP), FALSE);
        return TRUE;
    }
    auto* owner = reinterpret_cast<CMainWindow*>(GetWindowLongPtrW(dialog, DWLP_USER));
    if (!owner) return FALSE;
    if (message == WM_SIZE)
    {
        const int width = LOWORD(lParam), height = HIWORD(lParam);
        auto scale = [&](int pixels) { return CDPIAware::Instance().Scale(dialog, pixels); };
        const int row = scale(26), gap = scale(3);
        auto place = [&](int id, int x, int y, int w, int h) {
            MoveWindow(GetDlgItem(dialog, id), x, y, (std::max)(w, 0), (std::max)(h, 0), TRUE);
        };
        int right = width;
        for (int id : {IDCANCEL, IDC_SCHEME_CLEAR, IDC_SCHEME_RESET, IDC_SCHEME_STOP, IDC_SCHEME_RUN, IDC_SCHEME_GO})
        {
            int w = (std::min)(scale(id == IDC_SCHEME_GO ? 94 : 58), width / 6);
            right -= w;
            place(id, right, 0, w - gap, row);
        }
        place(IDC_SCHEME_TITLE, gap, gap, right - gap, row - gap);
        place(IDC_SCHEME_LOG, 0, row + gap, width, height - 2 * (row + gap));
        place(IDC_SCHEME_INPUT, 0, height - row, width - scale(84), row);
        place(IDOK, width - scale(81), height - row, scale(81), row);
        return TRUE;
    }
    if (message == WM_COMMAND && HIWORD(wParam) == BN_CLICKED)
    {
        owner->SchemeCommand(LOWORD(wParam));
        return TRUE;
    }
    return FALSE;
}
}

const Scheme::Names& CMainWindow::SchemeNames()
{
    std::filesystem::path file;
    if (IsSchemeDocument()) file = m_docManager.GetDocumentFromID(m_tabBar.GetCurrentTabId()).m_path;
    return m_schemeIndex.get(GetFileTreePath(), file);
}

bool CMainWindow::IsSchemeDocument()
{
    auto id = m_tabBar.GetCurrentTabId();
    return m_docManager.HasDocumentID(id) && m_docManager.GetDocumentFromID(id).GetLanguage() == "Scheme";
}

bool CMainWindow::SchemeMessage(MSG& message)
{
    if (!m_schemePanel || !IsWindowVisible(m_schemePanel) || !IsChild(m_schemePanel, message.hwnd)) return false;
    if (message.message == WM_KEYDOWN && message.wParam == VK_RETURN &&
        message.hwnd == GetDlgItem(m_schemePanel, IDC_SCHEME_INPUT))
    {
        SchemeCommand(IDOK);
        return true;
    }
    if (message.message == WM_KEYDOWN && (GetKeyState(VK_CONTROL) & 0x8000) &&
        message.wParam >= VK_F1 && message.wParam <= VK_F24) return false;
    return IsDialogMessageW(m_schemePanel, &message) != FALSE;
}

void CMainWindow::AppendScheme(const std::string& message)
{
    if (message.empty()) return;
    auto edit = GetDlgItem(m_schemePanel, IDC_SCHEME_LOG);
    auto text = Wide(message);
    std::wstring lines;
    for (wchar_t ch : text)
    {
        if (ch == L'\n' && !lines.empty() && lines.back() != L'\r') lines += L'\r';
        lines += ch ? ch : L' ';
    }
    if (lines.empty() || lines.back() != '\n') lines += L"\r\n";
    if (GetWindowTextLengthW(edit) > 1024 * 1024) SetWindowTextW(edit, L"");
    SendMessageW(edit, EM_SETSEL, static_cast<WPARAM>(-1), -1);
    SendMessageW(edit, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(lines.c_str()));
    SendMessageW(edit, EM_SCROLLCARET, 0, 0);
}

void CMainWindow::JumpScheme(const std::filesystem::path& file, int line, int column)
{
    if (!file.empty() && OpenFile(file.wstring(), OpenFlags::AddToMRU | OpenFlags::IgnoreIfMissing) < 0) return;
    auto& sci = m_editor.Scintilla();
    auto n = std::clamp<Scintilla::Line>(line - 1, 0, sci.LineCount() - 1);
    sci.EnsureVisible(n);
    sci.GotoPos((std::min)(sci.PositionFromLine(n) + (std::max)(0, column - 1), sci.LineEndPosition(n)));
    SetFocus(m_editor);
}

void CMainWindow::PollScheme()
{
    if (!m_scheme) return;
    auto response = m_scheme->poll();
    if (!response) return;
    KillTimer(*this, schemePollTimer);
    m_schemeResult = std::move(*response);
    auto& result = m_schemeResult;
    EnableWindow(GetDlgItem(m_schemePanel, IDC_SCHEME_STOP), FALSE);
    EnableWindow(GetDlgItem(m_schemePanel, IDC_SCHEME_GO), result.line > 0);
    EnableWindow(GetDlgItem(m_schemePanel, IDC_SCHEME_INPUT), TRUE);
    AppendScheme(result.output);
    if (!result.error.empty())
    {
        if (!IsWindowVisible(m_schemePanel))
        {
            ShowWindow(m_schemePanel, SW_SHOWNOACTIVATE);
            ResizeChildWindows();
        }
        AppendScheme(result.error);
    }
    else if (!result.generated.empty()) JumpScheme(result.generated, 1, 1);
    else if (result.output.empty()) AppendScheme("OK");
    if (result.inlineResult && IsSchemeDocument() &&
        m_docManager.GetDocumentFromID(m_tabBar.GetCurrentTabId()).m_path == result.file.wstring())
    {
        auto tip = result.error.empty() ? result.output : result.error;
        while (!tip.empty() && (tip.back() == '\n' || tip.back() == '\r')) tip.pop_back();
        if (tip.empty()) tip = "OK";
        auto& sci = m_editor.Scintilla();
        sci.CallTipShow(sci.CurrentPos(), tip.substr(0, 1024).c_str());
    }
    if (result.file.empty() && IsWindowVisible(m_schemePanel)) SetFocus(GetDlgItem(m_schemePanel, IDC_SCHEME_INPUT));
}

void CMainWindow::SchemeCommand(UINT id)
{
    using namespace Scheme;
    try
    {
        const bool scheme = IsSchemeDocument();
        const auto doc = m_tabBar.GetCurrentTabId();
        auto& sci = m_editor.Scintilla();
        fs::path file;
        if (scheme) file = m_docManager.GetDocumentFromID(doc).m_path;
        fs::path root = GetFileTreePath();
        if (root.empty()) root = file.parent_path();
        if (id == cmdSchemePrevious || id == cmdSchemeNext || id == cmdSchemeExpand)
        {
            if (scheme) navigate(sci, id == cmdSchemePrevious ? "scheme-previous" :
                                     id == cmdSchemeNext ? "scheme-next" : "scheme-expand");
            return;
        }
        if (scheme && (id == cmdGotoSymbol || id == cmdClangReferences || id == cmdPeekDefinition ||
                       id == cmdSchemeCallers || id == cmdCodeReview))
        {
            auto text = buffer(sci);
            Source source(text);
            if (id == cmdCodeReview)
            {
                ReviewDialog dialog{L"Scheme structure"};
                for (auto& issue : source.issues)
                    dialog.choices.push_back(L"Line " + std::to_wstring(issue.line) + L"    " + Wide(issue.message));
                if (dialog.choices.empty()) MessageBoxW(*this, L"No structural Scheme errors found.", L"Scheme", MB_OK);
                else if (dialog.show(*this)) JumpScheme(file, source.issues[dialog.selected].line, 1);
                return;
            }
            auto name = source.symbol(sci.CurrentPos(), id == cmdGotoSymbol || id == cmdPeekDefinition);
            if (name.empty()) throw std::runtime_error("Place the caret on a Scheme name.");
            auto query = id == cmdClangReferences ? Query::References : id == cmdSchemeCallers ? Query::Callers : Query::Definitions;
            auto matches = search(root, file, source, name, query);
            if (query == Query::Definitions && (matches.empty() || id == cmdPeekDefinition))
            {
                auto hint = matches.empty() ? std::string(documentation(name)) : matches.front().label;
                if (!hint.empty()) { sci.CallTipShow(sci.CurrentPos(), hint.c_str()); return; }
            }
            if (matches.empty()) throw std::runtime_error("No matching Scheme names found.");
            ReviewDialog dialog{L"Scheme"};
            for (const auto& match : matches)
                dialog.choices.push_back(Wide(match.label) + L"    " + match.file.wstring() + L":" + std::to_wstring(match.line));
            if ((matches.size() > 1 || query != Query::Definitions) && !dialog.show(*this)) return;
            const auto& match = matches[dialog.selected];
            JumpScheme(match.file, match.line, match.column);
            return;
        }
        if (!m_scheme)
        {
            m_scheme = std::make_unique<Runtime>(fs::path(CAppUtils::GetDataPath()) / L"scheme");
            m_schemePanel = CreateDialogParamW(g_hInst, MAKEINTRESOURCEW(IDD_SCHEME_CONSOLE), *this, SchemePanelProc,
                                               reinterpret_cast<LPARAM>(this));
            if (!m_schemePanel) { m_scheme.reset(); throw std::runtime_error("Cannot create the Scheme console."); }
        }
        if (id == IDCANCEL || (id == cmdSchemeConsole && IsWindowVisible(m_schemePanel)))
        {
            ShowWindow(m_schemePanel, SW_HIDE);
            ResizeChildWindows();
            SetFocus(m_editor);
            return;
        }
        if (id == IDC_SCHEME_GO) { JumpScheme(m_schemeResult.file, m_schemeResult.line, m_schemeResult.column); return; }
        if (id == IDC_SCHEME_STOP) { m_scheme->cancel(); return; }
        if (id == IDC_SCHEME_CLEAR) { SetDlgItemTextW(m_schemePanel, IDC_SCHEME_LOG, L""); return; }
        if (id == IDC_SCHEME_RESET)
        {
            m_scheme->reset(m_schemeWorkspace);
            m_schemeInput.clear();
            AppendScheme("Session reset.");
            return;
        }
        if (m_schemeWorkspace != root)
        {
            m_schemeWorkspace = root;
            SetDlgItemTextW(m_schemePanel, IDC_SCHEME_LOG, L"");
            m_schemeInput.clear();
        }
        SetDlgItemTextW(m_schemePanel, IDC_SCHEME_TITLE, (L"Scheme   " + root.filename().wstring()).c_str());
        if (id != cmdSchemeInline)
        {
            ShowWindow(m_schemePanel, SW_SHOWNOACTIVATE);
            ResizeChildWindows();
        }
        auto entry = GetDlgItem(m_schemePanel, IDC_SCHEME_INPUT);
        if (id == cmdSchemeConsole) { SetFocus(entry); return; }
        if (m_scheme->busy()) throw std::runtime_error("Scheme is busy. Press Stop to cancel.");
        Request job;
        job.workspace = root;
        if (id == IDOK)
        {
            std::wstring line(static_cast<size_t>(GetWindowTextLengthW(entry)) + 1, 0);
            line.resize(GetWindowTextW(entry, line.data(), static_cast<int>(line.size())));
            if (line.empty()) return;
            job.source = m_schemeInput + CUnicodeUtils::StdGetUTF8(line);
            Source input(job.source);
            if (std::any_of(input.issues.begin(), input.issues.end(), [](const auto& issue) { return issue.message == "Unclosed list"; }))
            {
                if (job.source.size() > 1024 * 1024) throw std::runtime_error("Expression exceeds 1 MiB.");
                m_schemeInput = job.source + "\n";
                SetWindowTextW(entry, L"");
                AppendScheme("... " + CUnicodeUtils::StdGetUTF8(line));
                return;
            }
        }
        else if (id == cmdSchemeInstall || id == cmdSchemeInterpreter) job.action = Operation::Install;
        else
        {
            if (!scheme) throw std::runtime_error("Select a Scheme tab to use this command.");
            auto op = id == cmdBuildProject ? Operation::Compile : id == cmdRunTests ? Operation::Tests :
                      id == cmdSchemeInline ? Operation::Inline : id == cmdSchemeRun || id == IDC_SCHEME_RUN ?
                      Operation::Program : Operation::Evaluate;
            if ((op == Operation::Compile || op == Operation::Tests) &&
                (file.empty() || m_docManager.GetDocumentFromID(doc).m_bIsDirty))
                throw std::runtime_error("Save the Scheme file before compiling or running tests.");
            job = submission(sci, root, file, op, id == cmdSchemeDocument || op == Operation::Program,
                             id == cmdRunTestAtCaret);
        }
        if (!m_scheme->available() || job.action == Operation::Install)
        {
            auto message = L"Download Plague Scheme (" + Wide(Runtime::downloadSize()) +
                           L") from blunderitis/plague-scheme on GitHub?\n\nYes installs the tools for this user. "
                           L"No lets you select an existing pscm-eval.exe. Run only trusted Scheme code.";
            auto choice = id == cmdSchemeInterpreter || Runtime::package().empty() ? IDNO :
                          MessageBoxW(*this, message.c_str(), L"Install Plague Scheme", MB_YESNOCANCEL | MB_ICONQUESTION);
            if (choice == IDNO)
            {
                IFileOpenDialogPtr dialog;
                if (CAppUtils::FailedShowMessage(dialog.CreateInstance(CLSID_FileOpenDialog))) return;
                COMDLG_FILTERSPEC filters[] = {{L"Plague Scheme", L"pscm-eval.exe"}, {L"Executables", L"*.exe"}};
                dialog->SetTitle(L"Choose pscm-eval.exe");
                dialog->SetFileTypes(_countof(filters), filters);
                dialog->SetOptions(FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
                const auto result = dialog->Show(*this);
                if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED) || CAppUtils::FailedShowMessage(result)) return;
                IShellItemPtr item;
                if (CAppUtils::FailedShowMessage(dialog->GetResult(&item))) return;
                PWSTR path = nullptr;
                if (CAppUtils::FailedShowMessage(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) return;
                OnOutOfScope(CoTaskMemFree(path););
                m_scheme->choose(path);
                if (job.action == Operation::Install) { AppendScheme("Interpreter selected."); return; }
            }
            else if (choice == IDYES)
            {
                job.install = true;
                AppendScheme("Downloading and verifying Plague Scheme...");
            }
            else return;
        }
        if (id == IDOK)
        {
            AppendScheme("> " + job.source);
            SetWindowTextW(entry, L"");
            m_schemeInput.clear();
        }
        else if (!file.empty()) AppendScheme("> " + utf8(file.filename()));
        m_scheme->submit(std::move(job));
        EnableWindow(entry, FALSE);
        EnableWindow(GetDlgItem(m_schemePanel, IDC_SCHEME_STOP), TRUE);
        EnableWindow(GetDlgItem(m_schemePanel, IDC_SCHEME_GO), FALSE);
        SetTimer(*this, schemePollTimer, 40, nullptr);
    }
    catch (const std::exception& e)
    {
        if (m_schemePanel && IsWindowVisible(m_schemePanel)) AppendScheme(e.what());
        else MessageBoxW(*this, Wide(e.what()).c_str(), L"Scheme", MB_OK | MB_ICONINFORMATION);
    }
}
