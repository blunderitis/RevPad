#pragma once
#include "Session.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <string_view>
#include <future>
#include <memory>

namespace Review
{
// SVG remains editable source. Limit this view to raster formats shared by
// the two platforms, with a still preview for multi-frame files.
inline bool isImage(const fs::path& path)
{
    auto ext = path.extension().native();
    for (auto& ch : ext)
        if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
    const fs::path suffix(ext);
    return suffix == ".png" || suffix == ".jpg" || suffix == ".jpeg" ||
           suffix == ".bmp" || suffix == ".gif" || suffix == ".ico" ||
           suffix == ".tif" || suffix == ".tiff";
}

std::optional<std::string> imageBytes(const Session& session, const fs::path& file,
                                      bool after, const std::atomic_bool& stop);

inline bool previewSize(unsigned width, unsigned height)
{
    constexpr unsigned maxPixels = 32 * 1024 * 1024;
    return width && height && width <= maxPixels / height && width <= 32768 && height <= 32768;
}

// ICO directories can store PNG images that older icon decoders reject.
// Give the native PNG decoder the largest such entry. Leave bitmap-only
// icons and other formats to their native loaders.
inline std::string_view rasterPayload(std::string_view bytes)
{
    constexpr size_t header = 6, entry = 16;
    constexpr std::string_view iconHeader("\0\0\1\0", 4);
    if (bytes.size() < header || !bytes.starts_with(iconHeader)) return bytes;
    const auto* data = reinterpret_cast<const unsigned char*>(bytes.data());
    const size_t count = data[4] | (data[5] << 8);
    if (count > (bytes.size() - header) / entry) return bytes;
    auto read32 = [](const unsigned char* p) {
        return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
    };
    auto best = bytes;
    int area = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const auto* p = data + header + entry * i;
        const size_t size = read32(p + 8), offset = read32(p + 12);
        if (offset < header + count * entry || offset > bytes.size() || size > bytes.size() - offset) continue;
        const auto payload = bytes.substr(offset, size);
        const int pixels = (p[0] ? p[0] : 256) * (p[1] ? p[1] : 256);
        if (pixels > area && payload.starts_with("\x89PNG\r\n\x1a\n"))
        {
            best = payload;
            area = pixels;
        }
    }
    return best;
}

template<class Bitmap>
struct Preview
{
    std::shared_ptr<Bitmap> bitmap;
    unsigned width = 0, height = 0;
    std::string message;
    std::string details;
};

// Load each side independently. An unreadable or oversized image should
// never prevent review of the other version.
template<class Bitmap>
class ImageComparison
{
    using Pair = std::array<Preview<Bitmap>, 2>;
    std::atomic_bool stop{false};
    std::future<Pair> work;
public:
    using Decode = Preview<Bitmap> (*)(std::string_view);
    Pair sides{};
    std::array<std::string, 2> titles;

    ImageComparison(const Session& session, const fs::path& path, Decode decode)
    {
        titles[0] = "Before  \xc2\xb7  " + (session.mode == Mode::Checkpoint ? std::string("Checkpoint") :
                                   session.ref == "-" ? std::string("Empty tree") : session.ref.substr(0, 12));
        titles[1] = session.mode == Mode::Staged ? "After  \xc2\xb7  Staged" : "After  \xc2\xb7  Working tree";
        for (auto& side : sides) side.message = "Loading\xe2\x80\xa6";
        work = std::async(std::launch::async, [this, session, file = path.lexically_relative(session.root), decode] {
            Pair pair{};
            for (size_t i = 0; i < pair.size() && !stop; ++i)
            {
                auto& side = pair[i];
                try
                {
                    auto bytes = imageBytes(session, file, i != 0, stop);
                    if (stop) break;
                    if (!bytes) side.message = i ? "Deleted" : "New image";
                    else
                    {
                        side = decode(rasterPayload(*bytes));
                        if (!side.bitmap && side.message.empty()) side.message = "Cannot display this image";
                        if (side.bitmap)
                            side.details = std::to_string(side.width) + " \xc3\x97 " + std::to_string(side.height) + " px  \xc2\xb7  " +
                                           std::to_string(bytes->size()) + " bytes";
                    }
                }
                catch (const std::length_error&) { side.message = "Image too large to preview"; }
                catch (const std::exception&) { side.message = "Cannot read this version"; }
            }
            return pair;
        });
    }

    ~ImageComparison()
    {
        stop = true;
        if (work.valid()) work.wait();
    }

    bool ready()
    {
        if (!work.valid() || work.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) return false;
        sides = work.get();
        return true;
    }

    // One scale for both panels preserves visible changes in dimensions.
    double scale(int width, int height) const
    {
        const auto w = (std::max)(sides[0].width, sides[1].width);
        const auto h = (std::max)(sides[0].height, sides[1].height);
        if (!w || !h || width <= 0 || height <= 0) return 1;
        return (std::min)({static_cast<double>(width) / w, static_cast<double>(height) / h,
                           (std::max)(w, h) <= 128 ? 4.0 : 1.0});
    }
};
}
