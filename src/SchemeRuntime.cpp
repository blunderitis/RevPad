#include "SchemeRuntime.h"
#include "Review/ScannerPlatform.h"
#include <algorithm>
#include <charconv>
#include <fstream>
#include <sstream>
#include <stdexcept>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <gio/gio.h>
#endif

namespace Scheme
{
using ReviewPlatform::pathFromUtf8;
std::string utf8(const fs::path& path)
{
    const auto value = path.u8string();
    return {value.begin(), value.end()};
}

namespace
{
constexpr size_t limit = 1024 * 1024;
constexpr auto protocol = "PSCM1";
constexpr auto release = "editor-v1";
#ifdef _WIN32
constexpr auto evaluatorName = "pscm-eval.exe";
constexpr auto compilerName = "pscm.exe";
#else
constexpr auto evaluatorName = "pscm-eval";
constexpr auto compilerName = "pscm";
#endif
#include "SchemePackages.h"

bool regular(const fs::path& file)
{
    std::error_code ec;
    return !file.empty() && fs::is_regular_file(file, ec);
}

std::string read(const fs::path& file, size_t max)
{
    auto bytes = fs::file_size(file);
    if (bytes > max) throw std::runtime_error("File is too large: " + utf8(file));
    std::string data(static_cast<size_t>(bytes), '\0');
    if (!std::ifstream(file, std::ios::binary).read(data.data(), static_cast<std::streamsize>(bytes)))
        throw std::runtime_error("Cannot read " + utf8(file));
    return data;
}

void locate(Response& result, const fs::path& cwd)
{
    // Do not interpret text printed by a Scheme program as a diagnostic.
    std::string_view text(result.error);
    if (text.starts_with("<console>:")) return;
    for (auto pos = text.find(':'); pos != text.npos; pos = text.find(':', pos + 1))
    {
        const auto* end = text.data() + text.size();
        int line = 0, col = 0;
        auto a = std::from_chars(text.data() + pos + 1, end, line);
        if (a.ec != std::errc{} || a.ptr == end || *a.ptr != ':' || line <= 0) continue;
        auto b = std::from_chars(a.ptr + 1, end, col);
        if (b.ec != std::errc{} || b.ptr == end || *b.ptr != ':' || col <= 0) continue;
        auto path = cwd / pathFromUtf8(text.substr(0, pos));
        if (regular(path) || path == result.file) result.file = path;
        result.line = line;
        result.column = col;
        return;
    }
}

fs::path utility(const char* tool)
{
#ifdef _WIN32
    wchar_t system[MAX_PATH + 1]{};
    const auto count = GetSystemDirectoryW(system, MAX_PATH + 1);
    if (count && count <= MAX_PATH)
    {
        auto path = fs::path(system) / (std::string(tool) + ".exe");
        if (regular(path)) return path;
    }
#endif
    return ReviewPlatform::findTool(tool);
}
}

// A single worker owns the pipes. Cancellation terminates the child to unblock
// either a read or a write, including during the initial protocol handshake.
class Process
{
#ifdef _WIN32
    struct Handle
    {
        HANDLE value = nullptr;
        ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    } process, input, output;
#else
    GSubprocess* process = nullptr;
#endif
    void write(std::string_view bytes)
    {
#ifdef _WIN32
        while (!bytes.empty())
        {
            DWORD written = 0;
            if (!WriteFile(input.value, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) || !written)
                throw std::runtime_error("Scheme input pipe closed");
            bytes.remove_prefix(written);
        }
#else
        if (!g_output_stream_write_all(g_subprocess_get_stdin_pipe(process), bytes.data(), bytes.size(), nullptr, nullptr, nullptr))
            throw std::runtime_error("Scheme input pipe closed");
#endif
    }
    std::string receive(size_t length)
    {
        std::string data(length, '\0');
        size_t used = 0;
        while (used < length)
        {
#ifdef _WIN32
            DWORD count = 0;
            if (!ReadFile(output.value, data.data() + used, static_cast<DWORD>(length - used), &count, nullptr)) count = 0;
#else
            auto count = g_input_stream_read(g_subprocess_get_stdout_pipe(process), data.data() + used,
                                             length - used, nullptr, nullptr);
#endif
            if (count <= 0) throw std::runtime_error("Plague Scheme stopped. Use a pscm-eval build with --editor support.");
            used += static_cast<size_t>(count);
        }
        return data;
    }
    std::string header()
    {
        std::string line;
        while (line.size() < 80)
        {
            auto c = receive(1)[0];
            if (c == '\n') return line;
            line += c;
        }
        throw std::runtime_error("Invalid Scheme response");
    }
public:
    bool ready = false;
    Process(const fs::path& exe, const fs::path& cwd)
    {
#ifdef _WIN32
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        Handle childIn, childOut, silent;
        silent.value = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
        if (silent.value == INVALID_HANDLE_VALUE ||
            !CreatePipe(&childIn.value, &input.value, &sa, 0) || !CreatePipe(&output.value, &childOut.value, &sa, 0) ||
            !SetHandleInformation(input.value, HANDLE_FLAG_INHERIT, 0) ||
            !SetHandleInformation(output.value, HANDLE_FLAG_INHERIT, 0))
            throw std::runtime_error("Cannot create Scheme pipes");
        STARTUPINFOW si{sizeof(si)};
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = childIn.value;
        si.hStdOutput = childOut.value;
        si.hStdError = silent.value;
        PROCESS_INFORMATION pi{};
        auto cmd = L"\"" + exe.wstring() + L"\" --steps 5000000 --editor";
        if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, cwd.c_str(), &si, &pi))
            throw std::runtime_error("Cannot start Plague Scheme");
        CloseHandle(pi.hThread);
        process.value = pi.hProcess;
#else
        auto* launcher = g_subprocess_launcher_new(static_cast<GSubprocessFlags>(
            G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE));
        g_subprocess_launcher_set_cwd(launcher, cwd.c_str());
        process = g_subprocess_launcher_spawn(launcher, nullptr, exe.c_str(), "--steps", "5000000", "--editor", nullptr);
        g_object_unref(launcher);
        if (!process) throw std::runtime_error("Cannot start Plague Scheme");
#endif
    }
    void stop()
    {
#ifdef _WIN32
        TerminateProcess(process.value, 1);
#else
        g_subprocess_force_exit(process);
#endif
    }
    ~Process()
    {
        stop();
#ifndef _WIN32
        g_object_unref(process);
#endif
    }
    bool evaluate(const Request& request, Response& result)
    {
        if (!ready && header() != protocol) throw std::runtime_error("Incompatible Plague Scheme editor protocol");
        ready = true;
        auto filename = request.file.empty() ? std::string("<console>") : utf8(request.file);
        if (filename.size() > 32768 || request.source.size() > limit || request.source.find('\0') != std::string::npos)
            throw std::runtime_error("Scheme needs a text submission no larger than 1 MiB");
        const auto prefix = request.action == Operation::Program ? "P " : "E ";
        // Preserve the line numbers of definitions even when they fail in a later submission.
        const auto padding = static_cast<size_t>((std::max)(1, request.line) - 1);
        if (padding > limit - request.source.size())
            throw std::runtime_error("Selection and source line offsets exceed 1 MiB.");
        write(prefix + std::to_string(filename.size()) + " " + std::to_string(padding + request.source.size()) + "\n");
        write(filename);
        if (padding) write(std::string(padding, '\n'));
        write(request.source);
        std::istringstream meta(header());
        std::string status;
        size_t output = 0, error = 0;
        if (!(meta >> status >> output >> error) || !meta.eof() || output > limit || error > 4096 ||
            (status != "ok" && status != "error" && status != "incomplete" && status != "exit"))
            throw std::runtime_error("Invalid Plague Scheme editor reply");
        result.output = receive(output);
        result.error = receive(error);
        result.incomplete = status == "incomplete";
        if (status == "exit" && result.error.empty()) result.output += "Scheme session ended.\n";
        return status != "exit";
    }
};

