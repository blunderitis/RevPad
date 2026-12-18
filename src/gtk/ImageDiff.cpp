#include "ImageDiff.h"
#include "../Review/ImageDiff.h"
#include "Theme.h"

namespace
{
using Comparison = Review::ImageComparison<GdkPixbuf>;

Review::Preview<GdkPixbuf> decodeImage(std::string_view data)
{
    if (data.empty()) return {};
    std::unique_ptr<GdkPixbufLoader, decltype(&g_object_unref)> loader(gdk_pixbuf_loader_new(), g_object_unref);
    bool oversized = false;
    g_signal_connect(loader.get(), "size-prepared", G_CALLBACK(+[](GdkPixbufLoader* loader, int w, int h, gpointer data) {
        if (!Review::previewSize(w, h))
        {
            *static_cast<bool*>(data) = true;
            gdk_pixbuf_loader_set_size(loader, 1, 1);
        }
    }), &oversized);
    bool ok = gdk_pixbuf_loader_write(loader.get(), reinterpret_cast<const guchar*>(data.data()), data.size(), nullptr);
    if (!gdk_pixbuf_loader_close(loader.get(), nullptr)) ok = false;
    if (oversized) return {{}, 0, 0, "Image too large to preview"};
    auto* image = ok ? gdk_pixbuf_loader_get_pixbuf(loader.get()) : nullptr;
    if (!image) return {};
    const auto w = static_cast<unsigned>(gdk_pixbuf_get_width(image));
    const auto h = static_cast<unsigned>(gdk_pixbuf_get_height(image));
    if (!Review::previewSize(w, h)) return {{}, 0, 0, "Image too large to preview"};
    return {std::shared_ptr<GdkPixbuf>(GDK_PIXBUF(g_object_ref(image)), g_object_unref), w, h};
}

struct Panel
{
    const Comparison* comparison;
    size_t index;
    GtkWidget *canvas, *details, *message;

    static gboolean draw(GtkWidget* widget, cairo_t* cr, gpointer data)
    {
        const auto& panel = *static_cast<Panel*>(data);
        const auto& side = panel.comparison->sides[panel.index];
        if (!side.bitmap) return FALSE;
        const int width = gtk_widget_get_allocated_width(widget);
        const int height = gtk_widget_get_allocated_height(widget);
        const auto ratio = panel.comparison->scale(width, height);
        const int w = std::max(1, static_cast<int>(side.width * ratio));
        const int h = std::max(1, static_cast<int>(side.height * ratio));
        cairo_save(cr);
        cairo_translate(cr, (width - w) / 2, (height - h) / 2);
        cairo_rectangle(cr, 0, 0, w, h);
        cairo_clip(cr);
        if (gdk_pixbuf_get_has_alpha(side.bitmap.get()))
        {
            const double grey = editorUsesDarkTheme() ? 0.21 : 0.86;
            cairo_set_source_rgb(cr, grey, grey, grey);
            cairo_paint(cr);
            constexpr int tile = 10;
            cairo_set_source_rgb(cr, grey + 0.07, grey + 0.07, grey + 0.07);
            for (int y = 0; y < h; y += tile)
                for (int x = y % (tile * 2); x < w; x += tile * 2)
                    cairo_rectangle(cr, x, y, tile, tile);
            cairo_fill(cr);
        }
        cairo_scale(cr, static_cast<double>(w) / side.width, static_cast<double>(h) / side.height);
        gdk_cairo_set_source_pixbuf(cr, side.bitmap.get(), 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), ratio > 1 ? CAIRO_FILTER_NEAREST : CAIRO_FILTER_GOOD);
        cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
        cairo_paint(cr);
        cairo_restore(cr);
        return FALSE;
    }

