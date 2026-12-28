#include "SchemeConsole.h"
#include "ChoiceList.h"
#include "RevealPosition.h"
#include <stdexcept>

namespace
{
using namespace Scheme;
struct Console
{
    GtkWidget *frame, *box, *log, *entry, *title, *jump, *stop;
    SchemeContext context;
    SchemeOpen open;
    Runtime runtime{fs::path(g_get_user_data_dir()) / "revpad" / "scheme"};
    guint timer = 0;
    Response last;
    CompletionIndex completions;
    fs::path workspace;
    std::string partial;

    ~Console() { if (timer) g_source_remove(timer); }
    void append(std::string text)
    {
        if (text.empty()) return;
        if (text.back() != '\n') text += '\n';
        auto* valid = g_utf8_make_valid(text.data(), text.size());
        auto* view = GTK_TEXT_VIEW(log);
        auto* buffer = gtk_text_view_get_buffer(view);
        if (gtk_text_buffer_get_char_count(buffer) > 1024 * 1024) gtk_text_buffer_set_text(buffer, "", 0);
        GtkTextIter end;
        gtk_text_buffer_get_end_iter(buffer, &end);
        gtk_text_buffer_insert(buffer, &end, valid, -1);
        g_free(valid);
        gtk_text_buffer_place_cursor(buffer, &end);
        gtk_text_view_scroll_mark_onscreen(view, gtk_text_buffer_get_insert(buffer));
    }
    void show(const fs::path& root, bool reveal = true)
    {
        if (workspace != root)
        {
            workspace = root;
            partial.clear();
            gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(log)), "", 0);
            gtk_widget_hide(jump);
        }
        auto label = root.empty() ? std::string("Scheme") : "Scheme · " + root.filename().string();
        gtk_label_set_text(GTK_LABEL(title), label.c_str());
        gtk_widget_set_tooltip_text(title, root.c_str());
        if (reveal) gtk_widget_show(box);
    }
    bool choose()
    {
        auto* dialog = gtk_file_chooser_dialog_new("Select Plague Scheme (pscm-eval)", GTK_WINDOW(frame),
            GTK_FILE_CHOOSER_ACTION_OPEN, "_Cancel", GTK_RESPONSE_CANCEL, "_Choose", GTK_RESPONSE_ACCEPT, nullptr);
        auto* path = gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT ?
                     gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog)) : nullptr;
        gtk_widget_destroy(dialog);
        if (!path) return false;
        fs::path exe(path);
        g_free(path);
        if (!g_file_test(exe.c_str(), G_FILE_TEST_IS_EXECUTABLE)) throw std::runtime_error("Choose an executable pscm-eval file.");
        runtime.choose(exe);
        append("Using " + exe.string());
        return true;
    }
    bool prepare(Request& job)
    {
        if (runtime.available() && job.action != Operation::Install) return true;
        auto* dialog = gtk_message_dialog_new(GTK_WINDOW(frame), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION,
            GTK_BUTTONS_NONE, "Install Plague Scheme?");
        auto text = "Download the evaluator and Scheme-to-C compiler (" + Runtime::downloadSize() +
                    ") from blunderitis/plague-scheme on GitHub for this user. Scheme code runs with your permissions.";
        if (Runtime::package().empty()) text = "Select a local pscm-eval with editor support for this platform.";
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", text.c_str());
        gtk_dialog_add_buttons(GTK_DIALOG(dialog), "_Cancel", GTK_RESPONSE_CANCEL, "_Use Existing…", GTK_RESPONSE_YES, nullptr);
        if (!Runtime::package().empty()) gtk_dialog_add_button(GTK_DIALOG(dialog), "_Install", GTK_RESPONSE_ACCEPT);
        const auto choice = gtk_dialog_run(GTK_DIALOG(dialog));
        gtk_widget_destroy(dialog);
        if (choice == GTK_RESPONSE_YES) return choose() && job.action != Operation::Install;
        if (choice != GTK_RESPONSE_ACCEPT) return false;
        job.install = true;
        return true;
    }
    bool start(Request job, bool interactive = false)
    {
        if (runtime.busy()) throw std::runtime_error("Scheme is busy. Press Stop to cancel.");
        if (!prepare(job)) return false;
        if (job.install) append("Downloading and verifying Plague Scheme…");
        if (interactive) append("> " + job.source);
        else if (job.action != Operation::Install)
            append("› " + (job.file.empty() ? std::string("Untitled") : job.file.filename().string()));
        runtime.submit(std::move(job));
        gtk_widget_hide(jump);
        gtk_widget_set_sensitive(stop, TRUE);
        gtk_widget_set_sensitive(entry, FALSE);
        timer = g_timeout_add(40, +[](gpointer data) -> gboolean {
            auto& self = *static_cast<Console*>(data);
            auto result = self.runtime.poll();
            if (!result) return G_SOURCE_CONTINUE;
            self.timer = 0;
            gtk_widget_set_sensitive(self.stop, FALSE);
            gtk_widget_set_sensitive(self.entry, TRUE);
            self.finish(std::move(*result));
            return G_SOURCE_REMOVE;
        }, this);
        return true;
    }
    void finish(Response result)
    {
        const auto tab = context(frame);
        if (workspace != result.workspace) show(result.workspace);
        last = std::move(result);
        append(last.output);
        if (!last.error.empty())
        {
            show(last.workspace);
            append(last.error);
            if (last.line > 0)
            {
                auto label = "Go to line " + std::to_string(last.line);
                gtk_button_set_label(GTK_BUTTON(jump), label.c_str());
                gtk_widget_show(jump);
            }
        }
        else if (!last.generated.empty()) open(frame, last.generated, 1, 1);
        else if (last.output.empty()) append("✓");
        if (last.inlineResult && tab.editor && tab.file == last.file && tab.workspace == last.workspace)
        {
            auto tip = last.error.empty() ? last.output : last.error;
            while (!tip.empty() && (tip.back() == '\n' || tip.back() == '\r')) tip.pop_back();
            if (tip.empty()) tip = "✓";
            auto* valid = g_utf8_make_valid(tip.data(), std::min<size_t>(tip.size(), 1024));
            tab.editor->CallTipShow(tab.editor->CurrentPos(), valid);
            g_free(valid);
        }
        if (last.file.empty() && gtk_widget_get_visible(box)) gtk_widget_grab_focus(entry);
    }
    void lookup(const SchemeTab& tab, std::string_view command)
    {
        auto code = buffer(*tab.editor);
        Source source(code);
        auto name = source.symbol(tab.editor->CurrentPos(), command == "definition" || command == "peek");
        auto query = command == "functions" ? Query::Symbols : command == "references" ? Query::References :
                     command == "scheme-callers" ? Query::Callers : Query::Definitions;
        if (query != Query::Symbols && name.empty()) throw std::runtime_error("Place the caret on a Scheme name.");
        auto results = search(tab.workspace, tab.file, source, name, query);
        if (query == Query::Definitions && (command == "peek" || results.empty()))
        {
            std::string hint = results.empty() ? std::string(documentation(name)) : results.front().label;
            if (!hint.empty()) { tab.editor->CallTipShow(tab.editor->CurrentPos(), hint.c_str()); return; }
        }
        if (results.empty()) throw std::runtime_error("No matching Scheme names found.");
        int index = 0;
        if (results.size() > 1 || query != Query::Definitions)
        {
            std::vector<ChoiceRow> rows;
            for (const auto& match : results)
                rows.push_back({match.label, match.file.string() + ":" + std::to_string(match.line)});
            index = chooseRow(GTK_WINDOW(frame), "Scheme", "Search names or files", "_Go", rows);
        }
        if (index >= 0) open(frame, results[index].file, results[index].line, results[index].column);
    }
    void command(std::string_view cmd)
    {
        const auto tab = context(frame);
        if (cmd == "scheme-console" && gtk_widget_get_visible(box))
        {
            gtk_widget_hide(box);
            if (tab.widget) gtk_widget_grab_focus(tab.widget);
            return;
        }
        if (cmd == "scheme-console" || cmd == "scheme-install" || cmd == "scheme-interpreter" || cmd == "scheme-input")
        {
            show(tab.workspace);
            if (cmd == "scheme-console") { gtk_widget_grab_focus(entry); return; }
            if (cmd == "scheme-interpreter") { choose(); return; }
            Request job;
            job.workspace = tab.workspace;
            if (cmd == "scheme-install") { job.action = Operation::Install; start(std::move(job)); return; }
            std::string line = gtk_entry_get_text(GTK_ENTRY(entry));
            if (line.empty()) return;
            job.source = partial + line;
            Source doc(job.source);
            if (std::any_of(doc.issues.begin(), doc.issues.end(), [](const auto& issue) { return issue.message == "Unclosed list"; }))
            {
                if (job.source.size() > 1024 * 1024) throw std::runtime_error("Expression exceeds 1 MiB.");
                partial = job.source + "\n";
                append("… " + line);
            }
            else
            {
                if (!start(std::move(job), true)) return;
                partial.clear();
            }
            gtk_entry_set_text(GTK_ENTRY(entry), "");
            return;
        }
        if (!tab.editor || !tab.scheme) throw std::runtime_error("Open a Scheme file or select Scheme in Syntax Language.");
        if (cmd == "scheme-next" || cmd == "scheme-previous" || cmd == "scheme-expand") return navigate(*tab.editor, cmd);
        if (cmd == "definition" || cmd == "references" || cmd == "peek" || cmd == "functions" || cmd == "scheme-callers")
            return lookup(tab, cmd);
        show(tab.workspace, cmd != "scheme-inline");
        if (cmd == "review")
        {
            auto text = buffer(*tab.editor);
            Source source(text);
            if (source.issues.empty()) append("No structural Scheme errors found.");
            else
            {
                std::vector<ChoiceRow> rows;
                for (auto& issue : source.issues) rows.push_back({issue.message, "Line " + std::to_string(issue.line)});
                int index = chooseRow(GTK_WINDOW(frame), "Scheme structure", "Search diagnostics", "_Go", rows);
                if (index >= 0) open(frame, tab.file, source.issues[index].line, 1);
            }
            return;
        }
        auto op = cmd == "build-project" ? Operation::Compile : cmd == "run-tests" ? Operation::Tests :
                  cmd == "scheme-inline" ? Operation::Inline : cmd == "scheme-run" ? Operation::Program : Operation::Evaluate;
        if ((op == Operation::Compile || op == Operation::Tests) && (tab.modified || tab.file.empty()))
            throw std::runtime_error("Save the Scheme file before compiling or running tests.");
        start(submission(*tab.editor, tab.workspace, tab.file, op, cmd == "scheme-document" || cmd == "scheme-run",
                         cmd == "run-test-at-caret"));
    }
};
Console* get(GtkWidget* frame)
{
    return static_cast<Console*>(g_object_get_data(G_OBJECT(frame), "scheme-console"));
}
}

