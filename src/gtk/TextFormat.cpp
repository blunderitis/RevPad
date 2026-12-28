#include "TextFormat.h"
#include "DocumentFile.h"
#include "EncodingDetection.h"
#include "../EditorHistory.h"
#include <editorconfig/editorconfig.h>

namespace
{
struct Format { Encoding encoding; std::string_view bom; const char* charset; };
constexpr Format formats[] = {
    {Encoding::Utf8, "", "UTF-8"},
    {Encoding::Utf8Bom, "\xEF\xBB\xBF", "UTF-8"},
    {Encoding::Utf16LE, "\xFF\xFE", "UTF-16LE"},
    {Encoding::Utf16BE, "\xFE\xFF", "UTF-16BE"},
    {Encoding::Utf32LE, {"\xFF\xFE\0\0", 4}, "UTF-32LE"},
    {Encoding::Utf32BE, {"\0\0\xFE\xFF", 4}, "UTF-32BE"},
    {Encoding::Latin1, "", "ISO-8859-1"},
    {Encoding::Windows1252, "", "WINDOWS-1252"},
    {Encoding::Utf16LEPlain, "", "UTF-16LE"},
    {Encoding::Utf16BEPlain, "", "UTF-16BE"},
    {Encoding::Utf32LEPlain, "", "UTF-32LE"},
    {Encoding::Utf32BEPlain, "", "UTF-32BE"},
    // Additional encodings use their Windows code page as the persisted identifier.
    {static_cast<Encoding>(37), "", "IBM037"},
    {static_cast<Encoding>(437), "", "CP437"},
    {static_cast<Encoding>(500), "", "CP500"},
    {static_cast<Encoding>(708), "", "ASMO-708"},
    {static_cast<Encoding>(720), "", "CP720"},
    {static_cast<Encoding>(737), "", "CP737"},
    {static_cast<Encoding>(775), "", "CP775"},
    {static_cast<Encoding>(850), "", "CP850"},
    {static_cast<Encoding>(852), "", "CP852"},
    {static_cast<Encoding>(855), "", "CP855"},
    {static_cast<Encoding>(857), "", "CP857"},
    {static_cast<Encoding>(858), "", "CP858"},
    {static_cast<Encoding>(860), "", "CP860"},
    {static_cast<Encoding>(861), "", "CP861"},
    {static_cast<Encoding>(862), "", "CP862"},
    {static_cast<Encoding>(863), "", "CP863"},
    {static_cast<Encoding>(864), "", "CP864"},
    {static_cast<Encoding>(865), "", "CP865"},
    {static_cast<Encoding>(866), "", "CP866"},
    {static_cast<Encoding>(869), "", "CP869"},
    {static_cast<Encoding>(870), "", "CP870"},
    {static_cast<Encoding>(874), "", "CP874"},
    {static_cast<Encoding>(875), "", "CP875"},
    {static_cast<Encoding>(932), "", "CP932"},
    {static_cast<Encoding>(936), "", "CP936"},
    {static_cast<Encoding>(949), "", "CP949"},
    {static_cast<Encoding>(950), "", "CP950"},
    {static_cast<Encoding>(1026), "", "CP1026"},
    {static_cast<Encoding>(1047), "", "CP1047"},
    {static_cast<Encoding>(1140), "", "CP1140"},
    {static_cast<Encoding>(1141), "", "CP1141"},
    {static_cast<Encoding>(1142), "", "CP1142"},
    {static_cast<Encoding>(1143), "", "CP1143"},
    {static_cast<Encoding>(1144), "", "CP1144"},
    {static_cast<Encoding>(1145), "", "CP1145"},
    {static_cast<Encoding>(1146), "", "CP1146"},
    {static_cast<Encoding>(1147), "", "CP1147"},
    {static_cast<Encoding>(1148), "", "CP1148"},
    {static_cast<Encoding>(1149), "", "CP1149"},
    {static_cast<Encoding>(1250), "", "WINDOWS-1250"},
    {static_cast<Encoding>(1251), "", "WINDOWS-1251"},
    {static_cast<Encoding>(1253), "", "WINDOWS-1253"},
    {static_cast<Encoding>(1254), "", "WINDOWS-1254"},
    {static_cast<Encoding>(1255), "", "WINDOWS-1255"},
    {static_cast<Encoding>(1256), "", "WINDOWS-1256"},
    {static_cast<Encoding>(1257), "", "WINDOWS-1257"},
    {static_cast<Encoding>(1258), "", "WINDOWS-1258"},
    {static_cast<Encoding>(1361), "", "CP1361"},
    {static_cast<Encoding>(10000), "", "MACINTOSH"},
    {static_cast<Encoding>(10007), "", "MAC-CYRILLIC"},
    {static_cast<Encoding>(20127), "", "US-ASCII"},
    {static_cast<Encoding>(20866), "", "KOI8-R"},
    {static_cast<Encoding>(20932), "", "EUC-JP"},
    {static_cast<Encoding>(21866), "", "KOI8-U"},
    {static_cast<Encoding>(28592), "", "ISO-8859-2"},
    {static_cast<Encoding>(28593), "", "ISO-8859-3"},
    {static_cast<Encoding>(28594), "", "ISO-8859-4"},
    {static_cast<Encoding>(28595), "", "ISO-8859-5"},
    {static_cast<Encoding>(28596), "", "ISO-8859-6"},
    {static_cast<Encoding>(28597), "", "ISO-8859-7"},
    {static_cast<Encoding>(28598), "", "ISO-8859-8"},
    {static_cast<Encoding>(28599), "", "ISO-8859-9"},
    {static_cast<Encoding>(28603), "", "ISO-8859-13"},
    {static_cast<Encoding>(28605), "", "ISO-8859-15"},
    {static_cast<Encoding>(50220), "", "ISO-2022-JP"},
    {static_cast<Encoding>(50225), "", "ISO-2022-KR"},
    {static_cast<Encoding>(51936), "", "EUC-CN"},
    {static_cast<Encoding>(51949), "", "EUC-KR"},
    {static_cast<Encoding>(51950), "", "EUC-TW"},
    {static_cast<Encoding>(52936), "", "HZ"},
    {static_cast<Encoding>(54936), "", "GB18030"},
    {static_cast<Encoding>(65000), "", "UTF-7"},

};

bool convert(std::string& bytes, size_t skip, const char* from, const char* to, GError** error)
{
    gsize consumed = 0, written = 0;
    auto* converted = g_convert(bytes.data() + skip, bytes.size() - skip, to, from, &consumed, &written, error);
    if (!converted)
        return false;
    if (consumed != bytes.size() - skip)
    {
        g_free(converted);
        g_set_error_literal(error, G_CONVERT_ERROR, G_CONVERT_ERROR_PARTIAL_INPUT, "Incomplete character at end of file.");
        return false;
    }
    bytes.assign(converted, written);
    g_free(converted);
    return true;
}
}

