#include "GitChanges.h"
#include "../Review/Editor.h"
#include "RevealPosition.h"
#include "GitCommand.h"
#include "TextFormat.h"
#include "../EditorHistory.h"
#include "../DeletedCodePreview.h"
#include "../GitOverlay.h"
#include <algorithm>
#include <optional>

namespace
{
constexpr int added = 0, changed = 1, removed = 2, indicator = 8;

// A staged addition has an empty baseline. An untracked file has none.
std::optional<std::string> baselineId(const std::string& path, GCancellable* cancel)
{
    gchar* directory = g_path_get_dirname(path.c_str());
    gchar* filename = g_path_get_basename(path.c_str());
    std::string spec = std::string("HEAD:./") + filename;
    const char* resolve[] = {"git", "rev-parse", "--verify", "--quiet", spec.c_str(), nullptr};
    auto id = gitOutput(directory, resolve, cancel);
    if (id && !id->empty() && id->back() == '\n')
        id->pop_back();
    if (!id && !g_cancellable_is_cancelled(cancel))
    {
        const char* staged[] = {"git", "--literal-pathspecs", "diff", "--cached", "--no-renames",
            "--diff-filter=A", "--name-only", "-z", "--", filename, nullptr};
        auto paths = gitOutput(directory, staged, cancel, GitOverlayMaxBytes);
        if (paths && !paths->empty()) id.emplace();
    }
    g_free(directory);
    g_free(filename);
    return id;
}

std::shared_ptr<const std::string> baselineFor(const std::string& path, const std::string& id, GCancellable* cancel, std::optional<Encoding> hint)
{
    if (id.empty()) return std::make_shared<const std::string>();
    gchar* directory = g_path_get_dirname(path.c_str());
    const char* blob[] = {"git", "cat-file", "blob", id.c_str(), nullptr};
    auto data = gitOutput(directory, blob, cancel, GitOverlayMaxBytes);
    g_free(directory);
    Encoding encoding;
    auto* file = g_file_new_for_path(path.c_str());
    auto rules = fileRules(file);
    g_object_unref(file);
    if (!data || !decodeFile(*data, encoding, nullptr, hint ? hint : rules.encoding) || data->find('\0') != data->npos)
        return {};
    return std::make_shared<const std::string>(NormalizeGitText(*data));
}
}

struct GitChanges::State : std::enable_shared_from_this<State>
{
    Scintilla::ScintillaCall& editor;
    std::string path;
    std::optional<Encoding> hint;
    Review::Session session;
    std::shared_ptr<std::atomic_bool> hover;
    bool showingBlame = false;
    GitOverlay overlay;
    std::optional<std::string> id;
    DeletedCodePreview preview;
    bool visible = true;
    bool reload = true;
    guint timer = 0;
    GCancellable* cancel = nullptr;

    struct Work
    {
        std::weak_ptr<State> owner;
        std::string path;
        std::string buffer;
        bool reload;
        GitOverlay result;
        bool probe = false;
        std::optional<std::string> id;
        std::atomic_bool stopping{false};
        Review::Session session;
        std::optional<Encoding> hint;
    };

    explicit State(Scintilla::ScintillaCall& editor) : editor(editor) {}

    void stop()
    {
        if (timer)
        {
            g_source_remove(timer);
            timer = 0;
        }
        if (cancel)
        {
            g_cancellable_cancel(cancel);
            g_clear_object(&cancel);
        }
    }

    ~State() { if (hover) *hover = true; stop(); }

    void paint()
    {
        for (int marker : {added, changed, removed})
            editor.MarkerDeleteAll(marker);
        editor.SetIndicatorCurrent(indicator);
        editor.IndicatorClearRange(0, editor.Length());
        for (const auto& hunk : overlay.hunks)
        {
            for (int i = 0; i < hunk.modified + hunk.added; ++i)
                editor.MarkerAdd(hunk.line + i, i < hunk.modified ? changed : added);
            if (hunk.deletionLine >= 0)
                editor.MarkerAdd(hunk.deletionLine, removed);
            for (auto span : hunk.spans)
                editor.IndicatorFillRange(span.offset, span.length);
        }
    }

