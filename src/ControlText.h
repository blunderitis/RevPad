#pragma once

#include <new>
#include <string>

// Some common controls have no length query. Retry an exactly full result.
// The control can also return its own text pointer instead of filling the buffer.
template<class Read>
bool readControlText(std::wstring& result, Read read)
{
    try
    {
        std::wstring buffer(128, L'\0');
        for (;;)
        {
            const auto* text = read(buffer.data(), static_cast<int>(buffer.size()));
            if (!text) return false;
            if (text != buffer.data())
            {
                result = text;
                return true;
            }
            const auto length = buffer.find(L'\0');
            if (length < buffer.size() - 1)
            {
                buffer.resize(length);
                result.swap(buffer);
                return true;
            }
            // Larger than a Windows filesystem path. Never commit a partial title.
            if (buffer.size() >= 65536) return false;
            buffer.resize(buffer.size() * 2);
        }
    }
    catch (const std::bad_alloc&) { return false; }
}
