#pragma once

#include <atomic>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace Includes
{
using Buffers = std::map<std::string, std::string>;
struct Node { std::string name; std::filesystem::path path; int level = 0; };
struct Graph
{
    std::vector<Node> nodes;
    std::vector<std::pair<size_t, size_t>> edges;
    bool incomplete = false;
};

std::string Key(const std::filesystem::path& path);
Graph Scan(const std::filesystem::path& root, const std::filesystem::path& active,
           const Buffers& edits, const std::atomic_bool& stop);
}
