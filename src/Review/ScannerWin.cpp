#include "Scanner.h"
#include "ScannerPlatform.h"
#include "OutputCapture.h"
#include <windows.h>
#include <bcrypt.h>
#include <objbase.h>
#include <fstream>

std::wstring Wide(const std::string& s)
{
    if (s.empty())
        return {};
    int count = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring result(count, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), result.data(), count);
    return result;
}
namespace ReviewPlatform
{
using namespace std::string_literals;
fs::path temporaryDirectory()
{
    GUID id{};
    if (FAILED(CoCreateGuid(&id)))
        throw std::runtime_error("Cannot create review directory");
    wchar_t guid[40]{};
    if (!StringFromGUID2(id, guid, 40)) throw std::runtime_error("Cannot format review directory name");
    auto path = fs::temp_directory_path() / (L"RevPadReview-"s + guid);
    if (!fs::create_directory(path))
        throw std::runtime_error("Cannot create review directory");
    return path;
}
struct Handle
{
    HANDLE value;
    ~Handle()
    {
        if (value && value != INVALID_HANDLE_VALUE)
            CloseHandle(value);
    }
};
std::wstring quote(const fs::path& p)
{
    auto s = p.wstring();
    auto n = s.size();
    while (n && s[n - 1] == L'\\')
        --n;
    return L"\"" + s + std::wstring(s.size() - n, L'\\') + L"\"";
}
Result run(const fs::path& exe, const std::vector<fs::path>& arguments, const fs::path& cwd, const fs::path& log, const std::atomic_bool& stop, const OutputLine& combinedOutput)
{
    if (stop)
        throw std::runtime_error("Cancelled");
    OutputCapture capture(log, combinedOutput);
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    Handle              output{CreateFileW(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)};
    Handle              nul{CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr)};
    if (output.value == INVALID_HANDLE_VALUE || nul.value == INVALID_HANDLE_VALUE)
        throw std::runtime_error("Cannot capture analyzer output");
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags    = STARTF_USESTDHANDLES;
    si.hStdOutput = output.value;
    si.hStdError  = combinedOutput ? output.value : nul.value;
    si.hStdInput  = nul.value;
    PROCESS_INFORMATION pi{};
    auto cmd = quote(exe);
    for (const auto& arg : arguments)
        cmd += L" " + quote(arg);
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | (combinedOutput ? CREATE_SUSPENDED : 0), nullptr, cwd.c_str(), &si, &pi))
        return {GetLastError(), {}};
    Handle process{pi.hProcess}, thread{pi.hThread};
    Handle job{nullptr};
    if (combinedOutput)
    {
        job.value = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (job.value && (!SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) ||
                          !AssignProcessToJobObject(job.value, process.value)))
        {
            CloseHandle(job.value);
            job.value = nullptr;
        }
        if (ResumeThread(thread.value) == static_cast<DWORD>(-1))
        {
            TerminateProcess(process.value, 1);
            WaitForSingleObject(process.value, INFINITE);
            throw std::runtime_error("Cannot start build tool");
        }
    }
    while (WaitForSingleObject(process.value, outputPollMilliseconds) == WAIT_TIMEOUT)
    {
        if (stop || !capture.poll())
        {
            if (job.value) TerminateJobObject(job.value, 1);
            else TerminateProcess(process.value, 1);
            WaitForSingleObject(process.value, INFINITE);
            break;
        }
    }
    DWORD code = 1;
    GetExitCodeProcess(process.value, &code);
    CloseHandle(output.value);
    output.value = nullptr;
    if (stop)
        throw std::runtime_error("Cancelled");
    if (combinedOutput) { capture.finish(); return {code, {}}; }
    std::ifstream in(log, std::ios::binary);
    return {code, {std::istreambuf_iterator<char>(in), {}}};
}
std::string fingerprint(const std::string& signature)
{
    struct Sha256
    {
        BCRYPT_ALG_HANDLE handle = nullptr;
        Sha256()
        {
            if (BCryptOpenAlgorithmProvider(&handle, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
                throw std::runtime_error("Cannot initialize SHA-256");
        }
        ~Sha256() { BCryptCloseAlgorithmProvider(handle, 0); }
    };
    static const Sha256 algorithm;
    std::string digest(32, '\0');
    if (BCryptHash(algorithm.handle, nullptr, 0,
           reinterpret_cast<PUCHAR>(const_cast<char*>(signature.data())), static_cast<ULONG>(signature.size()),
           reinterpret_cast<PUCHAR>(digest.data()), static_cast<ULONG>(digest.size())) < 0)
        throw std::runtime_error("Cannot compute SHA-256");
    static constexpr char hex[] = "0123456789abcdef";
    std::string result;
    for (unsigned char byte : digest)
    {
        result += hex[byte >> 4];
        result += hex[byte & 15];
    }
    return result;
}
fs::path gitExecutable()
{
    return findTool("git");
}
fs::path findTool(const std::string& name)
{
    const auto required = GetEnvironmentVariableW(L"PATH", nullptr, 0);
    if (!required) return {};
    std::wstring env(required, L'\0');
    auto length = GetEnvironmentVariableW(L"PATH", env.data(), required);
    if (!length || length >= required) return {};
    auto file = Wide(name) + L".exe";
    const auto capacity = SearchPathW(env.c_str(), file.c_str(), nullptr, 0, nullptr, nullptr);
    if (!capacity) return {};
    std::wstring path(capacity, L'\0');
    auto size = SearchPathW(env.c_str(), file.c_str(), nullptr, capacity, path.data(), nullptr);
    if (!size || size >= capacity) return {};
    path.resize(size);
    return path;
}
bool skipDirectory(const fs::path& path) { return GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT; }
bool samePath(const fs::path& left, const fs::path& right) { return _wcsicmp(left.c_str(), right.c_str()) == 0; }
void makeWritable(const fs::path& path) { SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL); }
fs::path longPath(const fs::path& path)
{
    if (path.empty() || path.native().starts_with(LR"(\\?\)") || path.native().starts_with(LR"(\\.\)")) return path;
    // Windows does not normalize a path that has this prefix.
    auto full = fs::absolute(path).lexically_normal().make_preferred().native();
    if (full.starts_with(LR"(\\)")) return LR"(\\?\UNC\)" + full.substr(2);
    return LR"(\\?\)" + full;
}
std::wstring displayPath(const fs::path& path) { return path.generic_wstring(); }
}
