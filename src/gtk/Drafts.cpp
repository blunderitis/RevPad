#include "Drafts.h"
#include <glib/gstdio.h>
#include <algorithm>
#include <cerrno>
#include <sys/file.h>
#include <unistd.h>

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
    auto* bytes = g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, draft.text.data(), draft.text.size(), 1);
    auto* record = g_variant_ref_sink(g_variant_new("(sssix@ay)", draft.uri.c_str(), draft.etag.c_str(),
        draft.name.c_str(), static_cast<int>(draft.encoding), draft.caret, bytes));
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

std::vector<Draft> readDrafts(bool claim)
{
    auto folder = draftDirectory();
    auto* directory = g_dir_open(folder.c_str(), 0, nullptr);
    std::vector<Draft> drafts;
    if (!directory)
        return drafts;
    while (const char* entry = g_dir_read_name(directory))
    {
        if (!g_str_has_suffix(entry, ".draft"))
            continue;
        auto path = folder + "/" + entry;
        auto lease = claim ? claimDraft(path) : nullptr;
        if (claim && !lease) continue;
        gchar* data = nullptr;
        gsize size = 0;
        if (!g_file_get_contents(path.c_str(), &data, &size, nullptr))
            continue;
        auto* record = g_variant_ref_sink(g_variant_new_from_data(G_VARIANT_TYPE(recordType), data, size,
            FALSE, g_free, data));
        if (g_variant_is_normal_form(record))
        {
            const char *uri, *etag, *name;
            int encoding;
            gint64 caret;
            GVariant* bytes;
            g_variant_get(record, "(&s&s&six@ay)", &uri, &etag, &name, &encoding, &caret, &bytes);
            gsize length = 0;
            auto* text = static_cast<const char*>(g_variant_get_fixed_array(bytes, &length, 1));
            if (knownEncoding(static_cast<Encoding>(encoding)))
                drafts.push_back({path, uri, etag, name, std::string(text ? text : "", length),
                    static_cast<Encoding>(encoding), caret, std::move(lease)});
            g_variant_unref(bytes);
        }
        g_variant_unref(record);
    }
    g_dir_close(directory);
    std::sort(drafts.begin(), drafts.end(), [](const auto& a, const auto& b) { return a.path < b.path; });
    return drafts;
}
