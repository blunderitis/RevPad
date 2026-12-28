#include <thread>
#include "SchemeSource.h"
#include <algorithm>
#include <fstream>
#include <map>
#include <set>

namespace Scheme
{
namespace
{
bool separator(char c)
{
    return std::string_view(" \t\r\n()[];\"'|,`").find(c) != std::string_view::npos;
}
constexpr size_t maxBytes = 8 * 1024 * 1024;
constexpr size_t maxDatums = 250000;
constexpr int maxDepth = 256;
}

Source::Source(std::string_view input) : text(input)
{
    if (text.size() > maxBytes)
    {
        problem("Scheme navigation supports files up to 8 MiB");
        return;
    }
    if (text.starts_with("\xef\xbb\xbf")) at = lineStart = 3;
    if (text.substr(at).starts_with("#!/"))
        while (at < text.size() && text[at] != '\n') advance();
    while (at < text.size())
    {
        ignoreSpace();
        if (at < text.size()) datum(-1, 0, false);
    }
    index();
}

void Source::advance()
{
    const char c = text[at++];
    if (c == '\n' || (c == '\r' && (at == text.size() || text[at] != '\n')))
    {
        ++line;
        lineStart = at;
    }
}

void Source::problem(std::string message)
{
    if (issues.size() < 100) issues.push_back({line, std::move(message)});
}

void Source::ignoreSpace()
{
    while (at < text.size())
    {
        if (text[at] == ';')
        {
            while (at < text.size() && text[at] != '\n' && text[at] != '\r') advance();
        }
        else if (text.substr(at).starts_with("#|"))
        {
            int depth = 1;
            at += 2;
            while (at < text.size() && depth)
            {
                if (text.substr(at).starts_with("#|")) { ++depth; at += 2; }
                else if (text.substr(at).starts_with("|#")) { --depth; at += 2; }
                else advance();
            }
            if (depth) problem("Unterminated block comment");
        }
        else if (std::string_view(" \t\r\n").find(text[at]) != text.npos) advance();
        else break;
    }
}

void Source::datum(int parent, int depth, bool literal)
{
    if (depth > maxDepth || nodes.size() >= maxDatums)
    {
        problem("Scheme navigation limit reached");
        at = text.size();
        return;
    }
    const size_t start = at;
    const int first = line;
    const int column = static_cast<int>(start - lineStart) + 1;
    while (at < text.size())
    {
        if (text.substr(at).starts_with("#;"))
        {
            at += 2;
            ignoreSpace();
            if (at == text.size()) { problem("Expected a datum after #;"); return; }
            const auto count = nodes.size();
            do
            {
                datum(parent, depth + 1, true);
                if (nodes.size() != count) break;
                // A nested datum comment is whitespace for the outer one.
                ignoreSpace();
                if (at == text.size() || text[at] == ')' || text[at] == ']')
                {
                    problem("Expected a datum after #;");
                    return;
                }
            } while (true);
            nodes.resize(count);
            if (text.substr(start).starts_with("#;")) return;
            ignoreSpace();
            continue;
        }
        if (text[at] != '\'' && text[at] != '`' && text[at] != ',') break;
        literal = true;
        if (text.substr(at).starts_with(",@")) ++at;
        advance();
        ignoreSpace();
    }
    if (at == text.size()) { problem("Expected a datum after a prefix"); return; }
    if (text[at] == ')' || text[at] == ']')
    {
        problem("Unexpected closing delimiter");
        advance();
        return;
    }
    if (text.substr(at).starts_with("#(")) { ++at; literal = true; }
    else if (text.substr(at).starts_with("#u8(")) { at += 3; literal = true; }
    const size_t tokenStart = at;
    const char c = text[at];
    const int id = static_cast<int>(nodes.size());
    const bool list = c == '(' || c == '[';
    nodes.push_back({{start, at, first, line, column}, parent, id + 1, list, false, literal, tokenStart});
    bool closed = false;
    if (list)
    {
        advance();
        for (;;)
        {
            ignoreSpace();
            if (at == text.size())
            {
                if (issues.size() < 100) issues.push_back({first, "Unclosed list"});
                break;
            }
            if (text[at] == ')' || text[at] == ']')
            {
                closed = text[at] == (c == '(' ? ')' : ']');
                if (!closed) problem("Mismatched closing delimiter");
                advance();
                break;
            }
            bool quoted = literal || (id + 1 < static_cast<int>(nodes.size()) &&
                                      (token(id + 1) == "quote" || token(id + 1) == "quasiquote"));
            datum(id, depth + 1, quoted);
        }
    }
    else if (c == '"' || c == '|')
    {
        advance();
        while (at < text.size())
        {
            char ch = text[at];
            advance();
            if (ch == c) { closed = true; break; }
            if (ch == '\\' && at < text.size()) advance();
        }
        if (!closed) problem(c == '"' ? "Unterminated string" : "Unterminated identifier");
        if (c == '"') nodes[id].literal = true;
    }
    else
    {
        if (text.substr(at).starts_with("#\\"))
        {
            at += 2;
            if (at < text.size()) advance();
            nodes[id].literal = true;
        }
        while (at < text.size() && !separator(text[at]) && !text.substr(at).starts_with("#|") &&
               !text.substr(at).starts_with("#;")) advance();
        closed = true;
    }
    nodes[id].span.end = at;
    nodes[id].span.last = line;
    nodes[id].next = static_cast<int>(nodes.size());
    nodes[id].closed = closed;
}

std::string_view Source::token(int i) const
{
    if (i < 0 || static_cast<size_t>(i) >= nodes.size() || nodes[i].list) return {};
    return text.substr(nodes[i].token, nodes[i].span.end - nodes[i].token);
}

std::string Source::format(int index) const
{
    std::string out;
    int end = nodes[index].next;
    for (int i = index; i < end && out.size() < 1024; ++i)
    {
        if (!out.empty() && out.back() != '(') out += ' ';
        if (nodes[i].list) out += '(';
        else out += token(i).substr(0, 512);
        if (!nodes[i].list || nodes[i].next == i + 1)
        {
            int parent = nodes[i].list ? i : nodes[i].parent;
            while (parent >= index && nodes[parent].next == i + 1)
            {
                out += ')';
                parent = nodes[parent].parent;
            }
        }
    }
    return out;
}

void Source::index()
{
    for (int i = 0; i < static_cast<int>(nodes.size()); ++i)
    {
        const auto& node = nodes[i];
        if (!node.list || node.literal || i + 2 >= node.next) continue;
        const auto keyword = token(i + 1);
        const int arg = i + 2;
        if (keyword == "export")
        {
            for (int e = arg; e < node.next; e = nodes[e].next)
            {
                auto name = token(e);
                std::string alias;
                if (nodes[e].list && e + 3 < nodes[e].next && token(e + 1) == "rename")
                {
                    name = token(e + 2);
                    alias = token(e + 3);
                }
                if (!name.empty()) declarations.push_back({std::string(name), "(export " + format(e) + ")",
                                                            nodes[e].span, true, std::move(alias)});
            }
            continue;
        }
        if (keyword != "define" && keyword != "define-library" && keyword != "define-syntax" &&
            keyword != "define-record-type" && keyword != "define-values") continue;
        const bool library = keyword == "define-library";
        if (nodes[arg].list && nodes[arg].next <= arg + 1) continue;
        std::string name = library ? format(arg) : std::string(token(nodes[arg].list ? arg + 1 : arg));
        if (name.empty()) continue;
        auto signature = "(" + std::string(keyword) + " " + format(arg);
        int rhs = nodes[arg].next;
        if (keyword == "define" && rhs < node.next && nodes[rhs].list && rhs + 2 < nodes[rhs].next &&
            token(rhs + 1) == "lambda")
            signature += " (lambda " + format(rhs + 2) + ")";
        signature += ')';
        declarations.push_back({std::move(name), std::move(signature), node.span, false});
        if (keyword == "define-record-type") indexRecordProcedures(arg, node.next);
    }
}

void Source::indexRecordProcedures(int type, int end)
{
    // (define-record-type type (constructor field ...) predicate
    //   (field accessor [mutator]) ...)
    // Field tags are not procedure bindings, even when an accessor has the same name.
    auto identifier = [&](int i) { return !nodes[i].literal && !token(i).empty(); };
    const int ctor = nodes[type].next;
    if (!identifier(type) || ctor >= end || !nodes[ctor].list || nodes[ctor].literal ||
        ctor + 1 >= nodes[ctor].next || !identifier(ctor + 1)) return;
    const int predicate = nodes[ctor].next;
    if (predicate >= end || !identifier(predicate)) return;

    // Use the ordinary procedure signature format for hints and signature comparisons.
    const auto record = format(type);
    auto bind = [&](int id, bool mutator = false) {
        std::string name(token(id));
        auto signature = "(define (" + name + " " + record + (mutator ? " value))" : "))");
        declarations.push_back({std::move(name), std::move(signature), nodes[id].span, false});
    };
    declarations.push_back({std::string(token(ctor + 1)), "(define " + format(ctor) + ")",
                            nodes[ctor + 1].span, false});
    bind(predicate);
    for (int field = nodes[predicate].next; field < end; field = nodes[field].next)
    {
        const auto& spec = nodes[field];
        const int count = spec.next - field - 1;
        if (!spec.list || spec.literal || (count != 2 && count != 3) ||
            !identifier(field + 1) || !identifier(field + 2)) continue;
        bind(field + 2);
        if (count == 3 && identifier(field + 3)) bind(field + 3, true);
    }
}

int Source::enclosing(size_t start, size_t end, bool larger) const
{
    int best = -1;
    for (int i = 0; i < static_cast<int>(nodes.size()); ++i)
    {
        const auto& n = nodes[i];
        if (n.span.start > start) break;
        if (!n.list || n.span.end < end || (larger && n.span.start == start && n.span.end == end)) continue;
        best = i;
    }
    return best;
}

std::optional<Span> Source::expression(size_t start, size_t end, bool expand) const
{
    int id = enclosing(start, end, expand);
    if (id >= 0) return nodes[id].span;
    if (start == end)
        for (const auto& n : nodes)
            if (n.span.start <= start && start <= n.span.end) return n.span;
    return {};
}

std::optional<Span> Source::topLevel(size_t position) const
{
    for (const auto& node : nodes)
        if (node.parent < 0 && node.span.start <= position && position <= node.span.end)
            return node.span;
    return {};
}

std::optional<Span> Source::adjacent(size_t position, bool next) const
{
    std::optional<Span> previous;
    for (const auto& n : nodes)
    {
        if (!n.list || n.literal) continue;
        if (n.span.start > position) return next ? std::optional(n.span) : previous;
        if (n.span.start < position) previous = n.span;
    }
    return previous;
}

std::string Source::symbol(size_t position, bool resolveLibrary) const
{
    if (resolveLibrary)
    {
        int library = enclosing(position, position, false);
        if (library >= 0 && !nodes[library].literal)
        {
            int parent = nodes[library].parent;
            for (int child = library; parent >= 0; child = parent, parent = nodes[parent].parent)
            {
                auto form = token(parent + 1);
                if (form == "import" || (form == "define-library" && child == parent + 2))
                    return format(library);
                if (child != parent + 2 ||
                    (form != "only" && form != "except" && form != "rename" && form != "prefix")) break;
            }
        }
    }
    for (const auto& n : nodes)
        if (!n.list && !n.literal && n.token <= position && position <= n.span.end)
            return std::string(text.substr(n.token, n.span.end - n.token));
    return {};
}

bool Source::isCall(int i) const
{
    const auto& n = nodes[i];
    if (n.literal || n.list || n.parent < 0 || n.parent + 1 != i) return false;
    auto grand = nodes[n.parent].parent;
    if (grand < 0) return true;
    const auto form = token(grand + 1);
    if (form == "import" || form == "export" || form == "define-record-type") return false;
    if (n.parent == grand + 2 &&
        (form == "define" || form == "define-library" || form == "define-values" || form == "lambda")) return false;
    const auto owner = nodes[grand].parent;
    if (owner >= 0 && token(owner + 1).starts_with("let") &&
        (grand == owner + 2 || (grand == owner + 3 && !nodes[owner + 2].list))) return false;
    return true;
}

std::vector<Span> Source::references(std::string_view name, bool callsOnly) const
{
    std::vector<Span> result;
    for (int i = 0; i < static_cast<int>(nodes.size()); ++i)
    {
        const auto& n = nodes[i];
        if (n.literal || n.list || token(i) != name) continue;
        if (callsOnly && !isCall(i)) continue;
        result.push_back(n.span);
    }
    return result;
}

int Source::indentation(size_t pos, int width) const
{
    int form = enclosing(pos, pos, false);
    while (form >= 0 && nodes[form].closed && nodes[form].span.end == pos) form = nodes[form].parent;
    if (form < 0) return 0;
    width = (std::max)(1, width);
    auto column = [&](size_t p) {
        size_t start = p ? text.find_last_of("\r\n", p - 1) : text.npos;
        int col = 0;
        for (size_t j = start == text.npos ? 0 : start + 1; j < p; ++j)
            col += text[j] == '\t' ? width - col % width : (text[j] & 0xc0) != 0x80;
        return col;
    };
    const auto& node = nodes[form];
    int base = column(node.token);
    if (pos < text.size() && (text[pos] == ')' || text[pos] == ']')) return base;
    auto head = token(form + 1);
    if (head.starts_with("define") || head.starts_with("let") || head == "lambda" || head == "begin" ||
        head == "cond" || head == "case" || head == "when" || head == "unless" || head == "do")
        return base + 2;
    if (form + 2 < node.next && nodes[form + 2].span.line == node.span.line && nodes[form + 2].token < pos)
        return column(nodes[form + 2].token);
    return base + (head.empty() ? 1 : 2);
}

std::string_view documentation(std::string_view name)
{
    static constexpr std::pair<std::string_view, std::string_view> entries[]{
        {"define", "(define (name arg ...) body ...)  Define a procedure or bind a value."},
        {"define-syntax", "(define-syntax name transformer)  Bind a macro."},
        {"define-library", "(define-library (name ...) declaration ...)  Declare a library."},
        {"lambda", "(lambda (arg ...) body ...)  Create a procedure."},
        {"let", "(let ((name value) ...) body ...)  Bind local variables."},
        {"let*", "(let* ((name value) ...) body ...)  Bind local variables in sequence."},
        {"letrec", "(letrec ((name value) ...) body ...)  Bind mutually recursive names."},
        {"if", "(if test consequent [alternate])  Evaluate one branch."},
        {"cond", "(cond (test expression ...) ... (else expression ...))"},
        {"begin", "(begin expression ...)  Evaluate in order."},
        {"set!", "(set! variable expression)  Replace a binding's value."},
        {"import", "(import import-set ...)  Bring library exports into scope."},
        {"export", "(export identifier ...)  Publish library bindings."},
        {"map", "(map procedure list ...)  Return the transformed elements."},
        {"for-each", "(for-each procedure list ...)  Apply in order for side effects."},
        {"apply", "(apply procedure arg ... list)  Supply the last arguments from a list."},
        {"car", "(car pair)  First field of a pair."}, {"cdr", "(cdr pair)  Second field of a pair."},
        {"cons", "(cons first second)  Construct a pair."}, {"list", "(list value ...)  Construct a list."},
        {"append", "(append list ...)  Concatenate lists."}, {"length", "(length list)  Count the elements."},
        {"reverse", "(reverse list)  Return the elements in reverse order."},
        {"display", "(display value [port])  Print a human-readable value."},
        {"write", "(write value [port])  Write an external representation."},
        {"newline", "(newline [port])  Write a line break."},
        {"values", "(values object ...)  Return multiple values."},
        {"call/cc", "(call/cc procedure)  Pass the current continuation to a procedure."},
        {"string-append", "(string-append string ...)  Concatenate strings."},
        {"vector-ref", "(vector-ref vector index)  Read an element using a zero-based index."},
        {"error", "(error message object ...)  Raise an error."}
    };
    for (auto [key, description] : entries)
        if (key == name) return description;
    return {};
}

std::string Source::hint(size_t position, const Names* project) const
{
    int id = enclosing(position, position, false);
    if (id < 0 || nodes[id].literal || id + 1 >= nodes[id].next) return {};
    auto name = token(id + 1);
    for (const auto& decl : declarations)
        if (!decl.exported && decl.name == name) return decl.signature;
    if (project)
        if (auto match = project->find(name); match != project->end()) return match->second;
    return std::string(documentation(name));
}

template<class Visitor>
static void visitProject(const fs::path& root, const fs::path& current, std::string_view name, Visitor collect, const std::atomic_bool* stop = nullptr)
{
    if (root.empty() || root == root.root_path()) return;
    std::error_code ec;
    size_t files = 0, bytes = 0;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end && ++files <= 20000; it.increment(ec))
    {
        if (stop && *stop) break;
        const auto& file = it->path();
        auto leaf = file.filename();
        if (leaf == ".git" || leaf == "build" || leaf == "target" || leaf == "node_modules" ||
            leaf == ".cache" || it.depth() > 25)
        {
            it.disable_recursion_pending();
            continue;
        }
        if (!isFile(file) || current == file || !fs::is_regular_file(it->symlink_status(ec))) continue;
        const auto size = it->file_size(ec);
        if (ec || size > maxBytes) continue;
        if ((bytes += size) > 32 * 1024 * 1024) break;
        std::string text(static_cast<size_t>(size), '\0');
        std::ifstream input(file, std::ios::binary);
        if (!input.read(text.data(), static_cast<std::streamsize>(size)) || text.find('\0') != text.npos) continue;
        if (!name.empty() && !name.starts_with('(') && text.find(name) == text.npos) continue;
        if (!collect(file, Source(text))) break;
    }
}

