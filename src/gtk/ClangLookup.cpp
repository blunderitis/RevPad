#include "ClangLookup.h"

#include <json-c/json.h>
#include "../ClangProtocol.h"
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>
#include <unistd.h>

namespace
{
struct JsonDelete { void operator()(json_object* value) const { json_object_put(value); } };
using Json = std::unique_ptr<json_object, JsonDelete>;
using Fields = std::initializer_list<std::pair<const char*, json_object*>>;

json_object* object(Fields fields)
{
    auto* value = json_object_new_object();
    for (auto [key, member] : fields)
        json_object_object_add(value, key, member);
    return value;
}

json_object* string(const std::string& value)
{
    return json_object_new_string_len(value.data(), value.size());
}

json_object* field(json_object* value, const char* key)
{
    if (!json_object_is_type(value, json_type_object)) return nullptr;
    json_object* member = nullptr;
    json_object_object_get_ex(value, key, &member);
    return member;
}

std::runtime_error failure(GError* error)
{
    std::runtime_error exception(error ? error->message : "Language server disconnected.");
    g_clear_error(&error);
    return exception;
}

class Server
{
public:
    const LanguageServer::Tool tool;
    Server(const std::string& directory, LanguageServer::Tool selected) : tool(selected)
    {
        GError* error = nullptr;
        auto* launcher = g_subprocess_launcher_new(static_cast<GSubprocessFlags>(
            G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE));
        g_subprocess_launcher_set_cwd(launcher, directory.c_str());
        const auto* name = LanguageServer::executable(tool);
        if (tool == LanguageServer::Tool::Clangd)
            process = g_subprocess_launcher_spawn(launcher, &error, name, "--background-index", "--log=error", nullptr);
        else
            process = g_subprocess_launcher_spawn(launcher, &error, name, nullptr);
        g_object_unref(launcher);
        if (!process)
        {
            if (g_error_matches(error, G_SPAWN_ERROR, G_SPAWN_ERROR_NOENT))
            {
                g_clear_error(&error);
                throw std::runtime_error(std::string("Install ") + name + " on PATH for symbol navigation.");
            }
            throw failure(error);
        }
        try
        {
            reader = std::thread([this] {
                try { read(); }
                catch (...) { /* Wake the waiting request as for a disconnected pipe. */ }
                std::lock_guard lock(mutex);
                closed = true;
                ready.notify_all();
            });
        }
        catch (...)
        {
            stop();
            g_object_unref(process);
            throw;
        }
    }

    ~Server()
    {
        stop();
        reader.join();
        g_object_unref(process);
    }

    void stop()
    {
        g_cancellable_cancel(io.get());
        g_subprocess_force_exit(process);
    }

    void initialize(const std::string& root)
    {
        auto* uri = g_filename_to_uri(root.c_str(), nullptr, nullptr);
        Json params(object({{"processId", json_object_new_int(getpid())}, {"rootUri", json_object_new_string(uri)},
                            {"capabilities", object({})}}));
        auto* folders = json_object_new_array();
        json_object_array_add(folders, object({{"uri", json_object_new_string(uri)}, {"name", string("RevPad")}}));
        json_object_object_add(params.get(), "workspaceFolders", folders);
        if (tool == LanguageServer::Tool::RustAnalyzer)
        {
            json_object_object_add(field(params.get(), "capabilities"), "experimental",
                                   object({{"serverStatusNotification", json_object_new_boolean(true)}}));
            auto* options = object({{"cargo", object({{"buildScripts", object({{"enable", json_object_new_boolean(false)}})}})},
                                    {"procMacro", object({{"enable", json_object_new_boolean(false)}})},
                                    {"checkOnSave", json_object_new_boolean(false)}});
            json_object_object_add(params.get(), "initializationOptions", options);
        }
        g_free(uri);
        request("initialize", params.release());
        send("initialized", object({}));
    }

