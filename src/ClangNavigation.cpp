#include "stdafx.h"
#include "ClangProtocol.h"
#include "ClangNavigation.h"
#include "PathUtils.h"
#include "UnicodeUtils.h"
#include <filesystem>
#include <sstream>
#include <thread>
#include <utility>
#include <mutex>
#include <condition_variable>
#include <map>
#include <chrono>
#include <fcntl.h>
#include <io.h>
#undef GetObject
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include "OnOutOfScope.h"
#pragma comment(lib, "windowsapp.lib")

namespace fs = std::filesystem;
using namespace winrt::Windows::Data::Json;
using winrt::Windows::Foundation::Uri;

namespace
{
struct Handle
{
    HANDLE value{};
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};

JsonObject Object(std::initializer_list<std::pair<winrt::hstring, IJsonValue>> fields)
{
    JsonObject result;
    for (const auto& field : fields)
        result.Insert(field.first, field.second);
    return result;
}

winrt::hstring FileUri(const std::wstring& path)
{
    // UrlCreateFromPath leaves literal # and % ambiguous in some paths.
    auto name = fs::path(path).generic_wstring();
    std::wstring uri = name.starts_with(L"//") ? L"file:" : L"file:///";
    for (size_t pos = 0; pos < name.size();)
    {
        if (name[pos] == L'/' || (pos == 1 && name[pos] == L':'))
            uri += name[pos++];
        else
        {
            auto end = name.find(L'/', pos);
            if (end == std::wstring::npos) end = name.size();
            if (pos == 0 && name.size() > 1 && name[1] == L':') end = 1;
            uri += Uri::EscapeComponent(name.substr(pos, end - pos));
            pos = end;
        }
    }
    return winrt::hstring(uri);
}

fs::path Executable(LanguageServer::Tool tool)
{
    auto bundled = fs::path(CPathUtils::GetModulePath()).parent_path() / L"clangd/bin/clangd.exe";
    if (tool == LanguageServer::Tool::Clangd && fs::is_regular_file(bundled)) return bundled;
    const auto name = std::string(LanguageServer::executable(tool));
    // Search only explicit absolute PATH entries, never the open project's directory.
    std::wstring paths(GetEnvironmentVariableW(L"PATH", nullptr, 0), L'\0');
    paths.resize(GetEnvironmentVariableW(L"PATH", paths.data(), static_cast<DWORD>(paths.size())));
    std::wistringstream stream(paths);
    std::wstring entry;
    while (std::getline(stream, entry, L';'))
    {
        if (entry.size() >= 2 && entry.front() == L'"' && entry.back() == L'"')
            entry = entry.substr(1, entry.size() - 2);
        fs::path candidate = fs::path(entry) / (name + ".exe");
        std::error_code error;
        if (candidate.is_absolute() && fs::is_regular_file(candidate, error)) return candidate;
    }
    if (tool == LanguageServer::Tool::Clangd)
        throw std::runtime_error("Install clangd on PATH or extract it under RevPad's clangd folder.");
    throw std::runtime_error("Install " + name + " on PATH for symbol navigation.");
}
}

struct ClangNavigation::Server
{
    LanguageServer::Tool tool = LanguageServer::Tool::Clangd;
    std::wstring root;
    Handle process, input;
    std::thread reader;
    std::mutex mutex;
    std::condition_variable ready;
    std::map<int, std::wstring> replies;
    bool closed = false;
    LanguageServer::Startup startup;
    int serial = 0;
    std::map<std::wstring, std::string> buffers;

    ~Server()
    {
        if (process.value) TerminateProcess(process.value, 0);
        if (reader.joinable()) reader.join();
    }