Callers findCallers(const fs::path& root, const std::set<std::string>& names, const std::atomic_bool& stop)
{
    Callers result;
    if (names.empty() || stop) return result;
    for (const auto& name : names) result.try_emplace(name);
    size_t count = 0;
    visitProject(root, {}, {}, [&](const fs::path& file, const Source& source) {
        const auto relative = file.lexically_relative(root);
        for (int i = 0; i < static_cast<int>(source.nodes.size()); ++i)
        {
            if (stop) return false;
            if (!source.isCall(i)) continue;
            const auto item = result.find(source.token(i));
            if (item == result.end()) continue;
            auto& locations = item->second;
            auto line = source.nodes[i].span.line;
            if (locations.empty() || locations.back().first != relative || locations.back().second != line)
                locations.emplace_back(relative, line);
            if (++count >= 2000) return false;
        }
        return true;
    });
    return result;
}

// Tabs can stay open after switching workspaces. In that case use the same
// lookup directory as a standalone script, without changing its console session.
static fs::path lookupRoot(const fs::path& workspace, const fs::path& current)
{
    if (!current.is_absolute()) return workspace;
    if (workspace.empty()) return current.parent_path();
#ifdef _WIN32
    for (auto parent = current.parent_path(); !parent.empty(); parent = parent.parent_path())
    {
        std::error_code ec;
        if (fs::equivalent(parent, workspace, ec)) return workspace;
        if (parent == parent.root_path()) break;
    }
#endif
    const auto relative = current.lexically_relative(workspace);
    return relative.empty() || *relative.begin() == ".." ? current.parent_path() : workspace;
}

