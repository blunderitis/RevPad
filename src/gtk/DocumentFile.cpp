#include "DocumentFile.h"
#include "TextFormat.h"
#include <cerrno>
#include <filesystem>
#include <array>
#include <memory>
#include <vector>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <copyfile.h>
#else
#include <sys/xattr.h>
#endif

namespace
{
struct FileDescriptor
{
    int fd;
    ~FileDescriptor() { if (fd >= 0) close(fd); }
};
struct StagedFile
{
    std::string path;
    ~StagedFile() { if (!path.empty()) unlink(path.c_str()); }
};

bool failed(GError** error, int code = errno)
{
    g_set_error_literal(error, G_IO_ERROR, g_io_error_from_errno(code), g_strerror(code));
    return false;
}

bool conflict(GError** error)
{
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_WRONG_ETAG,
                        "The file changed on disk. Reload it or use Save As to confirm replacement.");
    return false;
}

bool copyMetadata(int source, int target, const struct stat& original)
{
    struct stat created{};
    if (fstat(target, &created)) return false;
    if ((created.st_uid != original.st_uid || created.st_gid != original.st_gid) &&
        fchown(target, original.st_uid, original.st_gid)) return false;
    if (fchmod(target, original.st_mode & 0777)) return false;
#ifdef __APPLE__
    return fcopyfile(source, target, nullptr, COPYFILE_ACL | COPYFILE_XATTR) == 0;
#else
    const auto length = flistxattr(source, nullptr, 0);
    if (length < 0) return errno == ENOTSUP;
    if (!length) return true;
    std::vector<char> names(length);
    if (flistxattr(source, names.data(), names.size()) != length) return false;
    for (auto* key = names.data(); key < names.data() + length; key += strlen(key) + 1)
    {
        // Never transfer file capabilities or another inode's security label to edited bytes.
        if (!g_str_has_prefix(key, "user.") && !g_str_equal(key, "system.posix_acl_access")) continue;
        auto size = fgetxattr(source, key, nullptr, 0);
        if (size < 0) return false;
        std::vector<char> value(size);
        if (fgetxattr(source, key, value.data(), value.size()) != size ||
            fsetxattr(target, key, value.data(), value.size(), 0)) return false;
    }
    return true;
#endif
}

bool regular(const struct stat& status, GError** error)
{
    if (!S_ISREG(status.st_mode))
    {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_REGULAR_FILE, "Only regular files can be opened.");
        return false;
    }
    if (status.st_size < 0 || status.st_size >= G_MAXINT)
    {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "The file exceeds the editor's 2 GiB limit.");
        return false;
    }
    return true;
}

bool sameRevision(const struct stat& a, const struct stat& b)
{
#ifdef __APPLE__
    const auto left = a.st_ctimespec, right = b.st_ctimespec;
#else
    const auto left = a.st_ctim, right = b.st_ctim;
#endif
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_size == b.st_size &&
           left.tv_sec == right.tv_sec && left.tv_nsec == right.tv_nsec;
}

void readTag(GFile* file, gchar** tag)
{
    if (!tag) return;
    auto* info = g_file_query_info(file, G_FILE_ATTRIBUTE_ETAG_VALUE, G_FILE_QUERY_INFO_NONE, nullptr, nullptr);
    *tag = info ? g_strdup(g_file_info_get_etag(info)) : nullptr;
    g_clear_object(&info);
}

bool readBytes(int fd, const struct stat& info, std::string& text, GError** error)
{
    text.resize(static_cast<size_t>(info.st_size));
    for (size_t pos = 0; pos < text.size();)
    {
        const auto n = read(fd, text.data() + pos, text.size() - pos);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return failed(error, n == 0 ? EIO : errno);
        pos += n;
    }
    struct stat after{};
    if (fstat(fd, &after)) return failed(error);
    return sameRevision(info, after) || conflict(error);
}
}