    std::vector<SourceLocation> lookup(std::vector<SourceBuffer>& docs, int line, int column, LookupKind kind,
                                       std::chrono::milliseconds loadingLimit)
    {
        if (docs.empty()) return {};
        std::map<std::string,std::string> current;
        for (auto& doc : docs)
        {
            auto previous = buffers.find(doc.uri);
            if (previous == buffers.end() || previous->second != doc.text)
            {
                auto* item = object({{"uri", string(doc.uri)}, {"version", json_object_new_int(++version)}});
                if (previous == buffers.end())
                {
                    json_object_object_add(item, "languageId", json_object_new_string(LanguageServer::languageId(tool, doc.uri.ends_with(".c"))));
                    json_object_object_add(item, "text", string(doc.text));
                    send("textDocument/didOpen", object({{"textDocument", item}}));
                }
                else
                {
                    auto* changes = json_object_new_array();
                    json_object_array_add(changes, object({{"text", string(doc.text)}}));
                    send("textDocument/didChange", object({{"textDocument", item}, {"contentChanges", changes}}));
                }
            }
            current.emplace(doc.uri, std::move(doc.text));
        }
        for (const auto& [uri, text] : buffers)
            if (!current.contains(uri))
                send("textDocument/didClose", object({{"textDocument", object({{"uri", string(uri)}})}}));
        buffers.swap(current);
        if (kind == LookupKind::CorrespondingFile)
        {
            auto reply = request("textDocument/switchSourceHeader", object({{"uri", string(docs.front().uri)}}));
            auto* result = field(reply.get(), "result");
            if (json_object_is_type(result, json_type_string) && g_str_has_prefix(json_object_get_string(result), "file:"))
                return {{json_object_get_string(result), 0, 0}};
            return {};
        }
        auto* params = object({{"textDocument", object({{"uri", string(docs.front().uri)}})},
            {"position", object({{"line", json_object_new_int(line)}, {"character", json_object_new_int(column)}})}});
        if (kind == LookupKind::References)
            json_object_object_add(params, "context", object({{"includeDeclaration", json_object_new_boolean(true)}}));
        const auto* method = kind == LookupKind::References ? "textDocument/references" : "textDocument/definition";
        Json arguments(params);
        auto ask = [&] { return request(method, json_object_get(arguments.get())); };
        auto empty = [](const Json& reply) {
            auto* result = field(reply.get(), "result");
            return !result || (json_object_is_type(result, json_type_array) && !json_object_array_length(result));
        };
        auto reply = tool == LanguageServer::Tool::RustAnalyzer ?
            startup.lookup(mutex, ready, closed, loadingLimit, ask, empty) : ask();
        auto* result = field(reply.get(), "result");
        std::vector<SourceLocation> locations;
        auto add = [&](json_object* location) {
            auto* uri = field(location, "uri");
            auto* pos = field(field(location, "range"), "start");
            if (!uri)
            {
                uri = field(location, "targetUri");
                pos = field(field(location, "targetSelectionRange"), "start");
            }
            auto* row = field(pos, "line");
            auto* col = field(pos, "character");
            if (!json_object_is_type(uri, json_type_string) || !g_str_has_prefix(json_object_get_string(uri), "file:") ||
                !json_object_is_type(row, json_type_int) || !json_object_is_type(col, json_type_int))
                return;
            auto line = ClangProtocol::integer(json_object_get_double(row));
            auto column = ClangProtocol::integer(json_object_get_double(col));
            if (line && column)
                locations.push_back({json_object_get_string(uri), *line, *column});
        };
        if (json_object_is_type(result, json_type_array))
            for (size_t i = 0; i < json_object_array_length(result); ++i)
                add(json_object_array_get_idx(result, i));
        else if (result)
            add(result);
        return locations;
    }

private:
    GSubprocess* process{};
    std::unique_ptr<GCancellable, decltype(&g_object_unref)> io{g_cancellable_new(), g_object_unref};
    std::thread reader;
    std::mutex mutex;
    std::condition_variable ready;
    std::map<int, Json> replies;
    std::map<std::string,std::string> buffers;
    int serial = 0, version = 0;
    bool closed = false;
    LanguageServer::Startup startup;

    void send(const char* method, json_object* params, int id = 0)
    {
        Json message(object({{"jsonrpc", json_object_new_string("2.0")}, {"method", json_object_new_string(method)},
                             {"params", params}}));
        if (id)
            json_object_object_add(message.get(), "id", json_object_new_int(id));
        std::string body = json_object_to_json_string_ext(message.get(), JSON_C_TO_STRING_PLAIN);
        std::string frame = "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
        GError* error = nullptr;
        if (!g_output_stream_write_all(g_subprocess_get_stdin_pipe(process), frame.data(), frame.size(),
                                       nullptr, nullptr, &error))
            throw failure(error);
    }

