#pragma once
#include "ScannerPlatform.h"
#include <exception>
#include <algorithm>
#include <fstream>
#include <string_view>

// Tail the combined compiler log while the child runs. A line may span several polls.
namespace ReviewPlatform
{
inline constexpr unsigned outputPollMilliseconds = 60;

class OutputCapture
{
public:
    OutputCapture(const fs::path& log, const OutputLine& sink) : path(log), emit(sink) {}

    // A caller may fail while processing a diagnostic. Give the platform
    // runner time to stop and reap the child before propagating that error.
    bool poll() noexcept
    {
        if (error) return false;
        try
        {
            drain();
            return true;
        }
        catch (...)
        {
            error = std::current_exception();
            return false;
        }
    }

    void finish()
    {
        if (error) std::rethrow_exception(error);
        drain();
        if (!partial.empty()) emit(partial);
    }

private:
    void append(std::string_view bytes)
    {
        constexpr size_t limit = 64 * 1024;
        if (partial.size() > limit) return;
        auto count = (std::min)(bytes.size(), limit - partial.size());
        partial.append(bytes.substr(0, count));
        if (count < bytes.size())
        {
            // A UTF-8 character can straddle the limit, including between polls.
            auto next = static_cast<unsigned char>(bytes[count]);
            while (partial.size() > limit - 3 && (next & 0xc0) == 0x80)
            {
                next = static_cast<unsigned char>(partial.back());
                partial.pop_back();
            }
            // Keep the marker outside the limit so later chunks are discarded until newline.
            partial += " [line truncated]";
        }
    }

    void drain()
    {
        if (!emit) return;
        if (!input.is_open()) input.open(path, std::ios::binary);
        if (!input.is_open()) return;
        // Reposition after EOF so libc++ also observes bytes appended by the child.
        input.clear();
        input.seekg(offset);
        char buffer[8192];
        do
        {
            input.read(buffer, sizeof(buffer));
            std::string_view bytes(buffer, static_cast<size_t>(input.gcount()));
            offset += input.gcount();
            for (auto end = bytes.find('\n'); end != bytes.npos; end = bytes.find('\n'))
            {
                append(bytes.substr(0, end));
                if (!partial.empty() && partial.back() == '\r') partial.pop_back();
                emit(partial);
                partial.clear();
                bytes.remove_prefix(end + 1);
            }
            append(bytes);
        } while (input);
    }

    std::exception_ptr error;
    fs::path path;
    const OutputLine& emit;
    std::ifstream input;
    std::streamoff offset = 0;
    std::string partial;
};
}
