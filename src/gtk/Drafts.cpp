#include "Drafts.h"
#include <glib/gstdio.h>
#include <algorithm>
#include <cerrno>
#include <sys/file.h>
#include <unistd.h>
#include <sys/stat.h>

// Atomic replacement changes the draft inode. Lock a stable sidecar instead.
struct DraftLease
{
    std::string path;
    int fd = -1;
    ~DraftLease()
    {
        if (fd < 0) return;
        if (!g_file_test(path.c_str(), G_FILE_TEST_EXISTS))
            g_unlink((path + ".lock").c_str());
        close(fd);
    }
};

static std::shared_ptr<DraftLease> claimDraft(const std::string& path)
{
    auto lease = std::make_shared<DraftLease>();
    lease->path = path;
    int fd = g_open((path + ".lock").c_str(), O_RDWR | O_CLOEXEC | O_CREAT, 0600);
    if (fd < 0) return {};
    if (flock(fd, LOCK_EX | LOCK_NB) < 0)
    {
        close(fd);
        return {};
    }
    lease->fd = fd;
    return lease;
}


namespace
{
std::string draftDirectory()
{
    return std::string(g_get_user_data_dir()) + "/revpad/drafts";
}

constexpr const char* recordType = "(sssixay)";
}

bool writeDraft(Draft& draft, GError** error)
{
    auto folder = draftDirectory();
    if (g_mkdir_with_parents(folder.c_str(), 0700) < 0)
    {
        g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s", g_strerror(errno));
        return false;
    }
    if (draft.path.empty())
    {
        auto* id = g_uuid_string_random();
        draft.path = folder + "/" + id + ".draft";
        g_free(id);
    }
    if (!draft.lease) draft.lease = claimDraft(draft.path);
    if (!draft.lease || draft.lease->path != draft.path)
    {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_BUSY, "Cannot claim this recovery file.");
        return false;
    }
    if (draft.text.size() > recoveryBudget)
    {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, draftLimitMessage);
        return false;
    }
    auto* bytes = g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, draft.text.data(), draft.text.size(), 1);
    auto* record = g_variant_ref_sink(g_variant_new("(sssix@ay)", draft.uri.c_str(), draft.etag.c_str(),
        draft.name.c_str(), static_cast<int>(draft.encoding), draft.caret, bytes));
    if (g_variant_get_size(record) > recoveryBudget)
    {
        g_variant_unref(record);
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, draftLimitMessage);
        return false;
    }
    auto* file = g_file_new_for_path(draft.path.c_str());
    bool ok = g_file_replace_contents(file, static_cast<const char*>(g_variant_get_data(record)),
        g_variant_get_size(record), nullptr, FALSE, G_FILE_CREATE_PRIVATE, nullptr, nullptr, error);
    g_object_unref(file);
    g_variant_unref(record);
    return ok;
}

bool removeDraft(const std::string& path, GError** error)
{
    if (path.empty() || g_unlink(path.c_str()) == 0 || errno == ENOENT)
        return true;
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s", g_strerror(errno));
    return false;
}

std::vector<std::string> draftPaths()
{
    auto folder = draftDirectory();
    auto* directory = g_dir_open(folder.c_str(), 0, nullptr);
    std::vector<std::string> paths;
    if (!directory) return paths;
    while (const char* entry = g_dir_read_name(directory))
    {
        if (!g_str_has_suffix(entry, ".draft")) continue;
        if (paths.size() >= 1024)
        {
            g_warning("Additional recovery files left on disk after 1024 entries");
            break;
        }
        paths.push_back(folder + "/" + entry);
    }
    g_dir_close(directory);
    std::sort(paths.begin(), paths.end());
    return paths;
}

std::optional<Draft> readDraft(const std::string& path, bool claim, size_t remaining)
{
    auto lease = claim ? claimDraft(path) : nullptr;
    if (claim && !lease) return {};
    auto skip = [&]() -> std::optional<Draft> {
        g_warning("Unreadable, malformed or oversized draft left on disk: %s", path.c_str());
        return {};
    };
    struct Input
    {
        int fd;
        ~Input() { if (fd >= 0) close(fd); }
    } input{g_open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW, 0)};
    struct stat info{};
    if (input.fd < 0 || fstat(input.fd, &info) || !S_ISREG(info.st_mode) ||
        info.st_size <= 0 || static_cast<uint64_t>(info.st_size) > remaining) return skip();
    const auto size = static_cast<size_t>(info.st_size);
    std::unique_ptr<char, decltype(&g_free)> data(static_cast<char*>(g_try_malloc(size)), g_free);
    if (!data) return skip();
    for (size_t offset = 0; offset < size;)
    {
        auto count = read(input.fd, data.get() + offset, size - offset);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return skip();
        offset += count;
    }
    std::unique_ptr<GVariant, decltype(&g_variant_unref)> record(g_variant_ref_sink(
        g_variant_new_from_data(G_VARIANT_TYPE(recordType), data.get(), size, FALSE, nullptr, nullptr)), g_variant_unref);
    if (!g_variant_is_normal_form(record.get())) return skip();
    const char *uri, *etag, *name;
    int encoding;
    gint64 caret;
    GVariant* bytes;
    g_variant_get(record.get(), "(&s&s&six@ay)", &uri, &etag, &name, &encoding, &caret, &bytes);
    std::unique_ptr<GVariant, decltype(&g_variant_unref)> payload(bytes, g_variant_unref);
    gsize length = 0;
    auto* text = static_cast<const char*>(g_variant_get_fixed_array(bytes, &length, 1));
    if (!knownEncoding(static_cast<Encoding>(encoding))) return skip();
    try
    {
        return Draft{path, uri, etag, name, std::string(text ? text : "", length),
                     static_cast<Encoding>(encoding), caret, std::move(lease)};
    }
    catch (const std::bad_alloc&) { return skip(); }
}

std::vector<Draft> readDrafts(bool claim)
{
    std::vector<Draft> drafts;
    size_t remaining = recoveryBudget;
    for (const auto& path : draftPaths())
        if (auto draft = readDraft(path, claim, remaining))
        {
            remaining -= draft->text.size();
            drafts.push_back(std::move(*draft));
        }
    return drafts;
}