const std::vector<Encoding>& availableEncodings(bool reload)
{
    struct Choices { std::vector<Encoding> all, readers; };
    static const auto choices = [] {
        Choices result;
        for (const auto& format : formats)
        {
            auto reader = g_iconv_open("UTF-8", format.charset);
            if (reader == reinterpret_cast<GIConv>(-1)) continue;
            g_iconv_close(reader);
            auto writer = g_iconv_open(format.charset, "UTF-8");
            if (writer == reinterpret_cast<GIConv>(-1)) continue;
            g_iconv_close(writer);
            result.all.push_back(format.encoding);
            if (format.bom.empty()) result.readers.push_back(format.encoding);
        }
        return result;
    }();
    return reload ? choices.readers : choices.all;
}

bool knownEncoding(Encoding encoding)
{
    for (const auto& format : formats)
        if (format.encoding == encoding) return true;
    return false;
}

const char* encodingName(Encoding encoding)
{
    if (encoding == Encoding::Utf32LEPlain) return "UTF-32LE (no BOM)";
    if (encoding == Encoding::Utf32BEPlain) return "UTF-32BE (no BOM)";
    if (encoding == Encoding::Utf16LEPlain) return "UTF-16LE (no BOM)";
    if (encoding == Encoding::Utf16BEPlain) return "UTF-16BE (no BOM)";
    if (encoding == Encoding::Utf8Bom)
        return "UTF-8 BOM";
    for (const auto& format : formats)
        if (encoding == format.encoding)
            return format.charset;
    return "UTF-8";
}

