#pragma once

#include "../Indentation.h"
#include <gio/gio.h>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Scintilla { class ScintillaCall; enum class EndOfLine; }

namespace RevPad
{
enum class Encoding { Utf8, Utf8Bom, Utf16LE, Utf16BE, Utf32LE, Utf32BE, Latin1, Utf16LEPlain, Utf16BEPlain, Windows1252, Utf32LEPlain, Utf32BEPlain };
}
using RevPad::Encoding;

struct FileRules
{
    bool useTabs = false, trim = false, finalNewline = false;
    int tabWidth = Indentation::defaultWidth, indent = 0;
    std::optional<Scintilla::EndOfLine> eol;
    std::optional<Encoding> encoding;
};

struct SaveEdits
{
    std::vector<std::pair<size_t,size_t>> spaces;
    std::string newline;
    void apply(Scintilla::ScintillaCall& editor) const;
};

FileRules fileRules(GFile* file);
void applyIndentSettings(Scintilla::ScintillaCall& editor, const FileRules& rules);
SaveEdits prepareSave(std::string& text, const FileRules& rules, Scintilla::EndOfLine eol, Scintilla::ScintillaCall& editor);
const std::vector<Encoding>& availableEncodings(bool reload = false);
bool knownEncoding(Encoding encoding);
const char* encodingName(Encoding encoding);
bool decodeFile(std::string& bytes, Encoding& encoding, GError** error, std::optional<Encoding> hint = {});
bool encodeFile(std::string& text, Encoding encoding, GError** error);
Scintilla::EndOfLine detectEndOfLine(std::string_view text);
bool loadText(GFile* file, std::string& text, Encoding& encoding, gchar** etag, GError** error, std::string* digest = nullptr,
              std::optional<Encoding> hint = {});
std::string contentDigest(std::string_view bytes);
