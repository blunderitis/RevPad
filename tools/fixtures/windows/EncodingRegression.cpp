#include "TextEncoding.h"

#include <windows.h>
#include <editorconfig/editorconfig.h>

#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace std::string_literals;
using TextEncoding::Result;

namespace
{
constexpr size_t blockSize = 128 * 1024;
int              failures  = 0;

void check(bool ok, const std::string& what)
{
    if (ok)
        return;
    ++failures;
    std::printf("FAILED: %s\n", what.c_str());
}

Result encode(const std::string& text, int codepage, std::string& bytes, bool bom = false)
{
    bytes.clear();
    return TextEncoding::Encode(text, codepage, bom, [&](std::string_view block) {
        bytes += block;
        return true;
    });
}

std::string read(TextEncoding::Reader& reader, std::string_view bytes)
{
    // The same loop as the document loader, which ends on the first short read.
    std::string text;
    while (true)
    {
        const auto block = bytes.substr(0, blockSize);
        bytes.remove_prefix(block.size());
        text += reader.Read(block, block.size() < blockSize);
        if (block.size() < blockSize)
            return text;
    }
}

std::string read(std::string_view bytes, int codepage)
{
    TextEncoding::Reader reader(codepage);
    return read(reader, bytes);
}

void roundTrip(const std::string& name, const std::string& text, int codepage, bool bom = false)
{
    std::string bytes;
    const auto  label = name + " in code page " + std::to_string(codepage);
    check(encode(text, codepage, bytes, bom) == Result::Ok, label + " could not be saved");
    check(!bytes.empty(), label + " was saved as an empty file");
    check(read(bytes, codepage) == text, label + " changed after saving and reloading");
}

void unicodeFormats()
{
    const auto text = "Gr\xc3\xbc\xc3\x9f" "e \xf0\x9f\x8c\x99 ab\r\n"s;
    for (int codepage : {CP_UTF8, 1200, 1201, 12000, 12001})
    {
        std::string bytes;
        roundTrip("Mixed text", text, codepage, true);
        encode(text, codepage, bytes, true);
        TextEncoding::Reader reader(CP_UTF8, nullptr);
        check(read(reader, bytes) == text && reader.Codepage() == codepage && reader.HasBom(),
              "Byte-order mark not recognized for " + std::to_string(codepage));

        // Move a surrogate pair across the block boundary one byte at a time.
        for (size_t padding = blockSize - 8; padding <= blockSize + 2; ++padding)
        {
            const size_t width = codepage == CP_UTF8 ? 1 : codepage >= 12000 ? 4 : 2;
            roundTrip("Boundary text", std::string(padding / width, 'a') + "\xf0\x9f\x8c\x99z", codepage, true);
            roundTrip("Large buffer", std::string(padding, 'a') + "\xf0\x9f\x8c\x99z", codepage, true);
        }
    }

    std::string bytes;
    encode("\xf0\x9f\x8c\x99" "ab", 12000, bytes);
    check(bytes == "\xff\xfe\0\0\x19\xf3\x01\0a\0\0\0b\0\0\0"s, "UTF-32 output has the wrong length");
    check(read("a\0b"s, 1200) == "a\xef\xbf\xbd", "A truncated UTF-16 file lost its last byte silently");
    check(read("", 1200).empty(), "An empty file produced text");
    check(encode("", 1252, bytes) == Result::Ok && bytes.empty(), "An empty document could not be saved");
}

void codepages()
{
    if (IsValidCodePage(54936))
    {
        roundTrip("GB18030 text", "hello \xe6\x97\xa5\xe6\x9c\xac \xf0\x9f\x8c\x99", 54936);
        for (size_t padding = blockSize - 4; padding <= blockSize; ++padding)
            roundTrip("GB18030 boundary text", std::string(padding, 'a') + "\xf0\x9f\x8c\x99z", 54936);
    }
    roundTrip("UTF-7 text", "caf\xc3\xa9 \xe6\x97\xa5", 65000);
    if (IsValidCodePage(932))
        for (size_t padding : {blockSize - 1, blockSize})
            roundTrip("Shift-JIS boundary text", std::string(padding, 'a') + "\xe6\x97\xa5z", 932);
    if (IsValidCodePage(50220))
    {
        std::string lines;
        while (lines.size() < 3 * blockSize)
            lines += "\xe6\x97\xa5\xe6\x9c\xac\r\n";
        roundTrip("ISO-2022-JP lines", lines, 50220);
    }

    // Opening and saving a file must not refuse or alter any of its bytes.
    std::string all;
    for (int ch = 0; ch < 256; ++ch)
        all += static_cast<char>(ch);
    std::string saved;
    check(encode(read(all, 1252), 1252, saved) == Result::Ok && saved == all, "Windows-1252 bytes changed on save");

    for (const auto& text : {"\xc5\x81"s, "\xc3\xa9 \xe6\x97\xa5"s, "\xf0\x9f\x8c\x99"s})
    {
        check(!TextEncoding::CanEncode(text, 1252), "Lossy Windows-1252 save was accepted");
        check(encode(text, 1252, saved) == Result::Unrepresentable && saved.empty(), "A lossy save wrote data");
    }
    check(!TextEncoding::CanEncode("\xc3\xa9", 20127), "US-ASCII accepted an accented letter");
    check(TextEncoding::CanEncode("caf\xc3\xa9", 1252), "Windows-1252 rejected an accented letter");
    check(TextEncoding::Encode("text", 1200, false, [](std::string_view) { return false; }) == Result::WriteFailed,
          "A write error was ignored");
}

void detection()
{
    const auto latin = [](std::string_view) { return 1252; };
    const auto open  = [&](const std::string& bytes, int ascii, int expected, const std::string& text, const char* what) {
        TextEncoding::Reader reader(ascii, latin);
        check(read(reader, bytes) == text && reader.Codepage() == expected, what);
    };
    open("plain\r\n", CP_UTF8, CP_UTF8, "plain\r\n", "ASCII ignored the UTF-8 preference");
    open("plain\r\n", 1252, 1252, "plain\r\n", "ASCII ignored the ANSI preference");
    open("caf\xe9", CP_UTF8, 1252, "caf\xc3\xa9", "Windows-1252 text was not detected");
    // The deciding character can come after the first block.
    const std::string ascii(blockSize + 100, 'a');
    open(ascii + "caf\xc3\xa9", 1252, CP_UTF8, ascii + "caf\xc3\xa9", "UTF-8 after an ASCII block was misread");
    open(ascii + "caf\xe9", CP_UTF8, 1252, ascii + "caf\xc3\xa9", "Windows-1252 after an ASCII block was misread");
    const std::string edge(blockSize - 1, 'a');
    open(edge + "\xc3\xa9", 1252, CP_UTF8, edge + "\xc3\xa9", "UTF-8 split between blocks was misread");
    open("a\0b\0c\0"s, CP_UTF8, 1200, "abc", "UTF-16 without a byte-order mark was not detected");

    TextEncoding::Reader reload(1200);
    check(read(reload, "\xff\xfe" "a\0"s) == "a" && reload.HasBom(), "Reloading lost the byte-order mark");
    TextEncoding::Reader tail(CP_UTF8, TextEncoding::Reader::From::Middle);
    check(read(tail, "\xef\xbb\xbf") == "\xef\xbb\xbf" && !tail.HasBom(), "Appended text was treated as a new file");
}

void editorConfig()
{
    // No Windows ANSI code page holds all of these characters.
    const auto folder = std::filesystem::temp_directory_path() /
                        (L"revpad-\u65e5\u0141\u05d0-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(folder);
    std::ofstream(folder / L".editorconfig") << "root = true\n[*]\ncharset = utf-8-bom\n"
        // The last byte of \u00e0 is 0xa0, a no-break space in many code pages.
        << "[\xc3\xa0;b.txt]\nnote = voil\xc3\xa0 \n";
    const auto setting = [&](const wchar_t* file, std::string_view wanted) {
        const auto  path   = (folder / file).u8string();
        auto        handle = editorconfig_handle_init();
        std::string result;
        if (editorconfig_parse(reinterpret_cast<const char*>(path.c_str()), handle) == 0)
            for (int i = 0; i < editorconfig_handle_get_name_value_count(handle); ++i)
            {
                const char *name = nullptr, *value = nullptr;
                editorconfig_handle_get_name_value(handle, i, &name, &value);
                if (name == wanted)
                    result = value;
            }
        editorconfig_handle_destroy(handle);
        return result;
    };
    check(setting(L"a.txt", "charset") == "utf-8-bom", "EditorConfig was not found in a folder with a Unicode name");
    check(setting(L"\u00e0;b.txt", "note") == "voil\xc3\xa0", "EditorConfig treated part of a UTF-8 character as whitespace");
    std::error_code ignored;
    std::filesystem::remove(folder / L".editorconfig", ignored);
    std::filesystem::remove(folder, ignored);
}
} // namespace

int main()
{
    unicodeFormats();
    codepages();
    detection();
    editorConfig();
    std::puts(failures ? "Encoding tests failed" : "Encoding tests passed");
    return failures != 0;
}
