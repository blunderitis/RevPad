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
                                       Scintilla::ScintillaCall& scratch, Lookup lookup)
{
    struct Signature { std::string text; int line; };
    using Groups = std::map<std::string, std::vector<Signature>>;
    std::vector<Function> result;
    scratch.SetUndoCollection(false);
    for (const auto& source : sources)
    {
        auto [definition, trim] = lookup(source.file);
        auto pattern = reviewPattern(source.file, std::move(definition), true);
        if (pattern.empty()) continue;
        auto collect = [&](const std::string& text) {
            Groups groups;
            if (text.empty()) return groups;
            scratch.SetText(text.c_str());
            scratch.SetStatus(Scintilla::Status::Ok);
            FunctionSignature::ForEach(scratch, pattern, {}, [&](auto pos, std::string name, std::string declaration) {
                if (declaration.ends_with(';')) declaration.pop_back();
                FunctionSignature::Trim(declaration);
                auto key = signatureName(source.file, declaration, std::move(name));
                if (!key.empty())
                    groups[key].push_back({std::move(declaration), static_cast<int>(scratch.LineFromPosition(pos) + 1)});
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
        if (pattern.empty()) continue;
        std::ifstream input(path, std::ios::binary);
        std::string body{std::istreambuf_iterator<char>(input), {}};
        if (body.empty() || body.find('\0') != body.npos) continue;
        if (ranges.empty()) continue;
        scratch.SetText(body.c_str());
        scratch.SetStatus(Scintilla::Status::Ok);
        FunctionSignature::ForEach(scratch, pattern, trim, [&](auto pos, std::string, std::string label) {
            auto first = scratch.LineFromPosition(pos);
            auto brace = body.find('{', static_cast<size_t>(pos));
            auto end = brace == body.npos ? -1 : scratch.BraceMatch(static_cast<Scintilla::Position>(brace), 0);
            auto last = end < 0 ? first : scratch.LineFromPosition(end);
            for (const auto& [from, to] : ranges)
                if (from <= last + 1 && to >= first + 1)
                {
                    result.push_back({file, static_cast<int>(first + 1), std::move(label), {}, {}});
                    break;
                }
        });
    }
    return result;
}
}
