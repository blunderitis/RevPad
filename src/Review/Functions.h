#pragma once
#include "Session.h"
#include "../FunctionSignature.h"
#include <fstream>

namespace Review
{
struct Function
{
    fs::path file;
    int line;
    std::string label;
    std::string before, after;
};

// Compare complete declarations, including visibility, return types and
// receivers. Ordinary function search keeps the shorter display names.
inline std::string reviewPattern(const fs::path& file, std::string pattern, bool declarations)
{
    if (file.extension() == ".rs")
        pattern = R"(^[\t ]*(?:pub(?:\([^)]*\))?\s+)?(?:(?:async|const|unsafe)\s+)*fn\s+[^;{]+\{)";
    else if (file.extension() == ".go")
        pattern = R"(^[\t ]*func\s+(?:\([^)]*\)\s+)?\w+[^;{]*\{)";
    if (declarations)
    {
        const auto brace = pattern.rfind("\\{");
        if (brace != pattern.npos) pattern.replace(brace, 2, "[{;]");
    }
    return pattern;
}

// Keep offsets stable so matches in the scratch document can still be
// navigated in the source. Literal contents must not affect nesting.
inline void maskDelimiters(std::string& text)
{
    enum class State { Code, Comment, Block, Literal };
    State state = State::Code;
    char quote = 0;
    for (size_t i = 0; i < text.size(); ++i)
    {
        const auto c = text[i];
        const auto next = i + 1 < text.size() ? text[i + 1] : '\0';
        if (c == '\r' || c == '\n')
        {
            if (state == State::Comment || (state == State::Literal && quote != '`')) state = State::Code;
            continue;
        }
        if (state == State::Code)
        {
            if (c == '/' && next == '/') state = State::Comment;
            else if (c == '/' && next == '*') state = State::Block;
            else if (c == '"' || c == '`' || (c == '\'' && (i + 2 < text.size() && (text[i + 2] == '\'' || next == '\\'))))
            {
                state = State::Literal;
                quote = c;
            }
        }
        else if (state == State::Block && c == '*' && next == '/')
        {
            state = State::Code;
            ++i;
        }
        else if (state == State::Literal && c == quote)
            state = State::Code;
        else if (state == State::Literal && c == '\\' && quote != '`' && (next == quote || next == '\\'))
            ++i;
        else if (c == '{' || c == '}' || c == '(' || c == ')' || c == ';')
            text[i] = ' ';
    }
}

inline int pythonFunctionEnd(Scintilla::ScintillaCall& editor, int first)
{
    int last = first;
    const auto indentation = editor.LineIndentation(first - 1);
    for (auto line = first; line < editor.LineCount(); ++line)
    {
        const auto start = editor.LineIndentPosition(line);
        if (start >= editor.LineEndPosition(line) || editor.CharAt(start) == '#') continue;
        if (editor.LineIndentation(line) <= indentation) break;
        last = line + 1;
    }
    return last;
}

// Scintilla searches one line at a time. Join wrapped argument lists and
// opening braces in the scratch copy. Keep byte offsets intact for BraceMatch
// and translate back to the original line numbers for navigation.
class ReviewLines
{
    std::vector<size_t> joined;
    Scintilla::ScintillaCall& editor;

public:
    ReviewLines(Scintilla::ScintillaCall& scratch, const fs::path& file, std::string text) : editor(scratch)
    {
        if (supportsSignatures(file))
        {
            maskDelimiters(text);
            int depth = 0;
            size_t start = 0, header = 0;
            // Do not turn an unmatched parenthesis into a whole-file regex.
            constexpr size_t maxWrappedBytes = 4096;
            for (size_t i = 0; i < text.size(); ++i)
            {
                if (text[i] == '(') ++depth;
                if (text[i] == ')' && depth) --depth;
                if (text[i] == ';' || text[i] == '{' || text[i] == '}') depth = 0;
                if (text[i] != '\r' && text[i] != '\n') continue;
                const auto end = i;
                if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') ++i;
                const std::string_view line(text.data() + start, end - start);
                const auto begin = line.find_first_not_of(" \t");
                const auto next = text.find_first_not_of(" \t", i + 1);
                const bool brace = next < text.size() && text[next] == '{' && line.find(')') != line.npos;
                const bool directive = begin != line.npos && (line[begin] == '#' || line[begin] == '/');
                if ((depth || brace) && !directive && i - header < maxWrappedBytes)
                {
                    joined.push_back(end);
                    text[end] = ' ';
                    text[i] = ' ';
                }
                else
                {
                    depth = 0;
                    header = i + 1;
                }
                start = i + 1;
            }
        }
        editor.SetText(text.c_str());
        editor.SetStatus(Scintilla::Status::Ok);
    }

