#include "../../src/UpdateManifest.h"
#include "../../src/RelatedFile.h"
#include "../../src/CompletionText.h"
#include "../../src/AnnotationKey.h"
#include "../../src/UndoText.h"
#include <functional>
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

static void includes()
{
    using enum RelatedType;
    std::vector<RelatedFileItem> items{{L"a.h", SystemInclude}, {L"z.h", UserInclude},
        {L"z.h", SystemInclude}, {L"z.h", UserInclude}, {L"b.h", UserInclude}};
    sortIncludes(items, std::less<>{}, std::equal_to<>{});
    check(items.size() == 4 && items[0].path == L"b.h" && items[1].path == L"z.h" &&
          items[1].type == UserInclude && items[2].path == L"a.h" && items[3].path == L"z.h" &&
          items[3].type == SystemInclude, "Include ordering or duplicate removal failed");
}

static void completion()
{
    std::wstring path;
    check(CompletionText::getRawPath(L"text\u3000C:\\path", path) && path == L"C:\\path",
          "A full-width space blocked path completion");
    check(!CompletionText::getRawPath(L"\u00e0:/path", path) && !CompletionText::getRawPath(L"C:relative", path) &&
          !CompletionText::getRawPath(L"abc:/path", path) && path == L"C:\\path", "Invalid drive prefix accepted");
    check(CompletionText::isWordChar('_') && CompletionText::isWordChar('a') &&
          !CompletionText::isWordChar(static_cast<char>(0x80)), "Incorrect completion word boundary");
}

static void annotationKeys()
{
    const auto is = [](const wchar_t* text, int number, AnnotationPart part) {
        const auto key = parseAnnotationKey(text);
        return key && key->number == number && key->part == part;
    };
    check(is(L"ann001regex", 1, AnnotationPart::Regex) && is(L"ann001text", 1, AnnotationPart::Text) &&
          is(L"ANN120Regex", 120, AnnotationPart::Regex) && is(L"Ann999TEXT", 999, AnnotationPart::Text),
          "Rejected a valid annotation key");
    check(!parseAnnotationKey(L"Style001") && !parseAnnotationKey(L"annotate") && !parseAnnotationKey(L"ann001other") &&
          !parseAnnotationKey(L"ann001regexp") && !parseAnnotationKey(L"ann001tex") && !parseAnnotationKey(L"ann0001text"),
          "Accepted an invalid annotation key");
    check(!parseAnnotationKey(L"") && !parseAnnotationKey(L"ann") && !parseAnnotationKey(L"ann1") &&
          !parseAnnotationKey(L"ann01") && !parseAnnotationKey(L"ann001") && !parseAnnotationKey(L"ann1text"),
          "Accepted a short annotation key");
    check(!parseAnnotationKey(L"annabcregex") && !parseAnnotationKey(L"ann-01regex") && !parseAnnotationKey(L"ann 01text") &&
          !parseAnnotationKey(L"ann01xtext") && !parseAnnotationKey(L"ann\u00e9\u00e9\u00e9regex") &&
          !parseAnnotationKey(L"ann\uff10\uff10\uff11regex") && !parseAnnotationKey(L"ann\u0660\u0660\u0661text"),
          "Accepted an annotation key without three ASCII digits");
    // The value follows the key in memory when a style file is loaded.
    check(!parseAnnotationKey(L"ann\0" L"12regex") && !parseAnnotationKey(L"ann1\0" L"xtext") &&
          !parseAnnotationKey(L"ann01\0" L"regex"), "Read an annotation key past its end");
}

static void undoText()
{
    std::string all;
    for (int byte = 0; byte < 256; ++byte) all += static_cast<char>(byte);
    for (const std::string& text : {std::string("q"), std::string("caf\xc3\xa9"), std::string("\xe6\x97\xa5"),
                                    std::string("\xf0\x9f\x8c\x99*\r\n"), all})
    {
        std::string decoded;
        const auto encoded = UndoText::encode(text);
        check(UndoText::decode(encoded, decoded) && decoded == text, "Undo text changed in a saved session or tab move");
        check(encoded.find(L'*') == encoded.npos, "Undo text contains the tab transfer separator");
    }
    std::string kept = "kept";
    // The first two are what RevPad 2.4 stored for "q" and for U+65E5, which it garbled.
    for (const auto* record : {L"cQ==", L"5Zal", L"", L"x:", L"x:7", L"x:7g", L"x:C3", L"71"})
        check(!UndoText::decode(record, kept) && kept == "kept", "Accepted an invalid undo record");
}

int main()
{
    try
    {
        updates();
        includes();
        completion();
        annotationKeys();
        undoText();
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