    void Start(const std::wstring& workspace, LanguageServer::Tool selected)
    {
        root = workspace;
        tool = selected;
        auto exe = Executable(tool);
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        Handle childInput, childOutput, output, errors;
        if (!CreatePipe(&childInput.value, &input.value, &sa, 0) ||
            !CreatePipe(&output.value, &childOutput.value, &sa, 0) ||
            !SetHandleInformation(input.value, HANDLE_FLAG_INHERIT, 0) ||
            !SetHandleInformation(output.value, HANDLE_FLAG_INHERIT, 0))
            throw std::runtime_error("Could not create language server pipes.");
        errors.value = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof(si);
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdInput = childInput.value;
        si.StartupInfo.hStdOutput = childOutput.value;
        si.StartupInfo.hStdError = errors.value;
        SIZE_T bytes{};
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        std::vector<char> storage(bytes);
        si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &bytes))
            throw std::runtime_error("Could not initialize language server process attributes.");
        HANDLE inherited[]{childInput.value, childOutput.value, errors.value};
        PROCESS_INFORMATION pi{};
        std::wstring command = L"\"" + exe.wstring() + L"\"";
        if (tool == LanguageServer::Tool::Clangd) command += L" --background-index --log=error";
        bool started = UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited, sizeof(inherited), nullptr, nullptr) &&
            CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW,
                           nullptr, workspace.c_str(), &si.StartupInfo, &pi);
        DeleteProcThreadAttributeList(si.lpAttributeList);
        if (!started) throw std::runtime_error(std::string("Could not launch ") + LanguageServer::executable(tool));
        process.value = pi.hProcess;
        CloseHandle(pi.hThread);
        reader = std::thread([this, pipe = output.value] { Read(pipe); });
        output.value = nullptr;
    }

    void Read(HANDLE pipe)
    {
        int fd = _open_osfhandle(reinterpret_cast<intptr_t>(pipe), _O_BINARY | _O_RDONLY);
        FILE* file = fd >= 0 ? _fdopen(fd, "rb") : nullptr;
        try
        {
            winrt::init_apartment();
            OnOutOfScope(winrt::uninit_apartment());
            auto readLine = [&](std::string& line) {
                char header[256];
                if (!file || !fgets(header, sizeof(header), file))
                    return false;
                line = header;
                if (!line.ends_with("\r\n"))
                    return false;
                line.resize(line.size() - 2);
                return true;
            };
            while (auto size = ClangProtocol::contentLength(readLine))
            {
                std::string body(*size, '\0');
                if (fread(body.data(), 1, *size, file) != *size) break;
                auto wide = CUnicodeUtils::StdGetUnicode(body);
                auto message = JsonObject::Parse(wide);
                if (message.GetNamedString(L"method", L"") == L"experimental/serverStatus")
                {
                    std::lock_guard lock(mutex);
                    startup.status(message.GetNamedObject(L"params").GetNamedBoolean(L"quiescent", false));
                    ready.notify_all();
                }
                if (message.HasKey(L"id") && !message.HasKey(L"method"))
                {
                    std::lock_guard lock(mutex);
                    auto id = ClangProtocol::integer(message.GetNamedNumber(L"id"));
                    if (!id) break;
                    replies.emplace(*id, std::move(wide));
                    ready.notify_all();
                }
            }
        }
        catch (...) { /* Report a closed transport to the waiting request. */ }
        if (file) fclose(file);
        else if (fd >= 0) _close(fd);
        else CloseHandle(pipe);
        std::lock_guard lock(mutex);
        closed = true;
        ready.notify_all();
    }

    void Send(const wchar_t* method, JsonObject params, int id = 0)
    {
        auto msg = Object({{L"jsonrpc", JsonValue::CreateStringValue(L"2.0")}, {L"method", JsonValue::CreateStringValue(method)}, {L"params", params}});
        if (id) msg.Insert(L"id", JsonValue::CreateNumberValue(id));
        auto body = winrt::to_string(msg.Stringify());
        auto frame = "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
        DWORD written{};
        if (!WriteFile(input.value, frame.data(), static_cast<DWORD>(frame.size()), &written, nullptr) || written != frame.size())
            throw std::runtime_error(std::string(LanguageServer::executable(tool)) + " disconnected.");
    }

    IJsonValue Request(const wchar_t* method, JsonObject params)
    {
        int id = ++serial;
        Send(method, params, id);
        std::unique_lock lock(mutex);
        if (!ready.wait_for(lock, ClangProtocol::requestTimeout, [&] { return closed || replies.contains(id); }) || !replies.contains(id))
            throw std::runtime_error(std::string(LanguageServer::executable(tool)) + " did not respond.");
        auto message = JsonObject::Parse(replies.extract(id).mapped());
        if (message.HasKey(L"error"))
            throw std::runtime_error(winrt::to_string(message.GetNamedObject(L"error").GetNamedString(L"message")));
        return message.GetNamedValue(L"result");
    }
};

ClangNavigation::ClangNavigation() = default;
ClangNavigation::~ClangNavigation() = default;