Runtime::Runtime(fs::path location) : directory(std::move(location))
{
    const auto config = directory / "interpreter.txt";
    if (regular(config))
    {
        std::string path;
        if (std::getline(std::ifstream(config), path) && !path.empty()) selected = pathFromUtf8(path);
    }
}

Runtime::~Runtime()
{
    cancel();
    if (task.valid()) task.wait();
}

std::string Runtime::package() { return assetName; }
std::string Runtime::downloadSize() { return std::to_string((assetBytes + 1023) / 1024) + " KiB"; }

fs::path Runtime::evaluator() const
{
    if (!selected.empty() && regular(selected)) return selected;
    auto managed = directory / release / evaluatorName;
    if (regular(managed)) return managed;
    return ReviewPlatform::findTool("pscm-eval");
}

bool Runtime::available() const { return !evaluator().empty(); }

void Runtime::choose(const fs::path& path)
{
    if (busy()) throw std::runtime_error("Wait for Scheme to finish or press Stop.");
    if (!path.empty() && (!path.is_absolute() || !regular(path) || utf8(path).find_first_of("\r\n") != std::string::npos))
        throw std::runtime_error("Select a pscm-eval executable.");
    fs::create_directories(directory);
    const auto text = utf8(path);
    if (!std::ofstream(directory / "interpreter.txt", std::ios::binary).write(text.data(), static_cast<std::streamsize>(text.size())))
        throw std::runtime_error("Cannot save the interpreter preference.");
    selected = path;
    processes.clear();
}