    static void run(GTask* task, gpointer, gpointer data, GCancellable* cancel)
    {
        auto& work = *static_cast<Work*>(data);
        auto id = g_cancellable_connect(cancel, G_CALLBACK(+[](GCancellable*, gpointer data) {
            static_cast<Work*>(data)->stopping = true;
        }), data, nullptr);
        if (!work.reload && !work.probe && work.session.mode != Review::Mode::Staged)
            work.result = CompareGitText(work.result.baseline, work.buffer, work.stopping);
        else if (work.session.mode != Review::Mode::Working && work.session.contains(work.path))
        {
            try
            {
                auto name = std::filesystem::path(work.path).lexically_relative(work.session.root);
                auto [base, staged] = work.session.texts(name, work.stopping);
                work.id = ReviewPlatform::fingerprint(base) + (staged ? ReviewPlatform::fingerprint(*staged) : "");
                Encoding encoding;
                if (!work.probe && decodeFile(base, encoding, nullptr, work.hint) && (!staged || decodeFile(*staged, encoding, nullptr, work.hint)))
                    work.result = CompareReviewText(NormalizeGitText(base), staged, work.buffer, work.stopping);
            }
            catch (const std::exception&) { work.result = {}; }
        }
        else
        {
            if (work.reload || work.probe)
                work.id = baselineId(work.path, cancel);
            if (!work.probe)
            {
                auto baseline = work.result.baseline;
                if (work.reload)
                    baseline = work.id ? baselineFor(work.path, *work.id, cancel, work.hint) : nullptr;
                work.result = CompareGitText(baseline, work.buffer, work.stopping);
            }
        }
        if (id)
            g_cancellable_disconnect(cancel, id);
        g_task_return_boolean(task, TRUE);
    }

    static void done(GObject*, GAsyncResult* result, gpointer)
    {
        auto* task = G_TASK(result);
        auto& work = *static_cast<Work*>(g_task_get_task_data(task));
        auto state = work.owner.lock();
        if (state && g_task_propagate_boolean(task, nullptr) && state->cancel == g_task_get_cancellable(task))
        {
            g_clear_object(&state->cancel);
            if (work.probe)
            {
                if (state->id != work.id)
                {
                    state->reload = true;
                    state->start();
                }
                return;
            }
            if (work.reload)
            {
                if (state->id != work.id)
                    state->preview.dismiss(state->editor);
                state->id = std::move(work.id);
            }
            state->reload = false;
            state->overlay = std::move(work.result);
            state->paint();
        }
    }

    void start(bool probe = false)
    {
        timer = 0;
        auto length = editor.Length();
        if (path.empty() || !fitsGitOverlay(length, editor.LineCount()))
        {
            overlay = {};
            paint();
            reload = true;
            return;
        }
        if (!probe && !reload && !overlay.baseline)
            return;
        cancel = g_cancellable_new();
        auto* work = new Work{weak_from_this(), path,
            probe ? std::string{} : std::string(static_cast<const char*>(editor.CharacterPointer()), length),
            reload, {overlay.baseline, {}}, probe};
        work->session = session;
        work->hint = hint;
        auto* task = g_task_new(nullptr, cancel, done, nullptr);
        g_task_set_task_data(task, work, [](gpointer data) { delete static_cast<Work*>(data); });
        g_task_run_in_thread(task, run);
        g_object_unref(task);
    }
};

GitChanges::GitChanges(Scintilla::ScintillaCall& editor) : state(std::make_shared<State>(editor))
{
    editor.SetMouseDwellTime(550);
    editor.SetMarginWidthN(1, 10);
    editor.SetMarginMaskN(1, (1 << added) | (1 << changed) | (1 << removed));
    editor.SetMarginSensitiveN(1, true);
    for (int marker : {added, changed, removed})
        editor.MarkerDefine(marker, marker == removed ? Scintilla::MarkerSymbol::ShortArrow : Scintilla::MarkerSymbol::LeftRect);
    editor.MarkerSetBack(added, 0x5EA13A);
    editor.MarkerSetBack(changed, 0xDC9444);
    editor.MarkerSetBack(removed, 0x4C4CDC);
    editor.IndicSetStyle(indicator, Scintilla::IndicatorStyle::StraightBox);
    editor.IndicSetFore(indicator, 0xE29642);
    editor.IndicSetAlpha(indicator, static_cast<Scintilla::Alpha>(45));
}

GitChanges::~GitChanges() = default;

