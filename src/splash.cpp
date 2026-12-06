#include "splash.h"
#include "widgets.h"

#include <algorithm>

namespace {
bool animationsEnabled(GtkWidget *widget) {
    gboolean enabled = TRUE;
    g_object_get(gtk_widget_get_settings(widget), "gtk-enable-animations", &enabled, nullptr);
    return enabled;
}

GtkWidget *title(const char *markup) {
    auto *widget = widgets::label("");
    gtk_label_set_markup(GTK_LABEL(widget), markup);
    return widget;
}

struct Animation {
    GtkWidget *copy;
    GtkProgressBar *progress;
    gint64 start = 0;
};
}

guint splashDuration(GtkWindow *window) {
    return animationsEnabled(GTK_WIDGET(window)) ? 1250 : 550;
}

GtkWindow *makeSplash(GtkApplication *application) {
    using namespace widgets;
    auto *window = GTK_WINDOW(gtk_application_window_new(application));
    gtk_window_set_decorated(window, FALSE);
    gtk_window_set_deletable(window, FALSE);
    gtk_window_set_resizable(window, FALSE);
    gtk_window_set_default_size(window, 720, 480);
    gtk_window_set_title(window, "Starting Classic C++");
    g_signal_connect(window, "close-request", reinterpret_cast<GCallback>(+[](GtkWindow *, gpointer) -> gboolean {
        return TRUE;
    }), nullptr);

    auto *overlay = gtk_overlay_new();
    auto *background = gtk_picture_new_for_resource("/org/classiccpp/assets/intro.png");
    gtk_picture_set_content_fit(GTK_PICTURE(background), GTK_CONTENT_FIT_COVER);
    gtk_picture_set_can_shrink(GTK_PICTURE(background), TRUE);
    gtk_overlay_set_child(GTK_OVERLAY(overlay), background);

    auto *copy = box(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_halign(copy, GTK_ALIGN_START);
    gtk_widget_set_valign(copy, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_start(copy, 43);
    auto *classic = title("<span font_family='sans-serif' size='36pt' weight='bold' foreground='#F1F7FF'>Classic <span foreground='#A5E7FF'>C++</span></span>");
    append(copy, classic);
    auto *workbench = title("<span font_family='monospace' size='15pt' weight='bold' letter_spacing='5500' foreground='#70D9FF'>WORKBENCH</span>");
    append(copy, workbench);
    auto *status = box(GTK_ORIENTATION_VERTICAL, 7);
    gtk_widget_set_margin_top(status, 34);
    gtk_widget_set_halign(status, GTK_ALIGN_START);
    append(status, title("<span size='10pt' foreground='#ACC0D8'>Opening the workbench…</span>"));
    auto *progress = GTK_PROGRESS_BAR(gtk_progress_bar_new());
    gtk_widget_set_size_request(GTK_WIDGET(progress), 154, -1);
    gtk_progress_bar_set_fraction(progress, 0.34);
    append(status, GTK_WIDGET(progress));
    append(copy, status);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), copy);
    gtk_window_set_child(window, overlay);

    if (animationsEnabled(GTK_WIDGET(window))) {
        gtk_widget_set_opacity(copy, 0.0);
        auto *animation = new Animation{copy, progress};
        gtk_widget_add_tick_callback(overlay, +[](GtkWidget *, GdkFrameClock *clock, gpointer data) -> gboolean {
            auto &animation = *static_cast<Animation *>(data);
            const auto now = gdk_frame_clock_get_frame_time(clock);
            if (!animation.start) animation.start = now;
            const double elapsed = (now - animation.start) / 1000.0;
            const double reveal = std::clamp(elapsed / 330.0, 0.0, 1.0);
            gtk_widget_set_opacity(animation.copy, 1.0 - (1.0 - reveal) * (1.0 - reveal));
            gtk_progress_bar_set_fraction(animation.progress, std::clamp(elapsed / 1120.0, 0.0, 1.0));
            return elapsed < 1120.0 ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
        }, animation, +[](gpointer data) { delete static_cast<Animation *>(data); });
    }
    return window;
}
