#pragma once

#include <gtk/gtk.h>
#include "../ClangProtocol.h"
#include <chrono>
#include <memory>
#include <string>
#include <vector>

enum class LookupKind { Definition, References, CorrespondingFile };

struct SourceBuffer { std::string uri, text; };
struct SourceLocation { std::string uri; int line, character; };

class ClangLookup
{
public:
    explicit ClangLookup(std::chrono::milliseconds loadingLimit = ClangProtocol::requestTimeout);
    ~ClangLookup();

    // Locations use zero-based lines and UTF-16 columns (the LSP default).
    bool lookup(GtkWindow* parent, const std::string& root, std::vector<SourceBuffer> buffers,
                int line, int character, LookupKind kind, SourceLocation& destination);
private:
    struct State;
    std::shared_ptr<State> state;
};