void Runtime::install()
{
    if (package().empty()) throw std::runtime_error("Select a local pscm-eval build for this architecture.");
    auto curl = utility("curl"), tar = utility("tar");
    if (curl.empty() || tar.empty()) throw std::runtime_error("Installing Scheme requires curl and tar.");
    fs::create_directories(directory);
    ReviewPlatform::TempDirectory temp;
    const auto archive = temp.path / "package.tar.gz";
    const auto log = temp.path / "install.log";
    auto url = "https://github.com/mandala-dev/plague-scheme/releases/download/" + std::string(release) + "/" + package();
    auto download = ReviewPlatform::run(curl, {"-q", "-fsSL", "--proto", "=https", "--proto-redir", "=https",
        "--connect-timeout", "10", "--max-time", "50", "--max-filesize", std::to_string(assetBytes),
        "-o", archive, url}, temp.path, log, stopping);
    if (download.code || !regular(archive)) throw std::runtime_error("Download failed. Check your connection or choose a local pscm-eval.");
    if (ReviewPlatform::fingerprint(read(archive, assetBytes)) != assetHash)
        throw std::runtime_error("Scheme download checksum mismatch. Nothing was installed.");
    const auto extracted = temp.path / "tools";
    fs::create_directory(extracted);
    auto unpack = ReviewPlatform::run(tar, {"-xzf", archive, "-C", extracted}, temp.path, log, stopping);
    if (unpack.code || !regular(extracted / evaluatorName) || !regular(extracted / compilerName))
        throw std::runtime_error("Could not unpack Plague Scheme.");
    // Stage under the destination so a rename is atomic even with /tmp on a different volume.
    const auto target = directory / release;
    const auto stage = directory / temp.path.filename();
    if (!fs::create_directory(stage)) throw std::runtime_error("Cannot stage Scheme tools.");
    try
    {
        for (auto file : {evaluatorName, compilerName, "LICENSE", "UNICODE-LICENSE.txt"})
            fs::copy_file(extracted / file, stage / file);
        if (stopping) throw std::runtime_error("Cancelled");
        if (fs::exists(target))
        {
            // Repair incomplete installations without discarding unrelated files.
            for (auto file : {evaluatorName, compilerName, "LICENSE", "UNICODE-LICENSE.txt"})
                if (!fs::exists(target / file)) fs::rename(stage / file, target / file);
            if (!regular(target / evaluatorName) || !regular(target / compilerName))
                throw std::runtime_error("Cannot repair Plague Scheme. Check the editor-v1 folder.");
            fs::remove_all(stage);
        }
        else fs::rename(stage, target);
        // Keep any custom interpreter until verification and installation succeed.
        fs::remove(directory / "interpreter.txt");
        selected.clear();
        std::lock_guard lock(guard);
        processes.clear();
    }
    catch (...)
    {
        std::error_code ec;
        fs::remove_all(stage, ec);
        throw;
    }
}

void Runtime::cancel()
{
    stopping = true;
    std::lock_guard lock(guard);
    if (active) active->stop();
}

void Runtime::reset(const fs::path& workspace)
{
    if (busy()) cancel();
    std::lock_guard lock(guard);
    processes.erase(workspace);
}

void Runtime::submit(Request request)
{
    if (busy()) throw std::runtime_error("Scheme is busy. Press Stop before starting a new evaluation.");
    stopping = false;
    deadline = std::chrono::steady_clock::now() + std::chrono::seconds(request.install ? 90 : 30);
    task = std::async(std::launch::async, [this, request = std::move(request)] {
        Response result;
        try
        {
            result = run(request);
        }
        catch (const std::exception& e)
        {
            result.error = e.what();
        }
        std::lock_guard lock(guard);
        if (stopping)
        {
            result = {};
            result.error = "Scheme stopped or timed out.";
        }
        if (active && stopping && request.action != Operation::Program) processes.erase(request.workspace);
        active.reset();
        result.workspace = request.workspace;
        return result;
    });
}

