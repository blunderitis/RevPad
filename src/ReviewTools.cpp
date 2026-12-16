#include "stdafx.h"
#include "MainWindow.h"
#include "RevPad.h"
#include "RevPadUI.h"
#include "LexStyles.h"
#include "UnicodeUtils.h"
#include "Theme.h"
#include "Review/Editor.h"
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
                auto it = found;
                while (true)
                {
                    if (++it == m_gitMarks.end()) it = m_gitMarks.begin();
                    if (it == found) break;
                    if (it->second.folder || it->second.review.reviewed || !m_review.contains(it->first)) continue;
                    if (OpenFile(it->first, OpenFlags::AddToMRU | OpenFlags::IgnoreIfMissing) >= 0) break;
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
            auto functions = signatures ? Review::changedSignatures(work.sources, scratch.Scintilla(), lookup)
                                        : Review::changedFunctions(m_review, work.ranges, scratch.Scintilla(), lookup);
            if (functions.empty()) throw std::runtime_error(signatures ? "No signature changes found in C/C++, Rust or Go."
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
