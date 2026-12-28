#include "IncludeGraph.h"
#include <algorithm>
#include <cctype>
#include <deque>
#include <fstream>
#include <set>
#include <sstream>

namespace Includes
{
namespace fs = std::filesystem;
using Links = std::map<std::string, std::set<std::string>>;

static std::string Utf8(const fs::path& path)
{
    auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}

static fs::path PathFromUtf8(const std::string& text)
{
    return fs::path(std::u8string(text.begin(), text.end()));
}

std::string Key(const fs::path& path)
{
#ifdef _WIN32
    auto name = path.lexically_normal().generic_wstring();
    CharLowerBuffW(name.data(), static_cast<DWORD>(name.size()));
    return Utf8(fs::path(name));
#else
    return path.lexically_normal().generic_string();
#endif
}

static bool SkipDirectory(const fs::path& path)
{
#ifdef _WIN32
    return GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT;
#else
    std::error_code ec;
    return fs::is_symlink(path, ec);
#endif
}

bool Source(const fs::path& path)
{
    static const std::set<std::string> extensions = {
        ".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inl",
        ".inc", ".ipp", ".tpp", ".ixx", ".cppm", ".m", ".mm", ".rc"};
    auto ext = Key(path.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
    return extensions.contains(ext);
}

struct Include
{
    std::string name;
    bool         local;
};

// Strip comments before recognizing directives. Preserve quoted paths and join continued lines.
void ReadIncludes(std::istream& input, const std::atomic_bool& stop, const auto& visit)
{
    bool        block = false;
    std::string line, part;
    while (!stop && std::getline(input, part))
    {
        if (!part.empty() && part.back() == '\r')
            part.pop_back();
        line += part;
        if (!line.empty() && line.back() == '\\')
        {
            line.pop_back();
            continue;
        }
        std::string clean;
        char        quote = 0;
        for (size_t i = 0; i < line.size(); ++i)
        {
            char ch = line[i], next = i + 1 < line.size() ? line[i + 1] : 0;
            if (block)
            {
                if (ch == '*' && next == '/')
                {
                    block = false;
                    ++i;
                }
            }
            else if (quote)
            {
                clean += ch;
                if (ch == '\\' && next)
                    clean += line[++i];
                else if (ch == quote)
                    quote = 0;
            }
            else if (ch == '/' && next == '/')
                break;
            else if (ch == '/' && next == '*')
            {
                block = true;
                clean += ' ';
                ++i;
            }
            else
            {
                if (ch == '"' || ch == '\'')
                    quote = ch;
                clean += ch;
            }
        }
        line.clear();
        std::string_view text(clean);
        if (text.starts_with("\xef\xbb\xbf"))
            text.remove_prefix(3);
        auto trim = [&] { text.remove_prefix((std::min)(text.size(), text.find_first_not_of(" \t\f\v"))); };
        trim();
        if (!text.starts_with('#'))
            continue;
        text.remove_prefix(1);
        trim();
        if (text.starts_with("include_next")) text.remove_prefix(12);
        else if (text.starts_with("include")) text.remove_prefix(7);
        else if (text.starts_with("import")) text.remove_prefix(6);
        else continue;
        trim();
        bool local = text.starts_with('"');
        if (!local && !text.starts_with('<'))
            continue;
        auto end = text.find(local ? '"' : '>', 1);
        if (end != text.npos && end > 1)
            visit(Include{std::string(text.substr(1, end - 1)), local});
    }
}

Graph Scan(const fs::path& root, const fs::path& active, const Buffers& edits, const std::atomic_bool& stop)
{
    Graph                                             graph;
    std::map<std::string, fs::path> files;
    std::map<std::string, std::string> labels;
    std::map<std::string, std::vector<std::string>> byName;
    std::deque<std::string>                          queue;
    std::set<std::string>                            scheduled;
    auto                                              schedule = [&](const std::string& key) { if (scheduled.insert(key).second) queue.push_back(key); };
    auto                                              add      = [&](const fs::path& path) {
        auto key = Key(path.lexically_relative(root));
        if (files.emplace(key, path).second)
        {
            labels[key] = Utf8(path.lexically_relative(root));
            byName[Key(path.filename())].push_back(key);
            if (Source(path))
                schedule(key);
        }
        return key;
    };
    auto center = add(active);
    schedule(center);
    std::error_code                  ec;
    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
    while (!stop && it != end)
    {
        const auto path = it->path();
        if (it->is_directory(ec))
        {
            auto       name = Key(path.filename());

            if (name == ".git" || name == ".svn" || name == ".vs" || SkipDirectory(path))
                it.disable_recursion_pending();
        }
        else if (it->is_regular_file(ec))
            add(path);
        it.increment(ec);
        if (ec)
            graph.incomplete = true;
    }
    Links out, in;
    while (!stop && !queue.empty())
    {
        auto key = queue.front();
        queue.pop_front();
        auto link = [&](const Include& include) {
            auto         token = PathFromUtf8(include.name);
            auto         suffix = Key(token);
            std::string target;
            if (include.local)
            {
                auto adjacent = Key(PathFromUtf8(key).parent_path() / token);
                if (files.contains(adjacent))
                    target = adjacent;
            }
            if (target.empty())
            {
                auto candidates = byName.find(Key(token.filename()));
                if (candidates != byName.end())
                    for (const auto& candidate : candidates->second)
                        if (candidate == suffix || candidate.ends_with("/" + suffix))
                        {
                            if (!target.empty())
                            {
                                target.clear();
                                break;
                            }
                            target = candidate;
                        }
            }
            if (target.empty())
            {
                auto spelling  = include.local ? "\"" + include.name + "\"" : "<" + include.name + ">";
                target         = ":" + spelling;
                labels[target] = spelling;
            }
            else
                schedule(target);
            out[key].insert(target);
            in[target].insert(key);
        };
        auto edited = edits.find(Key(files.at(key)));
        if (edited != edits.end())
        {
            std::istringstream input(edited->second);
            ReadIncludes(input, stop, link);
        }
        else
        {
            std::ifstream input(fs::path(files.at(key)), std::ios::binary);
            if (input)
                ReadIncludes(input, stop, link);
            else
                graph.incomplete = true;
        }
    }
    if (stop)
        return {};
    std::map<std::string, int> levels{{center, 0}};
    auto                        traverse = [&](const Links& links, int sign) {
        std::deque<std::pair<std::string, int>> pending{{center, 0}};
        std::set<std::string>                   seen{center};
        while (!stop && !pending.empty())
        {
            auto [key, depth] = pending.front();
            pending.pop_front();
            auto next = links.find(key);
            if (next == links.end())
                continue;
            for (const auto& child : next->second)
                if (seen.insert(child).second)
                {
                    levels.try_emplace(child, sign * (depth + 1));
                    pending.emplace_back(child, depth + 1);
                }
        }
    };
    traverse(in, -1);
    traverse(out, 1);
    std::map<std::string, size_t> indices;
    for (const auto& [key, level] : levels)
    {
        indices[key] = graph.nodes.size();
        auto file    = files.find(key);
        graph.nodes.push_back({labels.at(key), file == files.end() ? fs::path{} : file->second, level});
    }
    for (const auto& [from, targets] : out)
        if (indices.contains(from))
            for (const auto& to : targets)
                if (indices.contains(to))
                    graph.edges.emplace_back(indices.at(from), indices.at(to));
    return graph;
}

}
