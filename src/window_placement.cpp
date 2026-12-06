#include "window_placement.h"

#ifdef CLASSIC_X11
#include <gdk/x11/gdkx.h>

G_GNUC_BEGIN_IGNORE_DEPRECATIONS

std::optional<QPoint> windowOrigin(GtkWidget *widget) {
    auto *surface = gtk_native_get_surface(GTK_NATIVE(widget));
    if (!surface || !GDK_IS_X11_SURFACE(surface)) return std::nullopt;
    auto *display = gdk_x11_display_get_xdisplay(gdk_surface_get_display(surface));
    const auto xid = gdk_x11_surface_get_xid(surface);
    const auto root = gdk_x11_display_get_xrootwindow(gdk_surface_get_display(surface));
    int x, y;
    ::Window child;
    if (XTranslateCoordinates(display, xid, root, 0, 0, &x, &y, &child)) return QPoint(x, y);
    return std::nullopt;
}

void requestWindowOrigin(GtkWidget *widget, const QPoint &origin) {
    if (!GDK_IS_X11_DISPLAY(gtk_widget_get_display(widget))) return;
    const auto tick = gtk_widget_add_tick_callback(widget, +[](GtkWidget *window, GdkFrameClock *, gpointer data) -> gboolean {
        g_object_set_data(G_OBJECT(window), "placement-tick", nullptr);
        auto *surface = gtk_native_get_surface(GTK_NATIVE(window));
        if (!surface || !GDK_IS_X11_SURFACE(surface)) return G_SOURCE_REMOVE;
        auto *display = gdk_x11_display_get_xdisplay(gdk_surface_get_display(surface));
        const auto root = gdk_x11_display_get_xrootwindow(gdk_surface_get_display(surface));
        ::Window returnedRoot;
        unsigned width, height, border, depth;
        int x, y;
        if (!XGetGeometry(display, root, &returnedRoot, &x, &y, &width, &height, &border, &depth))
            return G_SOURCE_REMOVE;
        const auto position = *static_cast<QPoint *>(data);
        // Keep the title area reachable if the saved monitor was removed.
        const int left = qBound(0, position.x(), qMax(0, int(width) - 80));
        const int top = qBound(0, position.y(), qMax(0, int(height) - 60));
        XMoveWindow(display, gdk_x11_surface_get_xid(surface), left, top);
        XFlush(display);
        return G_SOURCE_REMOVE;
    }, new QPoint(origin), +[](gpointer data) { delete static_cast<QPoint *>(data); });
    g_object_set_data(G_OBJECT(widget), "placement-tick", GUINT_TO_POINTER(tick));
}
void requestWindowSize(GtkWidget *widget, int width, int height) {
    auto *surface = gtk_native_get_surface(GTK_NATIVE(widget));
    if (!surface || !GDK_IS_X11_SURFACE(surface) || !gtk_widget_get_mapped(widget)) return;
    auto *display = gdk_x11_display_get_xdisplay(gdk_surface_get_display(surface));
    const auto scale = gdk_surface_get_scale_factor(surface);
    XResizeWindow(display, gdk_x11_surface_get_xid(surface), width * scale, height * scale);
    XFlush(display);
}

G_GNUC_END_IGNORE_DEPRECATIONS

void cancelWindowOrigin(GtkWidget *widget) {
    const auto tick = GPOINTER_TO_UINT(g_object_steal_data(G_OBJECT(widget), "placement-tick"));
    if (tick) gtk_widget_remove_tick_callback(widget, tick);
}
#else
std::optional<QPoint> windowOrigin(GtkWidget *) { return std::nullopt; }
void requestWindowOrigin(GtkWidget *, const QPoint &) {}
void requestWindowSize(GtkWidget *, int, int) {}
void cancelWindowOrigin(GtkWidget *) {}
#endif