std::optional<Response> Runtime::poll()
{
    if (!busy()) return {};
    if (task.wait_for(std::chrono::seconds(0)) == std::future_status::ready) return task.get();
    if (std::chrono::steady_clock::now() >= deadline) cancel();
    return {};
}

Response Runtime::run(const Request& request)
{
    Response result;
    result.file = request.file;
    if (request.install) install();
    if (request.action == Operation::Install)
    {
        result.output = "Plague Scheme installed.\n";
        return result;
    }
    auto exe = evaluator();
    if (exe.empty()) throw std::runtime_error("Install Plague Scheme or choose pscm-eval.");
    const auto cwd = !request.workspace.empty() ? request.workspace :
                     !request.file.empty() ? request.file.parent_path() : directory;
    if (cwd == directory) fs::create_directories(cwd);
    if (request.action == Operation::Compile || request.action == Operation::Tests)
    {
        ReviewPlatform::TempDirectory temp;
        const auto log = temp.path / "build.log";
        if (request.action == Operation::Compile)
        {
            auto compiler = exe.parent_path() / compilerName;
            if (!regular(compiler)) throw std::runtime_error("Place the Plague Scheme compiler (pscm) beside pscm-eval.");
            auto output = temp.path / "source.c";
            auto built = ReviewPlatform::run(compiler, {request.file, "-L", cwd, "-o", output}, cwd, log, stopping,
                                            [&](const std::string& line) { result.output += line + "\n"; });
            if (built.code || !regular(output))
            {
                result.error = result.output.empty() ? "Scheme compilation failed." : std::move(result.output);
                locate(result, cwd);
                return result;
            }
            auto folder = directory / "generated" / temp.path.filename();
            fs::create_directories(folder);
            result.generated = folder / request.file.filename().replace_extension(".c");
            fs::copy_file(output, result.generated);
            result.output = "Generated C: " + utf8(result.generated) + "\n";
            return result;
        }

        // Test discovery is deliberately confined to the active project. Never
        // run arbitrary source files simply because their extension is .scm.
        std::vector<fs::path> tests;
        auto suite = cwd / "tests";
        std::error_code ec;
        if (fs::is_directory(fs::symlink_status(suite, ec)))
            for (const auto& entry : fs::directory_iterator(suite))
                if (entry.path().extension() == ".scm" && fs::is_regular_file(entry.symlink_status()))
                    tests.push_back(entry.path());
        if (tests.empty() && regular(cwd / "test.scm")) tests.push_back(cwd / "test.scm");
        if (tests.empty()) throw std::runtime_error("No tests found. Save test scripts as tests/*.scm or test.scm.");
        std::sort(tests.begin(), tests.end());
        for (const auto& file : tests)
        {
            result.output += "Running " + utf8(file.filename()) + "\n";
            std::string detail;
            auto tested = ReviewPlatform::run(exe, {"--steps", "5000000", file}, cwd, log, stopping,
                [&](const std::string& line) {
                    if (result.output.size() + detail.size() > limit) throw std::runtime_error("Test output exceeded 1 MiB.");
                    detail += line + "\n";
                });
            if (tested.code)
            {
                result.file = file;
                result.error = detail.empty() ? "Test failed: " + utf8(file) : detail;
                locate(result, cwd);
                return result;
            }
            result.output += detail;
        }
        result.output += std::to_string(tests.size()) + " test scripts passed.\n";
        return result;
    }
    const bool fresh = request.action == Operation::Program;
    {
        std::lock_guard lock(guard);
        if (stopping) return result;
        if (fresh) active = std::make_shared<Process>(exe, cwd);
        else
        {
            auto& current = processes[request.workspace];
            if (!current) current = std::make_shared<Process>(exe, cwd);
            active = current;
        }
    }
    bool alive = false;
    try { alive = active->evaluate(request, result); }
    catch (...)
    {
        if (!fresh) { std::lock_guard lock(guard); processes.erase(request.workspace); }
        throw;
    }
    if (!fresh && !alive) { std::lock_guard lock(guard); processes.erase(request.workspace); }
    result.inlineResult = request.action == Operation::Inline;
    locate(result, cwd);
    return result;
}
}
