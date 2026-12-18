#pragma once
#include "SchemeSource.h"
#include <atomic>
#include <chrono>
#include <future>
#include <map>
#include <memory>
#include <mutex>

namespace Scheme
{
enum class Operation { Evaluate, Inline, Program, Compile, Tests, Install };
struct Request
{
    Operation action = Operation::Evaluate;
    fs::path workspace, file;
    std::string source;
    int line = 1;
    bool install = false;
};
struct Response
{
    std::string output, error;
    fs::path file;
    int line = 0, column = 0;
    bool incomplete = false;
    fs::path generated;
    bool inlineResult = false;
    fs::path workspace;
};

class Process;
class Runtime
{
public:
    explicit Runtime(fs::path directory);
    ~Runtime();
    bool available() const;
    void choose(const fs::path& executable);
    void submit(Request request);
    bool busy() const { return task.valid(); }
    std::optional<Response> poll();
    void cancel();
    void reset(const fs::path& workspace);
    static std::string package();
    static std::string downloadSize();

private:
    fs::path directory;
    fs::path selected;
    std::map<fs::path, std::shared_ptr<Process>> processes;
    std::shared_ptr<Process> active;
    std::mutex guard;
    std::atomic_bool stopping{false};
    std::future<Response> task;
    std::chrono::steady_clock::time_point deadline;

    fs::path evaluator() const;
    void install();
    Response run(const Request& request);
};
std::string utf8(const fs::path& path);
}