    GtkWidget* build(const Comparison& model, size_t i)
    {
        comparison = &model;
        index = i;
        auto* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
        gtk_container_set_border_width(GTK_CONTAINER(box), 14);
        gtk_widget_set_vexpand(box, TRUE);
        gtk_widget_set_hexpand(box, TRUE);
        auto* title = gtk_label_new(model.titles[i].c_str());
        gtk_style_context_add_class(gtk_widget_get_style_context(title), "title");
        details = gtk_label_new("");
        gtk_widget_set_name(details, i ? "after-details" : "before-details");
        gtk_style_context_add_class(gtk_widget_get_style_context(details), "dim-label");
        gtk_label_set_ellipsize(GTK_LABEL(details), PANGO_ELLIPSIZE_END);
        auto* overlay = gtk_overlay_new();
        canvas = gtk_drawing_area_new();
        gtk_widget_set_name(canvas, i ? "image-after" : "image-before");
        gtk_widget_set_size_request(canvas, 185, 140);
        gtk_container_add(GTK_CONTAINER(overlay), canvas);
        message = gtk_label_new(model.sides[i].message.c_str());
        gtk_overlay_add_overlay(GTK_OVERLAY(overlay), message);
        gtk_box_pack_start(GTK_BOX(box), title, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(box), details, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(box), overlay, TRUE, TRUE, 6);
        g_signal_connect(canvas, "draw", G_CALLBACK(draw), this);
        return box;
    }

    void update() const
    {
        const auto& side = comparison->sides[index];
        gtk_label_set_text(GTK_LABEL(details), side.details.c_str());
        gtk_label_set_text(GTK_LABEL(message), side.message.c_str());
        gtk_widget_queue_draw(canvas);
    }
};
}

void showImageDiff(GtkWindow* parent, const Review::Session& session, const std::filesystem::path& path)
{
    try
    {
        struct View
        {
            Comparison comparison;
            Panel panels[2]{};
            guint timer{};
        } view{Comparison(session, path, decodeImage)};
        auto* dialog = gtk_dialog_new();
        gtk_widget_set_name(dialog, "image-comparison");
        auto* window = GTK_WINDOW(dialog);
        gtk_window_set_transient_for(window, parent);
        gtk_window_set_modal(window, TRUE);
        gtk_window_set_destroy_with_parent(window, TRUE);
        gtk_window_set_default_size(window, 940, 540);
        auto* name = g_filename_display_basename(path.c_str());
        gtk_window_set_title(window, (std::string(name) + " — Image comparison").c_str());
        g_free(name);
        auto* columns = gtk_grid_new();
        gtk_grid_set_column_homogeneous(GTK_GRID(columns), TRUE);
        for (size_t i = 0; i < 2; ++i)
        {
            auto* pane = view.panels[i].build(view.comparison, i);
            gtk_grid_attach(GTK_GRID(columns), pane, static_cast<int>(i), 0, 1, 1);
        }
        auto* overlay = gtk_overlay_new();
        gtk_container_add(GTK_CONTAINER(overlay), columns);
        auto* divider = gtk_separator_new(GTK_ORIENTATION_VERTICAL);
        gtk_widget_set_halign(divider, GTK_ALIGN_CENTER);
        gtk_overlay_add_overlay(GTK_OVERLAY(overlay), divider);
        gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), overlay, TRUE, TRUE, 0);
        view.timer = g_timeout_add(25, +[](gpointer data) -> gboolean {
            auto& view = *static_cast<View*>(data);
            if (!view.comparison.ready()) return G_SOURCE_CONTINUE;
            view.timer = 0;
            for (const auto& panel : view.panels) panel.update();
            return G_SOURCE_REMOVE;
        }, &view);
        gtk_widget_show_all(dialog);
        gtk_dialog_run(GTK_DIALOG(dialog));
        if (view.timer) g_source_remove(view.timer);
        gtk_widget_destroy(dialog);
    }
    catch (const std::exception& e)
    {
        auto* error = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", e.what());
        gtk_dialog_run(GTK_DIALOG(error));
        gtk_widget_destroy(error);
    }
}
