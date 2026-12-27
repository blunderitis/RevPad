// Fuzzes EditorConfig parsing and file name matching with a real .editorconfig file.
// Input: the name of the file being opened, a line break, then the .editorconfig text.
#include <unistd.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

#include "editorconfig/editorconfig.h"

namespace
{
const std::filesystem::path& folder()
{
    static const auto path = [] {
        auto created = std::filesystem::temp_directory_path() / ("revpad-fuzz-" + std::to_string(getpid()));
        std::filesystem::create_directories(created);
        return created;
    }();
    return path;
}
} // namespace

// The library leaks a little memory on every syntax error, which would end each run at once.
extern "C" const char* __asan_default_options()
{
    return "detect_leaks=0";
}

extern "C" int LLVMFuzzerInitialize(int*, char***)
{
    folder();
    std::atexit([] {
        std::error_code ignored;
        std::filesystem::remove_all(folder(), ignored);
    });
    return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    const std::string_view input(reinterpret_cast<const char*>(data), size);
    const auto             split = input.find('\n');
    if (split == input.npos)
        return 0;
    std::string name(input.substr(0, split));
    std::replace(name.begin(), name.end(), '\0', '_');
    const auto config = input.substr(split + 1);
    std::ofstream(folder() / ".editorconfig", std::ios::binary).write(config.data(), static_cast<std::streamsize>(config.size()));

    auto handle = editorconfig_handle_init();
    if (editorconfig_parse((folder().string() + "/" + name).c_str(), handle) == 0)
        for (int i = 0; i < editorconfig_handle_get_name_value_count(handle); ++i)
        {
            const char *key = nullptr, *value = nullptr;
            editorconfig_handle_get_name_value(handle, i, &key, &value);
        }
    editorconfig_handle_destroy(handle);
    return 0;
}