bool decodeFile(std::string& bytes, Encoding& encoding, GError** error, std::optional<Encoding> hint)
{
    // The UTF-16LE signature is also the first half of the UTF-32LE signature.
    const Format* signature = nullptr;
    for (const auto& format : formats)
        if (!format.bom.empty() && bytes.starts_with(format.bom) &&
            (!signature || format.bom.size() > signature->bom.size()))
            signature = &format;
    if (signature)
    {
        encoding = signature->encoding;
        if (encoding == Encoding::Utf8Bom)
        {
            bytes.erase(0, signature->bom.size());
            return true;
        }
        return convert(bytes, signature->bom.size(), signature->charset, "UTF-8", error);
    }
    encoding = Encoding::Utf8;
    for (const auto& format : formats)
        if (hint == format.encoding && format.bom.empty() && format.encoding != Encoding::Utf8)
        {
            encoding = format.encoding;
            return convert(bytes, 0, format.charset, "UTF-8", error);
        }
    if (!hint && !g_utf8_validate(bytes.data(), bytes.size(), nullptr))
    {
        std::string_view charset = detectCharset(bytes);
        if (charset == "Shift_JIS") charset = "CP932";
        else if (charset == "Big5" || charset == "BIG5-CP950") charset = "CP950";
        else if (charset == "GB2312" || charset == "GBK") charset = "CP936";
        else if (charset == "IBM866") charset = "CP866";
        else if (charset == "windows-874") charset = "CP874";
        for (const auto& format : formats)
        {
            if (!format.bom.empty() || g_ascii_strcasecmp(format.charset, charset.data()) != 0) continue;
            if (convert(bytes, 0, format.charset, "UTF-8", nullptr))
                encoding = format.encoding;
            break;
        }
    }
    return true;
}

bool encodeFile(std::string& text, Encoding encoding, GError** error)
{
    for (const auto& format : formats)
    {
        if (format.encoding != encoding)
            continue;
        if (encoding != Encoding::Utf8 && encoding != Encoding::Utf8Bom &&
            !convert(text, 0, "UTF-8", format.charset, error))
            return false;
        text.insert(0, format.bom);
        return true;
    }
    g_set_error_literal(error, G_CONVERT_ERROR, G_CONVERT_ERROR_NO_CONVERSION, "Unknown document encoding.");
    return false;
}

Scintilla::EndOfLine detectEndOfLine(std::string_view text)
{
    auto pos = text.find_first_of("\r\n");
    if (pos == text.npos || text[pos] == '\n')
        return Scintilla::EndOfLine::Lf;
    return text.substr(pos).starts_with("\r\n") ? Scintilla::EndOfLine::CrLf : Scintilla::EndOfLine::Cr;
}

FileRules fileRules(GFile* file)
{
    FileRules rules;
    if (!file)
        return rules;
    auto* path = g_file_get_path(file);
    auto handle = editorconfig_handle_init();
    if (path && handle && editorconfig_parse(path, handle) == 0)
    {
        for (int i = 0; i < editorconfig_handle_get_name_value_count(handle); ++i)
        {
            const char *name, *raw;
            editorconfig_handle_get_name_value(handle, i, &name, &raw);
            std::string_view key(name), value(raw);
            if (key == "indent_style" && (value == "tab" || value == "space"))
                rules.useTabs = value == "tab";
            else if (key == "indent_size")
                rules.indent = Indentation::parseWidth(value).value_or(0);
            else if (key == "tab_width")
                rules.tabWidth = Indentation::parseWidth(value).value_or(Indentation::defaultWidth);
            else if (key == "trim_trailing_whitespace") rules.trim = value == "true";
            else if (key == "insert_final_newline") rules.finalNewline = value == "true";
            else if (key == "charset")
            {
                if (value == "utf-8") rules.encoding = Encoding::Utf8;
                if (value == "utf-8-bom") rules.encoding = Encoding::Utf8Bom;
                if (value == "utf-16le") rules.encoding = Encoding::Utf16LEPlain;
                if (value == "utf-16be") rules.encoding = Encoding::Utf16BEPlain;
                if (value == "latin1") rules.encoding = Encoding::Latin1;
            }
            else if (key == "end_of_line")
            {
                if (value == "lf") rules.eol = Scintilla::EndOfLine::Lf;
                if (value == "crlf") rules.eol = Scintilla::EndOfLine::CrLf;
                if (value == "cr") rules.eol = Scintilla::EndOfLine::Cr;
            }
        }
    }
    if (handle)
        editorconfig_handle_destroy(handle);
    g_free(path);
    return rules;
}