    Json request(const char* method, json_object* params)
    {
        int id = ++serial;
        send(method, params, id);
        std::unique_lock lock(mutex);
        if (!ready.wait_for(lock, ClangProtocol::requestTimeout, [&] { return closed || replies.contains(id); }))
            throw std::runtime_error(std::string(LanguageServer::executable(tool)) + " did not respond within 30 seconds.");
        if (!replies.contains(id))
            throw std::runtime_error("Language server disconnected.");
        auto reply = std::move(replies.extract(id).mapped());
        if (auto* error = field(reply.get(), "error"))
        {
            auto* message = field(error, "message");
            throw std::runtime_error(message ? json_object_get_string(message) : "Language server returned an error.");
        }
        return reply;
    }

    void read()
    {
        std::unique_ptr<GDataInputStream, decltype(&g_object_unref)> stream(
            g_data_input_stream_new(g_subprocess_get_stdout_pipe(process)), g_object_unref);
        g_data_input_stream_set_newline_type(stream.get(), G_DATA_STREAM_NEWLINE_TYPE_CR_LF);
        auto readLine = [&](std::string& line) {
            gsize size;
            std::unique_ptr<gchar, decltype(&g_free)> header(
                g_data_input_stream_read_line(stream.get(), &size, io.get(), nullptr), g_free);
            if (!header)
                return false;
            line.assign(header.get(), size);
            return true;
        };
        while (auto length = ClangProtocol::contentLength(readLine))
        {
            std::string body(*length, '\0');
            gsize got = 0;
            if (!g_input_stream_read_all(G_INPUT_STREAM(stream.get()), body.data(), *length, &got, io.get(), nullptr) || got != *length)
                break;
            Json message(json_tokener_parse(body.c_str()));
            if (!message)
                break;
            if (auto* method = field(message.get(), "method"); json_object_is_type(method, json_type_string) &&
                g_str_equal(json_object_get_string(method), "experimental/serverStatus"))
            {
                std::lock_guard lock(mutex);
                startup.status(json_object_get_boolean(field(field(message.get(), "params"), "quiescent")));
                ready.notify_all();
            }
            if (auto* id = field(message.get(), "id"); json_object_is_type(id, json_type_int) && !field(message.get(), "method"))
            {
                std::lock_guard lock(mutex);
                replies.emplace(json_object_get_int(id), std::move(message));
                ready.notify_all();
            }
        }
    }
};

struct Job
{
    std::string root;
    std::vector<SourceBuffer> buffers;
    int line, character;
    LookupKind kind;
    std::vector<SourceLocation> locations;
    std::string error;
    bool loading = false;
};

bool choose(GtkWindow* parent, const std::vector<SourceLocation>& locations, SourceLocation& chosen)
{
    auto* dialog = gtk_dialog_new_with_buttons("Symbol Locations", parent, GTK_DIALOG_MODAL,
        "_Cancel", GTK_RESPONSE_CANCEL, "_Open", GTK_RESPONSE_ACCEPT, nullptr);
    auto* store = gtk_list_store_new(3, G_TYPE_STRING, G_TYPE_INT, G_TYPE_INT);
    for (const auto& location : locations)
    {
        auto* file = g_file_new_for_uri(location.uri.c_str());
        auto* path = g_file_get_parse_name(file);
        gtk_list_store_insert_with_values(store, nullptr, -1, 0, path, 1, location.line + 1,
            2, location.character + 1, -1);
        g_free(path);
        g_object_unref(file);
    }
    auto* list = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store));
    g_object_unref(store);
    const char* labels[] = {"File", "Line", "Column"};
    for (int i = 0; i < 3; ++i)
        gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(list), -1, labels[i],
            gtk_cell_renderer_text_new(), "text", i, nullptr);
    auto* scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_container_add(GTK_CONTAINER(scroll), list);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), scroll, TRUE, TRUE, 0);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 720, 340);
    g_signal_connect(list, "row-activated", G_CALLBACK(+[](GtkTreeView*, GtkTreePath*, GtkTreeViewColumn*, gpointer d) {
        gtk_dialog_response(GTK_DIALOG(d), GTK_RESPONSE_ACCEPT);
    }), dialog);
    gtk_widget_show_all(dialog);
    bool selected = false;
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT)
    {
        GtkTreeIter iter;
        if (gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(list)), nullptr, &iter))
        {
            auto* path = gtk_tree_model_get_path(GTK_TREE_MODEL(store), &iter);
            chosen = locations[gtk_tree_path_get_indices(path)[0]];
            gtk_tree_path_free(path);
            selected = true;
        }
    }
    gtk_widget_destroy(dialog);
    return selected;
}
}

struct ClangLookup::State
{
    explicit State(std::chrono::milliseconds limit) : loadingLimit(limit) {}
    const std::chrono::milliseconds loadingLimit;
    std::mutex mutex;
    std::unique_ptr<Server> server;
    std::string root;

