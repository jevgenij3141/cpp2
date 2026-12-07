#include "splash.h"
#include "widgets.h"

#ifdef G_OS_WIN32
#include <gdk/win32/gdkwin32.h>
#elif defined(CLASSIC_X11)
#include <gdk/x11/gdkx.h>
#endif

namespace {
void centerSplash(GtkWidget *widget, gpointer) {
    auto *surface = gtk_native_get_surface(GTK_NATIVE(widget));
    if (!surface) return;
#ifdef G_OS_WIN32
    const auto window = gdk_win32_surface_get_handle(surface);
    POINT pointer{};
    const auto monitor = GetCursorPos(&pointer)
        ? MonitorFromPoint(pointer, MONITOR_DEFAULTTOPRIMARY)
        : MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    RECT bounds{};
    if (!GetMonitorInfoW(monitor, &info) || !GetWindowRect(window, &bounds)) return;
    const auto &work = info.rcWork;
    const int left = (work.left + work.right - bounds.right + bounds.left) / 2;
    const int top = (work.top + work.bottom - bounds.bottom + bounds.top) / 2;
    SetWindowPos(window, nullptr, left, top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
#elif defined(CLASSIC_X11)
    if (!GDK_IS_X11_SURFACE(surface)) return;
    auto *display = gdk_surface_get_display(surface);
    auto *monitor = gdk_display_get_monitor_at_surface(display, surface);
    if (!monitor) return;
    GdkRectangle geometry{};
    gdk_monitor_get_geometry(monitor, &geometry);
    const auto scale = gdk_surface_get_scale_factor(surface);
    // At map time the X11 surface may still be 1×1. The splash uses a fixed window size.
    int width = 0, height = 0;
    gtk_window_get_default_size(GTK_WINDOW(widget), &width, &height);
    const int left = geometry.x + (geometry.width - width) / 2;
    const int top = geometry.y + (geometry.height - height) / 2;
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    auto *xdisplay = gdk_x11_display_get_xdisplay(display);
    XMoveWindow(xdisplay, gdk_x11_surface_get_xid(surface), left * scale, top * scale);
    XFlush(xdisplay);
    G_GNUC_END_IGNORE_DEPRECATIONS
#endif
}

void drawSplash(GtkDrawingArea *, cairo_t *cr, int width, int height, gpointer) {
    cairo_set_source_rgb(cr, 0.99, 0.99, 1.0);
    cairo_paint(cr);
    cairo_set_source_rgb(cr, 0.10, 0.14, 0.25);
    cairo_rectangle(cr, 0, 0, width, 35);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.90, 0.92, 0.96);
    cairo_rectangle(cr, 0, height - 65, width, 65);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.29, 0.37, 0.58);
    cairo_rectangle(cr, 0, 35, width, 2);
    cairo_rectangle(cr, 0, height - 66, width, 1);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.14, 0.18, 0.30);
    cairo_rectangle(cr, 0.5, 0.5, width - 1, height - 1);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
}

GtkWidget *splashText(const char *markup, float alignment = 0.0) {
    auto *label = gtk_label_new(nullptr);
    gtk_label_set_markup(GTK_LABEL(label), markup);
    gtk_label_set_xalign(GTK_LABEL(label), alignment);
    return label;
}
}

guint splashDuration() { return 1350; }

GtkWindow *makeSplash(GtkApplication *application) {
    using namespace widgets;
    auto *window = GTK_WINDOW(gtk_application_window_new(application));
    gtk_window_set_decorated(window, FALSE);
    gtk_window_set_deletable(window, FALSE);
    gtk_window_set_resizable(window, FALSE);
    gtk_window_set_default_size(window, 560, 330);
    gtk_window_set_title(window, "Starting Visual CPP2");
    g_signal_connect(window, "map", G_CALLBACK(centerSplash), nullptr);
    g_signal_connect(window, "close-request", G_CALLBACK(+[](GtkWindow *, gpointer) -> gboolean {
        return TRUE;
    }), nullptr);

    auto *surface = gtk_overlay_new();
    auto *background = gtk_drawing_area_new();
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(background), drawSplash, nullptr, nullptr);
    gtk_overlay_set_child(GTK_OVERLAY(surface), background);

    auto *layout = box(GTK_ORIENTATION_VERTICAL);
    auto *header = splashText("<span font_family='monospace' size='9pt' weight='bold' foreground='#e6edff'>"
                              "VISUAL CPP2 WORKBENCH</span>");
    gtk_widget_set_margin_start(header, 26);
    gtk_widget_set_size_request(header, -1, 36);
    append(layout, header);

    auto *body = box(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_margin_start(body, 26);
    gtk_widget_set_margin_end(body, 16);
    gtk_widget_set_vexpand(body, TRUE);
    auto *copy = box(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_hexpand(copy, TRUE);
    gtk_widget_set_valign(copy, GTK_ALIGN_CENTER);
    append(copy, splashText("<span font_family='sans-serif' size='26pt' weight='bold' foreground='#161e35'>"
                            "Visual <span foreground='#2d51a3'>CPP2</span></span>"));
    append(copy, splashText("<span font_family='sans-serif' size='11pt' foreground='#344164'>"
                            "C++ and PHP Workbench</span>"));
    append(copy, splashText("<span font_family='monospace' size='10pt' weight='bold' foreground='#584266'>"
                            "Version " VISUAL_CPP2_VERSION "</span>"));
    append(body, copy);
    auto *art = gtk_picture_new_for_resource("/org/classiccpp/assets/visual-cpp2-splash.png");
    gtk_picture_set_content_fit(GTK_PICTURE(art), GTK_CONTENT_FIT_CONTAIN);
    gtk_picture_set_can_shrink(GTK_PICTURE(art), TRUE);
    gtk_widget_set_size_request(art, 248, 200);
    gtk_widget_set_valign(art, GTK_ALIGN_CENTER);
    gtk_accessible_update_property(GTK_ACCESSIBLE(art), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                   "Isometric cluster of colorful data blocks", -1);
    append(body, art);
    append(layout, body);

    auto *footer = box(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_margin_start(footer, 24);
    gtk_widget_set_size_request(footer, -1, 65);
    auto *icon = gtk_image_new_from_icon_name("org.classiccpp.Workbench");
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 35);
    append(footer, icon);
    append(footer, splashText("<span font_family='monospace' size='9pt' foreground='#344164'>"
                              "Opening workspace…</span>"));
    append(layout, footer);
    gtk_overlay_add_overlay(GTK_OVERLAY(surface), layout);
    gtk_window_set_child(window, surface);
    return window;
}