const Scheme::Names* schemeNames(GtkWidget* frame)
{
    auto* self = get(frame);
    if (!self) return nullptr;
    const auto tab = self->context(frame);
    return &self->completions.get(tab.workspace, tab.file);
}

void schemeCommand(GtkWidget* frame, std::string_view cmd)
{
    auto* self = get(frame);
    if (!self) return;
    try { self->command(cmd); }
    catch (const std::exception& e) { self->show(self->context(frame).workspace); self->append(e.what()); }
}

void schemeAction(GSimpleAction* action, GVariant*, gpointer frame)
{
    schemeCommand(GTK_WIDGET(frame), g_action_get_name(G_ACTION(action)));
}

GtkWidget* withSchemeConsole(GtkWidget* frame, GtkWidget* book, SchemeContext context, SchemeOpen open)
{
    auto* panel = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    auto* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    auto* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
    auto* log = gtk_text_view_new();
    gtk_widget_set_name(log, "scheme-output");
    auto* entry = gtk_entry_new();
    auto* title = gtk_label_new("Scheme");
    auto* jump = gtk_button_new_with_label("Go to error");
    auto* stop = gtk_button_new_with_label("Stop");
    auto* self = new Console{frame, box, log, entry, title, jump, stop, context, open};
    g_object_set_data_full(G_OBJECT(frame), "scheme-console", self, +[](gpointer data) { delete static_cast<Console*>(data); });
    g_signal_connect(frame, "destroy", G_CALLBACK(+[](GtkWidget* owner, gpointer) {
        g_object_set_data(G_OBJECT(owner), "scheme-console", nullptr);
    }), nullptr);
    gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_xalign(GTK_LABEL(title), 0);
    gtk_widget_set_margin_start(title, 8);
    gtk_box_pack_start(GTK_BOX(bar), title, TRUE, TRUE, 0);
    auto add = [&](GtkWidget* button, void (*callback)(GtkButton*, gpointer)) {
        gtk_button_set_relief(GTK_BUTTON(button), GTK_RELIEF_NONE);
        gtk_box_pack_start(GTK_BOX(bar), button, FALSE, FALSE, 0);
        g_signal_connect(button, "clicked", G_CALLBACK(callback), self);
    };
    add(jump, [](GtkButton*, gpointer data) {
        auto* self = static_cast<Console*>(data);
        self->open(self->frame, self->last.file, self->last.line, self->last.column);
    });
    add(gtk_button_new_with_label("Run"), [](GtkButton*, gpointer data) {
        schemeCommand(static_cast<Console*>(data)->frame, "scheme-run");
    });
    add(stop, [](GtkButton*, gpointer data) { static_cast<Console*>(data)->runtime.cancel(); });
    add(gtk_button_new_with_label("Reset"), [](GtkButton*, gpointer data) {
        auto& self = *static_cast<Console*>(data);
        self.runtime.reset(self.workspace);
        self.partial.clear();
        self.append("Session reset.");
    });
    add(gtk_button_new_with_label("Clear"), [](GtkButton*, gpointer data) {
        auto& self = *static_cast<Console*>(data);
        gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(self.log)), "", 0);
        gtk_widget_hide(self.jump);
    });
    auto* close = gtk_button_new_with_label("×");
    gtk_widget_set_tooltip_text(close, "Hide Scheme console");
    add(close, [](GtkButton*, gpointer data) {
        schemeCommand(static_cast<Console*>(data)->frame, "scheme-console");
    });
    gtk_widget_set_sensitive(stop, FALSE);
    gtk_widget_set_tooltip_text(stop, "Interrupt the current Scheme operation");
    gtk_text_view_set_editable(GTK_TEXT_VIEW(log), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(log), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(log), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(log), 8);
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "Evaluate Scheme  ·  Enter to submit");
    g_signal_connect(entry, "activate", G_CALLBACK(+[](GtkEntry*, gpointer data) {
        schemeCommand(GTK_WIDGET(data), "scheme-input");
    }), frame);
    auto* scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_container_add(GTK_CONTAINER(scroll), log);
    gtk_box_pack_start(GTK_BOX(box), bar, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), scroll, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(box), entry, FALSE, FALSE, 0);
    gtk_widget_set_size_request(box, -1, 185);
    gtk_widget_show_all(box);
    gtk_widget_hide(jump);
    gtk_widget_set_no_show_all(jump, TRUE);
    gtk_widget_hide(box);
    gtk_widget_set_no_show_all(box, TRUE);
    gtk_paned_pack1(GTK_PANED(panel), book, TRUE, TRUE);
    gtk_paned_pack2(GTK_PANED(panel), box, FALSE, TRUE);
    return panel;
}