void GitChanges::setVisible(bool visible)
{
    if (state->visible == visible)
        return;
    state->visible = visible;
    state->editor.SetMarginWidthN(1, visible ? 10 : 0);
    if (!visible)
    {
        state->overlay = {};
        state->paint();
    }
    refresh(true);
}

void GitChanges::setSession(const Review::Session& session)
{
    cancelBlame();
    dismissDeletion();
    state->session = session;
    state->overlay = {};
    state->paint();
    Review::paintNotes(state->editor, session, state->path);
    refresh(true);
}

bool GitChanges::revert(int line)
{
    return Review::revert(state->editor, state->overlay, line);
}

void GitChanges::cancelBlame()
{
    if (state->hover) *state->hover = true;
    if (state->showingBlame) state->editor.CallTipCancel();
    state->showingBlame = false;
}

void GitChanges::blame(int line)
{
    cancelBlame();
    if (state->path.empty() || line < 0 || state->editor.CallTipActive()) return;
    if (state->editor.Modify())
    {
        state->editor.CallTipShow(state->editor.PositionFromLine(line), "Save to refresh line history");
        state->showingBlame = true;
        return;
    }
    struct Request
    {
        std::weak_ptr<State> owner;
        std::shared_ptr<std::atomic_bool> stop;
        std::string path;
        int line;
        std::string text;
    };
    state->hover = std::make_shared<std::atomic_bool>(false);
    auto* task = g_task_new(nullptr, nullptr, +[](GObject*, GAsyncResult* result, gpointer) {
        auto& work = *static_cast<Request*>(g_task_get_task_data(G_TASK(result)));
        auto owner = work.owner.lock();
        if (!owner || *work.stop || work.text.empty() || owner->editor.CallTipActive()) return;
        owner->editor.CallTipShow(owner->editor.PositionFromLine(work.line), work.text.c_str());
        owner->showingBlame = true;
    }, nullptr);
    g_task_set_task_data(task, new Request{state, state->hover, state->path, line, {}},
                         [](gpointer p) { delete static_cast<Request*>(p); });
    g_task_run_in_thread(task, +[](GTask* task, gpointer, gpointer data, GCancellable*) {
        auto& work = *static_cast<Request*>(data);
        try { work.text = Review::blame(work.path, work.line + 1, *work.stop); }
        catch (const std::exception&) {}
        g_task_return_boolean(task, TRUE);
    });
    g_object_unref(task);
}

void GitChanges::setFile(GFile* file, std::optional<Encoding> hint)
{
    state->hint = hint;
    char* path = file ? g_file_get_path(file) : nullptr;
    cancelBlame();
    state->path = path ? path : "";
    Review::paintNotes(state->editor, state->session, state->path);
    g_free(path);
    state->overlay = {};
    state->paint();
    refresh(true);
}

void GitChanges::refresh(bool reloadBaseline)
{
    state->stop();
    state->reload |= reloadBaseline;
    if (state->visible && !state->path.empty())
        state->timer = g_timeout_add(200, [](gpointer data) -> gboolean {
            static_cast<State*>(data)->start();
            return G_SOURCE_REMOVE;
        }, state.get());
}

void GitChanges::pollBaseline()
{
    if (state->session.mode != Review::Mode::Working && state->session.mode != Review::Mode::Staged &&
        state->session.contains(state->path)) return;
    if (state->visible && !state->path.empty() && !state->cancel && !state->timer &&
        fitsGitOverlay(state->editor.Length(), state->editor.LineCount()))
        state->start(true);
}

void GitChanges::navigate(bool previous)
{
    const int previousPreview = state->preview.dismiss(state->editor);
    if (state->overlay.hunks.empty())
        return;
    auto& editor = state->editor;
    auto line = editor.LineFromPosition(editor.CurrentPos());
    const int target = state->overlay.adjacentLine(line, !previous);
    if (target < 0) return;
    revealPosition(editor, editor.PositionFromLine(target));
    if (target != previousPreview) showDeletion(target);
}

void GitChanges::showDeletion(int line)
{
    dismissDeletion();
    for (const auto& hunk : state->overlay.hunks)
        if (hunk.deletionLine == line && !hunk.deleted.empty())
        {
            state->preview.show(state->editor, line, hunk.deleted.c_str());
            break;
        }
}

void GitChanges::dismissDeletion()
{
    state->preview.dismiss(state->editor);
}

void GitChanges::dismissMovedDeletion()
{
    state->preview.dismissIfMoved(state->editor);
}
