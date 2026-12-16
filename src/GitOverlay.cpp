#include "stdafx.h"
#include "GitOverlay.h"
#include "Review/Session.h"
#include "GitStatus.h"
#include "UnicodeUtils.h"
#include <string_view>

namespace
{
bool Decode(std::string& bytes, int encoding)
{
    std::string_view raw(bytes);
    if (raw.starts_with("\xef\xbb\xbf"))
    {
        bytes.erase(0, 3);
        return true;
    }
    const BYTE* data = reinterpret_cast<const BYTE*>(raw.data());
    int         skip = 0;
    if (raw.starts_with(std::string_view("\xff\xfe\0\0", 4)))
    {
        encoding = 12000;
        skip     = 4;
    }
    else if (raw.starts_with(std::string_view("\0\0\xfe\xff", 4)))
    {
        encoding = 12001;
        skip     = 4;
    }
    else if (raw.starts_with("\xff\xfe"))
    {
        encoding = 1200;
        skip     = 2;
    }
    else if (raw.starts_with("\xfe\xff"))
    {
        encoding = 1201;
        skip     = 2;
    }
    std::wstring wide;
    if (encoding == 1200 || encoding == 1201 || encoding == 12000 || encoding == 12001)
    {
        const int width = encoding >= 12000 ? 4 : 2;
        if ((raw.size() - skip) % width)
            return false;
        for (size_t i = skip; i < raw.size(); i += width)
        {
            uint32_t cp = 0;
            for (int j = 0; j < width; ++j)
                cp = (cp << 8) | data[i + ((encoding == 1201 || encoding == 12001) ? j : width - 1 - j)];
            if (cp > 0x10ffff)
                return false;
            if (cp > 0xffff)
            {
                cp -= 0x10000;
                wide += static_cast<wchar_t>(0xd800 + (cp >> 10));
                cp = 0xdc00 + (cp & 1023);
            }
            wide += static_cast<wchar_t>(cp);
        }
    }
    else
    {
        if (encoding == CP_UTF8 || encoding == -1 || bytes.empty())
            return true;
        const auto size = static_cast<int>(bytes.size());
        int        len  = MultiByteToWideChar(encoding, 0, bytes.data(), size, nullptr, 0);
        if (!len)
            return false;
        wide.resize(len);
        MultiByteToWideChar(encoding, 0, bytes.data(), size, wide.data(), len);
    }
    bytes = CUnicodeUtils::StdGetUTF8(wide, false);
    return true;
}
} // namespace

GitOverlay CompareGitBuffer(const std::wstring& path, int encoding, const std::string& buffer,
                            const std::shared_ptr<const std::string>& cached, bool refresh,
                            const std::atomic_bool& stopping, const Review::Session& session)
{
    if (!refresh && session.mode != Review::Mode::Staged) return CompareGitText(cached, buffer, stopping);
    if (session.mode != Review::Mode::Working && session.contains(path))
    {
        try
        {
            auto [base, staged] = session.texts(std::filesystem::path(path).lexically_relative(session.root), stopping);
            if (!Decode(base, encoding) || (staged && !Decode(*staged, encoding))) return {};
            return CompareReviewText(NormalizeGitText(base), staged, buffer, stopping);
        }
        catch (const std::exception&) { return {}; }
    }
    GitOverlay result{cached, {}};
    if (refresh)
    {
        result.baseline.reset();
        std::string raw;
        if (ReadGitBlob(path, raw, stopping) && Decode(raw, encoding) && raw.find('\0') == raw.npos)
            result.baseline = std::make_shared<const std::string>(NormalizeGitText(raw));
    }
    return CompareGitText(result.baseline, buffer, stopping);
}
