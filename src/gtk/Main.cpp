#include "Application.h"
#include "LauncherWait.h"
#ifdef __APPLE__
#include "ExecutablePath.h"
#endif
#include <cstdio>
#include <csignal>
#include <sys/wait.h>
#include <string>
#include <vector>

int main(int argc, char** argv)
{
#ifdef __APPLE__
    // Finder launches with the system PATH, so make Homebrew command-line tools discoverable.
    const char* path = g_getenv("PATH");
    auto searchPath = std::string(path && *path ? path : "/usr/bin:/bin:/usr/sbin:/sbin") +
        ":/opt/homebrew/bin:/usr/local/bin";
    g_setenv("PATH", searchPath.c_str(), TRUE);

    std::error_code executableError;
    auto executable = executablePath(executableError);
    if (!executableError)
    {
        auto resources = executable.parent_path().parent_path() / "Resources";
        auto cache = resources / "loaders.cache";
        if (g_file_test(cache.c_str(), G_FILE_TEST_IS_REGULAR))
        {
            g_setenv("GDK_PIXBUF_MODULE_FILE", cache.c_str(), FALSE);
            auto dataDirs = (resources / "share").string();
            if (const char* existing = g_getenv("XDG_DATA_DIRS"); existing && *existing)
                dataDirs += ":" + std::string(existing);
            else
                dataDirs += ":/usr/local/share:/usr/share";
            g_setenv("XDG_DATA_DIRS", dataDirs.c_str(), TRUE);
        }
    }
#endif
    std::vector<std::string> arguments;
    bool wait = false;
    bool options = true, optionValue = false;
    for (int i = 0; i < argc; ++i)
    {
        std::string arg = argv[i];
        if (!i || optionValue)
        {
            arguments.push_back(std::move(arg));
            optionValue = false;
            continue;
        }
        if (arg == "--") options = false;
        optionValue = options && (arg == "--path" || arg == "--line" || arg == "--display");
        if (options && g_ascii_strncasecmp(arg.c_str(), "/line:", 6) == 0)
            arg = "--line=" + arg.substr(6);
        else if (options && g_ascii_strncasecmp(arg.c_str(), "/path:", 6) == 0)
            arg = "--path=" + arg.substr(6);
        else if (options && g_ascii_strcasecmp(arg.c_str(), "/multiple") == 0)
            arg = "--multiple";
        else if (options && g_ascii_strcasecmp(arg.c_str(), "/newifmissing") == 0)
            arg = "--newifmissing";
        else if (options && g_ascii_strcasecmp(arg.c_str(), "/wait") == 0)
            arg = "--wait";
        if (options && arg == "--wait") wait = true;
        arguments.push_back(std::move(arg));
    }
    std::vector<char*> normalized;
    for (auto& arg : arguments) normalized.push_back(arg.data());
    normalized.push_back(nullptr);
    int sockets[2] = {-1, -1};
    if (wait)
    {
#ifdef __APPLE__
        const int noSigpipe = 1;
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) < 0 ||
            fcntl(sockets[0], F_SETFD, FD_CLOEXEC) < 0 ||
            fcntl(sockets[1], F_SETFD, FD_CLOEXEC) < 0 ||
            setsockopt(sockets[1], SOL_SOCKET, SO_NOSIGPIPE, &noSigpipe, sizeof(noSigpipe)) < 0)
#else
        if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets) < 0)
#endif
        {
            perror("RevPad --wait");
            return 1;
        }
        auto child = fork();
        if (child < 0) { perror("RevPad --wait"); return 1; }
        if (child > 0)
        {
            close(sockets[1]);
            int status = 1;
            ssize_t count;
            do { count = recv(sockets[0], &status, sizeof(status), MSG_WAITALL); } while (count < 0 && errno == EINTR);
            close(sockets[0]);
            if (count == sizeof(status)) return status;
            int childStatus = 0;
            while (waitpid(child, &childStatus, 0) < 0 && errno == EINTR) {}
            return WIFEXITED(childStatus) ? WEXITSTATUS(childStatus) : 1;
        }
        // The waiting shell may interrupt its foreground process group.
        if (setsid() < 0) { perror("RevPad --wait"); return 1; }
        close(sockets[0]);
    }
    LauncherWait caller(sockets[1]);
    std::signal(SIGPIPE, SIG_IGN);
    auto* app = createRevPadApplication();
    if (wait) g_object_set_data(G_OBJECT(app), "launcher-wait", &caller);
    int status = g_application_run(G_APPLICATION(app), argc, normalized.data());
    g_object_unref(app);
    caller.finish(status);
    return status;
}