    void run(Job& job, GCancellable* cancel)
    {
        std::lock_guard lock(mutex);
        if (g_cancellable_is_cancelled(cancel))
            return;
        gulong connection = 0;
        try
        {
            const auto selected = LanguageServer::tool(job.buffers.front().uri);
            bool fresh = !server || root != job.root || server->tool != selected;
            if (fresh)
            {
                server = std::make_unique<Server>(job.root, selected);
                root = job.root;
            }
            connection = g_cancellable_connect(cancel, G_CALLBACK(+[](GCancellable*, gpointer data) {
                static_cast<Server*>(data)->stop();
            }), server.get(), nullptr);
            if (fresh)
                server->initialize(root);
            job.locations = server->lookup(job.buffers, job.line, job.character, job.kind, loadingLimit);
        }
        catch (const LanguageServer::StillLoading& error)
        {
            job.error = error.what();
            job.loading = true;
        }
        catch (const std::exception& error)
        {
            job.error = error.what();
        }
        if (connection)
            g_cancellable_disconnect(cancel, connection);
        if ((!job.error.empty() && !job.loading) || g_cancellable_is_cancelled(cancel))
            server.reset();
    }
};

ClangLookup::ClangLookup(std::chrono::milliseconds loadingLimit) : state(std::make_shared<State>(loadingLimit)) {}
ClangLookup::~ClangLookup() = default;

bool ClangLookup::lookup(GtkWindow* parent, const std::string& root, std::vector<SourceBuffer> buffers,
                         int line, int character, LookupKind kind, SourceLocation& destination)
{
    if (buffers.empty()) return false;
    const auto selected = LanguageServer::tool(buffers.front().uri);
    if (kind == LookupKind::CorrespondingFile && selected != LanguageServer::Tool::Clangd)
    {
        auto* message = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, GTK_MESSAGE_INFO, GTK_BUTTONS_CLOSE,
            "Corresponding File is available for C and C++ source and header files.");
        gtk_dialog_run(GTK_DIALOG(message));
        gtk_widget_destroy(message);
        return false;
    }
    auto* dialog = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, GTK_MESSAGE_INFO, GTK_BUTTONS_CANCEL,
        "Finding %s with %s…", kind == LookupKind::CorrespondingFile ? "the corresponding file" :
        kind == LookupKind::References ? "references" : "the definition", LanguageServer::executable(selected));
    auto* cancel = g_cancellable_new();
    struct Request { std::shared_ptr<State> state; Job job; };
    auto request = std::make_shared<Request>(Request{state, {root, std::move(buffers), line, character, kind, {}, {}, false}});
    auto* task = g_task_new(dialog, cancel, +[](GObject* object, GAsyncResult* result, gpointer) {
        if (!g_cancellable_is_cancelled(g_task_get_cancellable(G_TASK(result))))
            gtk_dialog_response(GTK_DIALOG(object), GTK_RESPONSE_OK);
    }, nullptr);
    g_task_set_task_data(task, new std::shared_ptr<Request>(request),
        [](gpointer data) { delete static_cast<std::shared_ptr<Request>*>(data); });
    g_task_run_in_thread(task, +[](GTask* task, gpointer, gpointer data, GCancellable* cancel) {
        auto request = *static_cast<std::shared_ptr<Request>*>(data);
        request->state->run(request->job, cancel);
        g_task_return_boolean(task, TRUE);
    });
    g_object_unref(task);
    auto response = gtk_dialog_run(GTK_DIALOG(dialog));
    if (response != GTK_RESPONSE_OK)
        g_cancellable_cancel(cancel);
    gtk_widget_destroy(dialog);
    g_object_unref(cancel);
    if (response != GTK_RESPONSE_OK)
        return false;
    auto& job = request->job;
    if (!job.error.empty() || job.locations.empty())
    {
        const char* emptyMessage = kind == LookupKind::CorrespondingFile ? "No corresponding source or header found." : "No symbol locations found.";
        auto* info = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, job.error.empty() || job.loading ? GTK_MESSAGE_INFO : GTK_MESSAGE_ERROR,
            GTK_BUTTONS_CLOSE, "%s", job.error.empty() ? emptyMessage : job.error.c_str());
        gtk_dialog_run(GTK_DIALOG(info));
        gtk_widget_destroy(info);
        return false;
    }
    if (job.locations.size() > 1)
        return choose(parent, job.locations, destination);
    destination = job.locations.front();
    return true;
}