    int number(Scintilla::Position pos) const
    {
        auto extra = std::lower_bound(joined.begin(), joined.end(), static_cast<size_t>(pos)) - joined.begin();
        return static_cast<int>(editor.LineFromPosition(pos) + extra + 1);
    }
};

inline std::string signatureName(const fs::path& file, const std::string& declaration, std::string name)
{
    if (file.extension() == ".rs")
    {
        const auto fn = declaration.find("fn ");
        if (fn == declaration.npos) return {};
        const auto start = fn + 3;
        return declaration.substr(start, declaration.find_first_of(" (<", start) - start);
    }
    if (file.extension() == ".go")
    {
        auto start = declaration.find(' ');
        if (start == declaration.npos) return {};
        ++start;
        std::string receiver;
        if (declaration[start] == '(')
        {
            const auto end = declaration.find(')', start);
            if (end == declaration.npos) return {};
            const auto type = declaration.find_last_of(" (*", end) + 1;
            receiver = declaration.substr(type, end - type) + ".";
            start = declaration.find_first_not_of(' ', end + 1);
            if (start == declaration.npos) return {};
        }
        return receiver + declaration.substr(start, declaration.find_first_of(" ([", start) - start);
    }
    if (declaration.starts_with("return ") || declaration.starts_with("throw ") ||
        declaration.starts_with("new ") || declaration.starts_with("delete ")) return {};
    const auto paren = declaration.find('(');
    if (paren != declaration.npos)
    {
        auto prefix = declaration.substr(0, paren);
        FunctionSignature::Trim(prefix);
        const auto start = prefix.find_last_of(" *&");
        if (start != prefix.npos) return prefix.substr(start + 1);
    }
    return name;
}

template<typename Lookup>
std::vector<Function> changedSignatures(const std::vector<SignatureSource>& sources,
                                       Scintilla::ScintillaCall& scratch, Lookup lookup,
                                       const Scheme::Callers& callers = {})
{
    struct Signature { std::string text; int line; };
    using Groups = std::map<std::string, std::vector<Signature>>;
    std::vector<Function> result;
    scratch.SetUndoCollection(false);
    for (const auto& source : sources)
    {
        auto [definition, trim] = lookup(source.file);
        auto pattern = reviewPattern(source.file, std::move(definition), true);
        if (pattern.empty() && !Scheme::isFile(source.file)) continue;
        auto collect = [&](const std::string& text) {
            Groups groups;
            if (text.empty()) return groups;
            if (Scheme::isFile(source.file))
            {
                const Scheme::Source doc(text);
                for (const auto& decl : doc.declarations)
                    groups[(decl.exported ? "export " : "") + decl.name].push_back({decl.signature, decl.range.line});
                return groups;
            }
            ReviewLines lines(scratch, source.file, text);
            FunctionSignature::ForEach(scratch, pattern, {}, [&](auto pos, std::string name, std::string declaration) {
                if (declaration.ends_with(';')) declaration.pop_back();
                FunctionSignature::Trim(declaration);
                // Line breaks just inside the argument list become spaces.
                // Keep reformatting alone out of the comparison.
                const auto close = declaration.rfind(')');
                if (close != declaration.npos && close && declaration[close - 1] == ' ')
                    declaration.erase(close - 1, 1);
                const auto open = declaration.find('(');
                if (open != declaration.npos && declaration[open + 1] == ' ')
                    declaration.erase(open + 1, 1);
                auto key = signatureName(source.file, declaration, std::move(name));
                if (!key.empty())
                    groups[key].push_back({std::move(declaration), lines.number(pos)});
            }, true);
            return groups;
        };
        auto before = collect(source.before);
        auto after = collect(source.after);
        for (auto& [name, old] : before)
        {
            auto& current = after[name];
            // Cancel matching overloads before pairing changes. Several
            // unmatched overloads cannot be paired reliably by source order.
            std::erase_if(old, [&](const Signature& previous) {
                auto same = std::find_if(current.begin(), current.end(), [&](const Signature& candidate) {
                    return candidate.text == previous.text;
                });
                if (same == current.end()) return false;
                current.erase(same);
                return true;
            });
            if (old.size() == 1 && current.size() == 1)
            {
                result.push_back({source.file, current.front().line, "Changed   " + name,
                                  old.front().text, current.front().text});
                current.clear();
            }
            else
                for (const auto& signature : old)
                    result.push_back({source.file, 0, "Removed   " + name, signature.text, {}});
        }
        for (const auto& [name, current] : after)
            for (const auto& signature : current)
                result.push_back({source.file, signature.line, "Added   " + name, {}, signature.text});
    }
    if (!callers.empty())
    {
        std::vector<Function> affected;
        std::set<std::string> seen;
        for (const auto& change : result)
        {
            if (change.before.empty() || !Scheme::isFile(change.file)) continue;
            const Scheme::Source previous(change.before);
            if (previous.declarations.empty()) continue;
            const auto& decl = previous.declarations.front();
            const auto& name = decl.alias.empty() ? decl.name : decl.alias;
            if (auto match = callers.find(name); match != callers.end() && seen.insert(name).second)
                for (const auto& [file, line] : match->second)
                    affected.push_back({file, line, "Caller of " + name, change.before, change.after});
        }
        result.insert(result.end(), affected.begin(), affected.end());
    }
    return result;
}

template<typename Lookup>
std::vector<Function> changedFunctions(const Session& session, const Ranges& changes,
                                       Scintilla::ScintillaCall& scratch, Lookup lookup)
{
    std::vector<Function> result;
    scratch.SetUndoCollection(false);
    for (const auto& [file, ranges] : changes)
    {
        const auto path = session.root / file;
        if (!fs::is_regular_file(fs::symlink_status(path)) || fs::file_size(path) > GitOverlayMaxBytes) continue;
        auto [pattern, trim] = lookup(path);
        pattern = reviewPattern(file, std::move(pattern), false);
        if (pattern.empty() && !Scheme::isFile(file)) continue;
        std::ifstream input(path, std::ios::binary);
        std::string body{std::istreambuf_iterator<char>(input), {}};
        if (body.empty() || body.find('\0') != body.npos) continue;
        if (ranges.empty()) continue;
        if (Scheme::isFile(file))
        {
            const Scheme::Source doc(body);
            for (const auto& decl : doc.declarations)
                if (std::any_of(ranges.begin(), ranges.end(), [&](const auto& range) {
                        return range.first <= decl.range.last && range.second >= decl.range.line;
                    }))
                    result.push_back({file, decl.range.line, decl.signature, {}, {}});
            continue;
        }
        ReviewLines lines(scratch, file, body);
        FunctionSignature::ForEach(scratch, pattern, trim, [&](auto pos, std::string, std::string label) {
            auto first = lines.number(pos);
            int last = first;
            if (file.extension() == ".py" || file.extension() == ".pyw")
                last = pythonFunctionEnd(scratch, first);
            else
            {
                auto brace = static_cast<Scintilla::Position>(pos);
                while (brace < scratch.Length() && scratch.CharAt(brace) != '{' && scratch.CharAt(brace) != ';') ++brace;
                if (brace < scratch.Length() && scratch.CharAt(brace) == '{')
                {
                    const auto end = scratch.BraceMatch(brace, 0);
                    if (end >= 0) last = lines.number(end);
                }
            }
            for (const auto& [from, to] : ranges)
                if (from <= last && to >= first)
                {
                    result.push_back({file, first, std::move(label), {}, {}});
                    break;
                }
        });
    }
    return result;
}
}
