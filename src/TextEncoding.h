#pragma once
#include <functional>
#include <string>
#include <string_view>

// Conversions between files on disk and the UTF-8 editor buffer. Code page -1 marks binary
// content, 12000 and 12001 are UTF-32, and other values are Windows code page identifiers.
namespace TextEncoding
{
enum class Result
{
    Ok,
    Unrepresentable, // the target encoding cannot hold the text
    WriteFailed,     // the sink reported an error
};
using Sink = std::function<bool(std::string_view)>;

// Nothing is passed to the sink for a block that cannot be converted without loss.
Result Encode(std::string_view text, int codepage, bool bom, const Sink& sink);
bool   CanEncode(std::string_view text, int codepage);

// Decodes one block. Unless it is the last, a character cut off at the end is left unconsumed.
std::string Decode(std::string_view bytes, int codepage, bool last, size_t& consumed);

// Reads a file block by block and settles its encoding along the way.
class Reader
{
public:
    // Names the code page of text that is not UTF-8, or returns -1 if it cannot tell.
    using Guess = std::function<int(std::string_view)>;

    // An enum, because a detector function would silently convert to bool.
    enum class From
    {
        Start,
        Middle,
    };

    // Detects the encoding. Plain ASCII opens as asciiCodepage.
    Reader(int asciiCodepage, Guess guess);
    // Uses a known encoding. From::Middle continues a file that was read before.
    explicit Reader(int codepage, From from = From::Start);

    std::string Read(std::string_view block, bool last);
    int         Codepage() const { return m_codepage; }
    bool        HasBom() const { return m_bom; }

private:
    void Detect(bool last);

    std::string m_pending;
    Guess       m_guess;
    int         m_codepage;
    bool        m_settled;
    bool        m_atStart;
    bool        m_bom = false;
};
} // namespace TextEncoding
