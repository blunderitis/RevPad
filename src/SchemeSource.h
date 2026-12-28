#pragma once
#include <atomic>
#include <chrono>
#include <set>
#include <filesystem>
#include <future>
#include <memory>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Scheme
{
namespace fs = std::filesystem;
inline bool isFile(const fs::path& file)
{
    auto ext = file.extension();
    return ext == ".scm" || ext == ".sld" || ext == ".SCM" || ext == ".SLD";
}

using Names = std::map<std::string, std::string, std::less<>>;

// At most one background scan per editor window. Typing always uses the
// last finished index and the live buffer.
class CompletionIndex
{
    fs::path root, scanning;
    Names names;
    std::future<Names> pending;
    std::shared_ptr<std::atomic_bool> cancelled;
    std::chrono::steady_clock::time_point refreshed{};
public:
    ~CompletionIndex() { if (cancelled) *cancelled = true; }
    const Names& get(const fs::path& workspace, const fs::path& current = {});
};

struct Span
{
    size_t start, end; // UTF-8 byte offsets, end exclusive
    int line, last;
    int column; // 1-based byte column for Scintilla
};
using Callers = std::map<std::string, std::vector<std::pair<fs::path, int>>, std::less<>>;
Callers findCallers(const fs::path& root, const std::set<std::string>& names, const std::atomic_bool& stop);

struct Declaration
{
    std::string name, signature;
    Span range;
    bool exported;
    std::string alias{};
};
struct Issue
{
    int line;
    std::string message;
};

// Structural editor operations also work while a form is incomplete.
// Byte offsets refer to the supplied buffer, which must outlive the index.
class Source
{
    struct Node
    {
        Span span;
        int parent, next;
        bool list, closed, literal;
        size_t token;
    };
    std::string_view text;
    std::vector<Node> nodes;
    size_t at = 0, lineStart = 0;
    int line = 1;
    void advance();
    void problem(std::string message);
    void ignoreSpace();
    void datum(int parent, int depth, bool literal);
    void index();
    void indexRecordProcedures(int type, int end);
    bool isCall(int index) const;
    friend Callers findCallers(const fs::path&, const std::set<std::string>&, const std::atomic_bool&);
    std::string_view token(int i) const;
    std::string format(int index) const;
    int enclosing(size_t start, size_t end, bool larger) const;

public:
    explicit Source(std::string_view input);
    std::vector<Declaration> declarations;
    std::vector<Issue> issues;
    std::optional<Span> expression(size_t start, size_t end, bool expand = false) const;
    std::optional<Span> topLevel(size_t position) const;
    std::optional<Span> adjacent(size_t position, bool next) const;
    std::string symbol(size_t position, bool resolveLibrary = false) const;
    std::vector<Span> references(std::string_view name, bool callsOnly = false) const;
    std::string hint(size_t position, const Names* project = nullptr) const;
    int indentation(size_t position, int width) const;
    template<class Callback> void delimiters(Callback paint) const
    {
        std::vector<int> depths;
        depths.reserve(nodes.size());
        for (const auto& n : nodes)
        {
            int depth = n.parent < 0 ? 0 : depths[n.parent] + 1;
            depths.push_back(depth);
            if (!n.list) continue;
            paint(n.token, depth);
            if (n.closed) paint(n.span.end - 1, depth);
        }
    }
};

struct Match
{
    fs::path file;
    int line, column;
    std::string label;
};
enum class Query { Definitions, References, Callers, Symbols };
std::vector<Match> search(const fs::path& root, const fs::path& current, const Source& buffer,
                          std::string_view name, Query query);
std::string_view documentation(std::string_view name);
}