bool readDocumentBytes(GFile* file, std::string& data, gchar** etag, GError** error)
try
{
    if (!g_file_is_native(file))
    {
        std::unique_ptr<GFileInputStream, decltype(&g_object_unref)> stream(
            g_file_read(file, nullptr, error), g_object_unref);
        if (!stream) return false;
        constexpr auto fields = G_FILE_ATTRIBUTE_STANDARD_SIZE "," G_FILE_ATTRIBUTE_STANDARD_TYPE "," G_FILE_ATTRIBUTE_ETAG_VALUE;
        std::unique_ptr<GFileInfo, decltype(&g_object_unref)> info(
            g_file_input_stream_query_info(stream.get(), fields, nullptr, error), g_object_unref);
        if (!info) return false;
        const auto type = g_file_info_get_file_type(info.get());
        if (type != G_FILE_TYPE_REGULAR && type != G_FILE_TYPE_UNKNOWN) return failed(error, EINVAL);
        const auto size = g_file_info_get_size(info.get());
        if (size >= G_MAXINT) return failed(error, EFBIG);
        std::string contents;
        std::array<char, 65536> buffer;
        for (;;)
        {
            const auto count = g_input_stream_read(G_INPUT_STREAM(stream.get()), buffer.data(), buffer.size(), nullptr, error);
            if (count < 0) return false;
            if (!count) break;
            if (contents.size() + count >= G_MAXINT) return failed(error, EFBIG);
            contents.append(buffer.data(), count);
        }
        if (!g_input_stream_close(G_INPUT_STREAM(stream.get()), nullptr, error)) return false;
        if (g_file_info_has_attribute(info.get(), G_FILE_ATTRIBUTE_STANDARD_SIZE) &&
            static_cast<goffset>(contents.size()) != size) return failed(error, EIO);
        if (etag) *etag = g_strdup(g_file_info_get_etag(info.get()));
        data.swap(contents);
        return true;
    }
    FileDescriptor source{open(g_file_peek_path(file), O_RDONLY | O_NONBLOCK | O_CLOEXEC)};
    struct stat status{};
    if (source.fd < 0 || fstat(source.fd, &status)) return failed(error);
    if (!regular(status, error)) return false;
    std::string contents;
    if (!readBytes(source.fd, status, contents, error)) return false;
    readTag(file, etag);
    data.swap(contents);
    return true;
}
catch (const std::bad_alloc&)
{
    return failed(error, ENOMEM);
}

GFile* creationTarget(GFile* file, GError** error)
{
    if (!g_file_is_native(file)) return G_FILE(g_object_ref(file));
    namespace fs = std::filesystem;
    fs::path path(g_file_peek_path(file));
    for (int links = 0; links < 40; ++links)
    {
        std::error_code ec;
        const auto target = fs::read_symlink(path, ec);
        if (ec) return g_file_new_for_path(path.c_str());
        path = path.parent_path() / target;
    }
    failed(error, ELOOP);
    return nullptr;
}

bool writeDocumentBytes(GFile* file, std::string_view data, const char* expectedTag,
                        std::string_view expectedDigest, bool automatic, gchar** tag, GError** error)
try
{
    if (!g_file_is_native(file))
        return g_file_replace_contents(file, data.data(), data.size(), expectedTag, FALSE,
                                       G_FILE_CREATE_NONE, tag, nullptr, error);
    auto* destination = creationTarget(file, error);
    if (!destination) return false;
    const std::filesystem::path path(g_file_peek_path(destination));
    g_object_unref(destination);
    FileDescriptor original{open(path.c_str(), O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC)};
    struct stat info{};
    if (original.fd >= 0)
    {
        if (fstat(original.fd, &info)) return failed(error);
        if (!regular(info, error)) return false;
        if (!expectedDigest.empty())
        {
            std::string current;
            if (!readBytes(original.fd, info, current, error)) return false;
            if (contentDigest(current) != expectedDigest) return conflict(error);
        }
    }
    else if (errno != ENOENT || automatic) return failed(error);

    auto pattern = (path.parent_path() / ".revpad-XXXXXX").string();
    FileDescriptor output{g_mkstemp_full(pattern.data(), O_WRONLY | O_CLOEXEC, original.fd < 0 ? 0666 : 0600)};
    if (output.fd < 0) return failed(error);
    StagedFile staged{pattern};
    for (size_t pos = 0; pos < data.size();)
    {
        auto n = write(output.fd, data.data() + pos, data.size() - pos);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return failed(error, n ? errno : EIO);
        pos += n;
    }
    if (original.fd >= 0 && !copyMetadata(original.fd, output.fd, info)) return failed(error);
    if (fsync(output.fd)) return failed(error);
    const int result = close(output.fd);
    output.fd = -1;
    if (result) return failed(error);
    if (original.fd < 0)
    {
        // A new document must not replace a file created while we were writing.
        if (link(pattern.c_str(), path.c_str())) return failed(error);
    }
    else
    {
        struct stat latest{};
        if (lstat(path.c_str(), &latest) || !sameRevision(info, latest)) return conflict(error);
        if (rename(pattern.c_str(), path.c_str())) return failed(error);
        staged.path.clear();
    }
    readTag(file, tag);
    return true;
}
catch (const std::bad_alloc&)
{
    return failed(error, ENOMEM);
}
