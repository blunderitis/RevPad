#include "../../src/UpdateManifest.h"
#include <iostream>
#include <stdexcept>

static void check(bool result, const char* message)
{
    if (!result) throw std::runtime_error(message);
}

static void updates()
{
    std::string manifest = "2.3.0.0\r\n";
    for (const auto* platform : {"x64", "x86", "arm64"})
    {
        const auto name = std::string("RevPad-2.3-") + platform + ".msi";
        manifest += "https://github.com/blunderitis/RevPad/releases/download/v2.3/" + name + "\r\n" + name + "\r\n";
    }
    for (size_t arch = 0; arch < 3; ++arch)
    {
        const auto update = Updates::parse(manifest, arch);
        check(update && update->version == Updates::Version{2,3,0,0}, "Wrong update version");
        check(update->filename.ends_with(std::array{"x64.msi", "x86.msi", "arm64.msi"}[arch]), "Wrong installer");
    }
    check(!Updates::parse(manifest, 3) && !Updates::parse(manifest.substr(0, manifest.size() - 6), 2),
          "Accepted a missing installer");
    check(!Updates::parse("invalid" + manifest, 0) && !Updates::parse(std::string(8193, '0'), 0),
          "Accepted an invalid version file");
    manifest.replace(manifest.find("x64"), 3, "x86");
    check(!Updates::parse(manifest, 0), "Accepted an installer for a different platform");
}

int main()
{
    try
    {
        updates();
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