const Names& CompletionIndex::get(const fs::path& workspace, const fs::path& current)
{
    using namespace std::chrono;
    const auto folder = lookupRoot(workspace, current);
    if (root != folder)
    {
        if (cancelled) *cancelled = true;
        root = folder;
        names.clear();
        refreshed = {};
    }
    if (pending.valid() && pending.wait_for(seconds(0)) == std::future_status::ready)
    {
        try
        {
            auto result = pending.get();
            if (root == scanning) names = std::move(result);
        }
        catch (const std::exception&) {} // Files may have disappeared during a scan.
    }
    const auto now = steady_clock::now();
    if (!pending.valid() && !root.empty() && (refreshed == steady_clock::time_point{} || now - refreshed > seconds(15)))
    {
        refreshed = now;
        scanning = root;
        try
        {
            cancelled = std::make_shared<std::atomic_bool>(false);
            // Own every input in the worker. A future from a packaged_task
            // can be dropped on shutdown even while a filesystem read blocks.
            std::packaged_task<Names()> scan([folder = root, stop = cancelled] {
                Names result;
                visitProject(folder, {}, {}, [&](const fs::path&, const Source& source) {
                    for (const auto& decl : source.declarations)
                    {
                        if (!decl.alias.empty()) result.try_emplace(decl.alias, decl.signature);
                        if (decl.exported || decl.name.find_first_of("() \t\r\n") != std::string::npos) continue;
                        result.try_emplace(decl.name, decl.signature);
                        if (result.size() >= 8192) return false;
                    }
                    return true;
                }, stop.get());
                return result;
            });
            auto future = scan.get_future();
            std::thread(std::move(scan)).detach();
            pending = std::move(future);
        }
        catch (const std::system_error&) {} // Use local completions if no worker is available.
    }
    return names;
}

std::vector<Match> search(const fs::path& root, const fs::path& current, const Source& buffer,
                          std::string_view name, Query query)
{
    std::vector<Match> result;
    auto collect = [&](const fs::path& file, const Source& doc) {
        if (query == Query::Definitions || query == Query::Symbols)
        {
            for (const auto& decl : doc.declarations)
            {
                if (decl.exported && (query != Query::Definitions || decl.alias.empty() || decl.alias != name)) continue;
                if (query == Query::Symbols || decl.name == name || decl.alias == name)
                    result.push_back({file, decl.range.line, decl.range.column, decl.signature});
            }
        }
        else
            for (auto span : doc.references(name, query == Query::Callers))
                result.push_back({file, span.line, span.column, std::string(name)});
    };
    collect(current, buffer);
    if (query != Query::Symbols)
        visitProject(lookupRoot(root, current), current, name, [&](const fs::path& file, const Source& source) {
            collect(file, source);
            return result.size() < 2000;
        });
    return result;
}
}
