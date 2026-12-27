#include "TextEncoding.h"

#include <windows.h>
#include "UnicodeUtils.h"

#include <algorithm>

namespace
{
constexpr size_t blockSize   = 128 * 1024;
constexpr char32_t replacement = 0xfffd;

bool isUtf8(int codepage)
{
    return codepage == -1 || codepage == CP_UTF8 || (codepage == CP_ACP && GetACP() == CP_UTF8);
}

std::string_view bomFor(int codepage)
{
    using namespace std::string_view_literals;
    switch (codepage)
    {
        case -1:
        case CP_UTF8:
            return "\xef\xbb\xbf"sv;
        case 1200:
            return "\xff\xfe"sv;
        case 1201:
            return "\xfe\xff"sv;
        case 12000:
            return "\xff\xfe\0\0"sv;
        case 12001:
            return "\0\0\xfe\xff"sv;
        default:
            return {};
    }
}

std::wstring toWide(UINT codepage, DWORD flags, std::string_view bytes)
{
    if (bytes.empty())
        return {};
    const int    size = static_cast<int>(bytes.size());
    std::wstring wide(MultiByteToWideChar(codepage, flags, bytes.data(), size, nullptr, 0), L'\0');
    if (!wide.empty())
        MultiByteToWideChar(codepage, flags, bytes.data(), size, wide.data(), static_cast<int>(wide.size()));
    return wide;
}

std::string toUtf8(std::wstring_view wide)
{
    if (wide.empty())
        return {};
    const int   size = static_cast<int>(wide.size());
    std::string text(WideCharToMultiByte(CP_UTF8, 0, wide.data(), size, nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), size, text.data(), static_cast<int>(text.size()), nullptr, nullptr);
    return text;
}

void appendWide(std::wstring& wide, char32_t ch)
{
    if (ch > 0x10ffff || (ch >= 0xd800 && ch < 0xe000))
        ch = replacement;
    if (ch >= 0x10000)
    {
        ch -= 0x10000;
        wide += static_cast<wchar_t>(0xd800 + (ch >> 10));
        ch = 0xdc00 + (ch & 0x3ff);
    }
    wide += static_cast<wchar_t>(ch);
}

void appendUnit(std::string& bytes, char32_t unit, int width, bool bigEndian)
{
    for (int i = 0; i < width; ++i)
        bytes += static_cast<char>(unit >> 8 * (bigEndian ? width - 1 - i : i));
}

bool encodeCodepage(UINT codepage, const std::wstring& wide, std::string& bytes)
{
    const int size = static_cast<int>(wide.size());
    bytes.resize(wide.size() * 8 + 16);
    const int capacity = static_cast<int>(bytes.size());
    // Without WC_NO_BEST_FIT_CHARS, Windows quietly swaps characters for lookalikes, such as L for Ł.
    BOOL usedDefault = FALSE;
    int  written     = WideCharToMultiByte(codepage, WC_NO_BEST_FIT_CHARS, wide.data(), size, bytes.data(), capacity, nullptr, &usedDefault);
    if (written)
    {
        bytes.resize(written);
        return !usedDefault;
    }
    // GB18030, UTF-7 and the ISO-2022 family reject those arguments, so compare the text read back.
    written = WideCharToMultiByte(codepage, 0, wide.data(), size, bytes.data(), capacity, nullptr, nullptr);
    bytes.resize(written);
    return written && toWide(codepage, 0, bytes) == wide;
}

// Length of the first block, without splitting a character.
size_t utf8Block(std::string_view text)
{
    if (text.size() <= blockSize)
        return text.size();
    size_t end = blockSize;
    while (end > blockSize - 4 && (text[end] & 0xc0) == 0x80)
        --end;
    return end;
}
} // namespace