void applyIndentSettings(Scintilla::ScintillaCall& editor, const FileRules& rules)
{
    editor.SetTabWidth(rules.tabWidth);
    editor.SetIndent(rules.indent);
    editor.SetUseTabs(rules.useTabs);
    if (rules.eol)
        editor.SetEOLMode(*rules.eol);
}

SaveEdits prepareSave(std::string& text, const FileRules& rules, Scintilla::EndOfLine eol, Scintilla::ScintillaCall& editor)
{
    SaveEdits edits;
    if (rules.trim)
    {
        size_t output = 0;
        size_t start = 0;
        const auto lines = editor.LineCount();
        for (Scintilla::Line row = 0; row < lines; ++row)
        {
            auto end = static_cast<size_t>(editor.LineEndPosition(row));
            auto trimmed = end;
            while (trimmed > start && (text[trimmed - 1] == ' ' || text[trimmed - 1] == '\t')) --trimmed;
            if (trimmed < end)
                edits.spaces.emplace_back(trimmed, end - trimmed);
            auto count = trimmed - start;
            if (output != start && count)
                std::char_traits<char>::move(text.data() + output, text.data() + start, count);
            output += count;
            size_t next = row + 1 == lines ? text.size() : static_cast<size_t>(editor.PositionFromLine(row + 1));
            while (end < next) text[output++] = text[end++];
            start = end;
        }
        text.resize(output);
    }
    bool unicode = editor.LineEndTypesActive() == Scintilla::LineEndType::Unicode;
    bool terminated = text.ends_with('\r') || text.ends_with('\n') ||
                      (unicode && (text.ends_with("\xc2\x85") || text.ends_with("\xe2\x80\xa8") || text.ends_with("\xe2\x80\xa9")));
    if (rules.finalNewline && !text.empty() && !terminated)
    {
        edits.newline = eol == Scintilla::EndOfLine::CrLf ? "\r\n" : eol == Scintilla::EndOfLine::Cr ? "\r" : "\n";
        text += edits.newline;
    }
    return edits;
}

void SaveEdits::apply(Scintilla::ScintillaCall& editor) const
{
    if (spaces.empty() && newline.empty())
        return;
    editor.BeginUndoAction();
    for (auto it = spaces.rbegin(); it != spaces.rend(); ++it)
        editor.DeleteRange(it->first, it->second);
    if (!newline.empty())
        editor.AppendText(newline.size(), newline.data());
    editor.EndUndoAction();
}

bool loadText(GFile* file, std::string& text, Encoding& encoding, gchar** etag, GError** error, std::string* digest, std::optional<Encoding> hint)
{
    if (!readDocumentBytes(file, text, etag, error)) return false;
    if (digest) *digest = contentDigest(text);
    if (!hint)
    {
        auto configured = fileRules(file).encoding;
        if ((configured == Encoding::Utf16LEPlain || configured == Encoding::Utf16BEPlain) &&
            text.find('\0') == text.npos && g_utf8_validate(text.data(), text.size(), nullptr))
            configured.reset();
        hint = configured;
    }
    if (!decodeFile(text, encoding, error, hint)) return false;
    if (text.size() < G_MAXINT) return true;
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "The decoded file exceeds the 2 GiB limit.");
    return false;
}

std::string contentDigest(std::string_view bytes)
{
    auto* checksum = g_compute_checksum_for_data(G_CHECKSUM_SHA256,
        reinterpret_cast<const guchar*>(bytes.data()), bytes.size());
    std::string result(checksum);
    g_free(checksum);
    return result;
}