std::vector<ClangLocation> ClangNavigation::Lookup(const std::wstring& workspace, const std::vector<ClangDocument>& documents,
                                                   int line, int column, bool references,
                                                   std::chrono::milliseconds loadingLimit)
{
    if (documents.empty()) return {};
    winrt::init_apartment();
    OnOutOfScope(winrt::uninit_apartment());
    try
    {
        const auto tool = LanguageServer::tool(documents.front().path);
        if (!m_server || m_server->root != workspace || m_server->tool != tool)
        {
            m_server = std::make_unique<Server>();
            m_server->Start(workspace, tool);
            auto rootUri = JsonValue::CreateStringValue(FileUri(workspace));
            JsonArray folders;
            folders.Append(Object({{L"uri", rootUri}, {L"name", JsonValue::CreateStringValue(L"RevPad")}}));
            auto initialization = Object({{L"processId", JsonValue::CreateNumberValue(GetCurrentProcessId())},
                {L"rootUri", rootUri}, {L"capabilities", JsonObject()}, {L"workspaceFolders", folders}});
            if (tool == LanguageServer::Tool::RustAnalyzer)
            {
                initialization.GetNamedObject(L"capabilities").Insert(L"experimental",
                    Object({{L"serverStatusNotification", JsonValue::CreateBooleanValue(true)}}));
                auto disabled = Object({{L"enable", JsonValue::CreateBooleanValue(false)}});
                initialization.Insert(L"initializationOptions", Object({
                    {L"cargo", Object({{L"buildScripts", disabled}})}, {L"procMacro", disabled},
                    {L"checkOnSave", JsonValue::CreateBooleanValue(false)}}));
            }
            m_server->Request(L"initialize", initialization);
            m_server->Send(L"initialized", JsonObject());
        }
        auto& server = *m_server;
        std::map<std::wstring, std::string> current;
        for (const auto& doc : documents)
        {
            auto uri = JsonValue::CreateStringValue(FileUri(doc.path));
            auto previous = server.buffers.find(doc.path);
            if (previous == server.buffers.end() || previous->second != doc.text)
            {
                auto document = Object({{L"uri", uri}, {L"version", JsonValue::CreateNumberValue(++server.serial)}});
                auto text = JsonValue::CreateStringValue(winrt::to_hstring(doc.text));
                if (previous == server.buffers.end())
                {
                    document.Insert(L"languageId", JsonValue::CreateStringValue(winrt::to_hstring(
                        std::string_view(LanguageServer::languageId(tool, fs::path(doc.path).extension() == L".c")))));
                    document.Insert(L"text", text);
                    server.Send(L"textDocument/didOpen", Object({{L"textDocument", document}}));
                }
                else
                {
                    JsonArray changes;
                    changes.Append(Object({{L"text", text}}));
                    server.Send(L"textDocument/didChange", Object({{L"textDocument", document}, {L"contentChanges", changes}}));
                }
            }
            current.emplace(doc.path, doc.text);
        }
        for (const auto& [path, content] : server.buffers)
            if (!current.contains(path))
                server.Send(L"textDocument/didClose", Object({{L"textDocument", Object({{L"uri", JsonValue::CreateStringValue(FileUri(path))}})}}));
        server.buffers.swap(current);
        auto params = Object({{L"textDocument", Object({{L"uri", JsonValue::CreateStringValue(FileUri(documents.front().path))}})},
            {L"position", Object({{L"line", JsonValue::CreateNumberValue(line)}, {L"character", JsonValue::CreateNumberValue(column)}})}});
        if (references) params.Insert(L"context", Object({{L"includeDeclaration", JsonValue::CreateBooleanValue(true)}}));
        const auto* method = references ? L"textDocument/references" : L"textDocument/definition";
        auto request = [&] { return server.Request(method, params); };
        auto empty = [](const IJsonValue& value) {
            return value.ValueType() == JsonValueType::Null || (value.ValueType() == JsonValueType::Array && !value.GetArray().Size());
        };
        auto result = tool == LanguageServer::Tool::RustAnalyzer ?
            server.startup.lookup(server.mutex, server.ready, server.closed, loadingLimit, request, empty) : request();
        std::vector<ClangLocation> locations;
        auto add = [&](JsonObject location) {
            const bool link = location.HasKey(L"targetUri");
            Uri uri(location.GetNamedString(link ? L"targetUri" : L"uri"));
            if (uri.SchemeName() != L"file") return;
            std::wstring path(Uri::UnescapeComponent(uri.Path()));
            if (!uri.Host().empty()) path = L"//" + std::wstring(uri.Host()) + path;
            else if (path.size() > 2 && path[0] == L'/' && path[2] == L':') path.erase(0, 1);
            auto pos = location.GetNamedObject(link ? L"targetSelectionRange" : L"range").GetNamedObject(L"start");
            const auto row = ClangProtocol::integer(pos.GetNamedNumber(L"line"));
            const auto col = ClangProtocol::integer(pos.GetNamedNumber(L"character"));
            if (row && col) locations.push_back({ClangProtocol::matchDrive(fs::path(path).make_preferred().wstring(), workspace), *row, *col});
        };
        if (result.ValueType() == JsonValueType::Object) add(result.GetObject());
        if (result.ValueType() == JsonValueType::Array)
            for (auto item : result.GetArray()) add(item.GetObject());
        return locations;
    }
    catch (const LanguageServer::StillLoading&) { throw; }
    catch (...) { m_server.reset(); throw; }
}
