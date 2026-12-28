#pragma once

#include <chrono>
#include <memory>
#include <string>
#include <vector>

struct ClangDocument
{
    std::wstring path;
    std::string text;
};

struct ClangLocation
{
    std::wstring path;
    int line = 0;
    int column = 0;
    std::string preview;
};

// Access from one lookup worker at a time. The server and index survive lookups.
class ClangNavigation
{
public:
    ClangNavigation();
    ~ClangNavigation();
    std::vector<ClangLocation> Lookup(const std::wstring& workspace, const std::vector<ClangDocument>& documents,
                                     int line, int column, bool references, std::chrono::milliseconds loadingLimit);
private:
    struct Server;
    std::unique_ptr<Server> m_server;
};
