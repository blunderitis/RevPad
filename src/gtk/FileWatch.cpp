#include "FileWatch.h"
#include "TextFormat.h"
#include "DocumentFile.h"

FileWatch::FileWatch(std::function<bool()> onChanged) : onChanged(std::move(onChanged))
{
    bar = gtk_info_bar_new();
    gtk_info_bar_set_message_type(GTK_INFO_BAR(bar), GTK_MESSAGE_WARNING);
    label = gtk_label_new("");
    gtk_container_add(GTK_CONTAINER(gtk_info_bar_get_content_area(GTK_INFO_BAR(bar))), label);
    for (auto action : {"reload", "save-as"})
    {
        auto* button = gtk_button_new_with_label(g_str_equal(action, "reload") ? "Reload" : "Save As");
        gtk_actionable_set_action_name(GTK_ACTIONABLE(button), (std::string("win.") + action).c_str());
        gtk_container_add(GTK_CONTAINER(gtk_info_bar_get_action_area(GTK_INFO_BAR(bar))), button);
    }
    gtk_info_bar_set_show_close_button(GTK_INFO_BAR(bar), TRUE);
    g_signal_connect(bar, "response", G_CALLBACK(+[](GtkInfoBar* bar, gint, gpointer) { gtk_widget_hide(GTK_WIDGET(bar)); }), nullptr);
    gtk_widget_show_all(bar);
    gtk_widget_set_no_show_all(bar, TRUE);
    gtk_widget_hide(bar);
}

FileWatch::~FileWatch()
{
    if (timer)
        g_source_remove(timer);
    g_clear_object(&monitor);
    g_clear_object(&file);
}

void FileWatch::reset(GFile* document, const char* etag, const std::string& digest)
{
    loadedDigest = digest;
    loadedTag = etag ? etag : "";
    gtk_widget_hide(bar);
    if (monitor && file && document && g_file_equal(file, document))
        return;
    if (timer)
    {
        g_source_remove(timer);
        timer = 0;
    }
    g_clear_object(&monitor);
    g_set_object(&file, document);
    if (!file || !g_file_is_native(file))
        return;
    auto* name = g_file_get_path(file);
    auto* resolved = name ? realpath(name, nullptr) : nullptr;
    auto* watched = resolved ? g_file_new_for_path(resolved) : G_FILE(g_object_ref(file));
    monitor = g_file_monitor_file(watched, G_FILE_MONITOR_WATCH_MOVES, nullptr, nullptr);
    g_object_unref(watched);
    free(resolved);
    g_free(name);
    if (monitor)
        g_signal_connect(monitor, "changed", G_CALLBACK(+[](GFileMonitor*, GFile*, GFile*, GFileMonitorEvent, gpointer data) {
            auto* watch = static_cast<FileWatch*>(data);
            if (watch->timer) return;
            watch->timer = g_timeout_add(200, +[](gpointer data) -> gboolean {
                auto* watch = static_cast<FileWatch*>(data);
                watch->timer = 0;
                watch->check();
                return G_SOURCE_REMOVE;
            }, watch);
        }), this);
}

bool FileWatch::matchesDisk() const
{
    if (!file || loadedDigest.empty())
        return true;
    std::string data;
    return readDocumentBytes(file, data, nullptr, nullptr) && contentDigest(data) == loadedDigest;
}

void FileWatch::check()
{
    GError* error = nullptr;
    auto* info = g_file_query_info(file, G_FILE_ATTRIBUTE_ETAG_VALUE, G_FILE_QUERY_INFO_NONE, nullptr, &error);
    const char* tag = info ? g_file_info_get_etag(info) : nullptr;
    if (tag && !matchesDisk())
    {
        if (!onChanged())
        {
            gtk_label_set_text(GTK_LABEL(label), "This file changed on disk.");
            gtk_widget_show(bar);
        }
    }
    else if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND))
    {
        gtk_label_set_text(GTK_LABEL(label), "This file was moved or deleted on disk.");
        gtk_widget_show(bar);
    }
    else if (tag)
        gtk_widget_hide(bar);
    g_clear_object(&info);
    g_clear_error(&error);
}
