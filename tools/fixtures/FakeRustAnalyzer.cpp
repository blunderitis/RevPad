// A stand-in for rust-analyzer with controllable loading. It reports that the
// project is loaded while a file named "ready" exists in the project directory,
// and returns empty results otherwise. Only symbols on the first line have a
// definition. Each launch adds a byte to the file named "starts".
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace
{
std::mutex output;
bool started = false, reported = false, loaded = false;

void send(const std::string& body)
{
    std::cout << "Content-Length: " << body.size() << "\r\n\r\n" << body << std::flush;
}

// Report a change before any reply that depends on it, as rust-analyzer does.
void refresh()
{
    const bool now = std::filesystem::exists("ready");
    if (!started || (reported && now == loaded)) return;
    reported = true;
    loaded = now;
    send(std::string(R"({"jsonrpc":"2.0","method":"experimental/serverStatus","params":{"health":"ok","quiescent":)") +
         (now ? "true" : "false") + "}}");
}
}

int main()
{
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    std::ofstream("starts", std::ios::app) << 'x';
    std::thread([] {
        for (;;)
        {
            {
                std::lock_guard lock(output);
                refresh();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }).detach();

    std::string line;
    size_t size = 0;
    while (std::getline(std::cin, line))
    {
        if (line.starts_with("Content-Length: ")) size = std::stoul(line.substr(16));
        if (line != "\r") continue;
        std::string body(size, '\0');
        if (!std::cin.read(body.data(), static_cast<std::streamsize>(size))) break;
        auto has = [&](const char* text) { return body.find(text) != body.npos; };
        std::lock_guard lock(output);
        if (has("\"initialized\"")) started = true;
        const auto id = body.find("\"id\":");
        if (id == body.npos) continue;
        refresh();
        const char* result = "[]";
        if (has("\"initialize\"")) result = R"({"capabilities":{}})";
        else if (loaded && has("\"line\":0"))
            result = R"([{"uri":"file:///C:/loaded.rs","range":{"start":{"line":4,"character":2},"end":{"line":4,"character":3}}}])";
        send(R"({"jsonrpc":"2.0","id":)" + std::to_string(std::stoi(body.substr(id + 5))) + R"(,"result":)" + result + "}");
    }
    // Do not wait for the status thread.
    std::_Exit(0);
}