namespace TextEncoding
{
Result Encode(std::string_view text, int codepage, bool bom, const Sink& sink)
{
    const bool utf32 = codepage == 12000 || codepage == 12001;
    // UTF-32 cannot be recognized without its byte-order mark, so always write it.
    if (const auto mark = bomFor(codepage); (bom || utf32) && !mark.empty() && !sink(mark))
        return Result::WriteFailed;

    std::string bytes;
    while (!text.empty())
    {
        const auto block = text.substr(0, utf8Block(text));
        text.remove_prefix(block.size());
        if (isUtf8(codepage))
        {
            if (!sink(block))
                return Result::WriteFailed;
            continue;
        }
        const auto wide = toWide(CP_UTF8, MB_ERR_INVALID_CHARS, block);
        if (wide.empty())
            return Result::Unrepresentable;
        bytes.clear();
        if (codepage == 1200 || codepage == 1201)
        {
            bytes.reserve(wide.size() * 2);
            for (auto unit : wide)
                appendUnit(bytes, unit, 2, codepage == 1201);
        }
        else if (utf32)
        {
            bytes.reserve(wide.size() * 4);
            for (size_t i = 0; i < wide.size(); ++i)
            {
                char32_t ch = wide[i];
                // Strict decoding above guarantees that surrogates are paired.
                if (IS_HIGH_SURROGATE(wide[i]))
                    ch = 0x10000 + ((ch & 0x3ff) << 10) + (wide[++i] & 0x3ff);
                appendUnit(bytes, ch, 4, codepage == 12001);
            }
        }
        else if (!encodeCodepage(codepage, wide, bytes))
            return Result::Unrepresentable;
        if (!sink(bytes))
            return Result::WriteFailed;
    }
    return Result::Ok;
}

bool CanEncode(std::string_view text, int codepage)
{
    return isUtf8(codepage) || Encode(text, codepage, false, [](std::string_view) { return true; }) == Result::Ok;
}

std::string Decode(std::string_view bytes, int codepage, bool last, size_t& consumed)
{
    consumed = bytes.size();
    if (isUtf8(codepage) || bytes.empty())
        return std::string(bytes);

    if (codepage == 1200 || codepage == 1201 || codepage == 12000 || codepage == 12001)
    {
        const size_t width     = codepage >= 12000 ? 4 : 2;
        const bool   bigEndian = codepage == 1201 || codepage == 12001;
        const auto   unitAt    = [&](size_t pos) {
            char32_t unit = 0;
            for (size_t i = 0; i < width; ++i)
                unit |= static_cast<char32_t>(static_cast<unsigned char>(bytes[pos + i])) << 8 * (bigEndian ? width - 1 - i : i);
            return unit;
        };
        size_t end = bytes.size() - bytes.size() % width;
        if (!last)
        {
            if (width == 2 && end && IS_HIGH_SURROGATE(unitAt(end - 2)))
                end -= 2;
            consumed = end;
        }
        std::wstring wide;
        wide.reserve(bytes.size() / width + 1);
        for (size_t pos = 0; pos < end; pos += width)
        {
            if (width == 2)
                wide += static_cast<wchar_t>(unitAt(pos));
            else
                appendWide(wide, unitAt(pos));
        }
        if (consumed > end)
            wide += static_cast<wchar_t>(replacement);
        return toUtf8(wide);
    }

    if (!last)
    {
        // A line break is never part of a longer character, and it resets the shift state of ISO-2022 text.
        const auto newline = bytes.rfind('\n');
        if (newline != bytes.npos && newline >= bytes.size() / 2)
            consumed = newline + 1;
        else
        {
            for (size_t cut = 0; cut < 4 && cut < bytes.size(); ++cut)
                if (!toWide(codepage, MB_ERR_INVALID_CHARS, bytes.substr(0, bytes.size() - cut)).empty())
                {
                    consumed = bytes.size() - cut;
                    break;
                }
        }
    }
    const auto wide = toWide(codepage, 0, bytes.substr(0, consumed));
    return wide.empty() ? std::string(bytes.substr(0, consumed)) : toUtf8(wide);
}

Reader::Reader(int asciiCodepage, Guess guess)
    : m_guess(std::move(guess))
    , m_codepage(asciiCodepage)
    , m_settled(false)
    , m_atStart(true)
{
}

Reader::Reader(int codepage, From from)
    : m_codepage(codepage)
    , m_settled(true)
    , m_atStart(from == From::Start)
{
}

void Reader::Detect(bool last)
{
    bool bom = false, inconclusive = false;
    int  skip  = 0;
    int  found = GetCodepageFromBuf(m_pending.data(), static_cast<int>(m_pending.size()), bom, inconclusive, skip);
    if (inconclusive && std::ranges::all_of(m_pending, [](char ch) { return static_cast<unsigned char>(ch) < 0x80; }))
        return; // Only ASCII so far. A later block decides.
    if (found != CP_ACP)
    {
        // Byte-order marks and UTF-16 can only be recognized at the start of the file.
        m_codepage = m_atStart ? found : CP_UTF8;
        m_bom      = m_atStart && bom;
    }
    else if (inconclusive && !last)
        m_codepage = CP_UTF8; // valid apart from a character cut off by the end of the block
    else
    {
        const int guess = m_guess ? m_guess(m_pending) : -1;
        m_codepage      = guess != -1 ? guess : inconclusive ? CP_UTF8 : CP_ACP;
    }
    m_settled = true;
}

std::string Reader::Read(std::string_view block, bool last)
{
    m_pending += block;
    if (!m_settled)
        Detect(last);
    else if (m_atStart)
    {
        const auto mark = bomFor(m_codepage);
        m_bom           = m_codepage != -1 && !mark.empty() && m_pending.starts_with(mark);
    }
    if (m_atStart && m_bom)
        m_pending.erase(0, bomFor(m_codepage).size());
    m_atStart = false;

    size_t consumed = 0;
    // ASCII needs no conversion while the encoding is still open.
    auto text = Decode(m_pending, m_settled ? m_codepage : CP_UTF8, last, consumed);
    m_pending.erase(0, consumed);
    return text;
}
} // namespace TextEncoding
