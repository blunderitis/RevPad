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
};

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
        if (file.extension() == ".rs")
            pattern = R"(^[\t ]*(?:pub(?:\([^)]*\))?\s+)?(?:(?:async|const|unsafe)\s+)*fn\s+[^;{]+\{)";
        if (file.extension() == ".go")
            pattern = R"(^[\t ]*func\s+(?:\([^)]*\)\s+)?\w+[^;{]*\{)";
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
                    result.push_back({file, static_cast<int>(first + 1), std::move(label)});
                    break;
                }
        });
    }
    return result;
}
}
