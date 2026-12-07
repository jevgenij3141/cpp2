#include "window.h"
#include "splash.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <gtk/gtk.h>
#include <gtksourceview/gtksource.h>
#ifdef Q_OS_WIN
#include <glib/gwin32.h>
#endif

namespace {
struct Workbench {
    Builder builder;
    Debugger debugger;
    std::unique_ptr<Window> window;
    GtkWindow *splash = nullptr;
    guint timer = 0;

    void open(GtkApplication *app) {
        if (window) {
            if (!splash) window->present();
            return;
        }
        gtk_source_init();
        auto *theme = gtk_icon_theme_get_for_display(gdk_display_get_default());
        gtk_icon_theme_add_resource_path(theme, "/org/classiccpp/icons");
        gtk_window_set_default_icon_name("org.classiccpp.Workbench");
        auto *icon = gdk_texture_new_from_resource("/org/classiccpp/icons/org.classiccpp.Workbench.png");
        g_object_set_data_full(G_OBJECT(app), "workbench-icon", icon, g_object_unref);
        splash = makeSplash(app);
        gtk_window_present(splash);
        window = std::make_unique<Window>(app, builder, debugger);
        timer = g_timeout_add(splashDuration(), +[](gpointer data) -> gboolean {
            auto &workbench = *static_cast<Workbench *>(data);
            workbench.window->present();
            auto *splash = workbench.splash;
            workbench.splash = nullptr;
            workbench.timer = 0;
            gtk_window_destroy(splash);
            return G_SOURCE_REMOVE;
        }, this);
    }

    ~Workbench() {
        if (timer) g_source_remove(timer);
    }
};
}

int main(int argc, char **argv) {
    // GTK owns the UI loop. Give the Qt Core process dispatcher a short non-blocking turn.
    QCoreApplication core(argc, argv);
    QCoreApplication::setOrganizationName("ClassicCpp");
    QCoreApplication::setApplicationName("Workbench");
    g_set_application_name("Visual CPP2");
    auto *app = gtk_application_new("org.classiccpp.Workbench",
        static_cast<GApplicationFlags>(G_APPLICATION_HANDLES_OPEN | G_APPLICATION_NON_UNIQUE));
    const auto tick = g_timeout_add(12, +[](gpointer) -> gboolean {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        return G_SOURCE_CONTINUE;
    }, nullptr);
    int result;
    {
        Workbench workbench;
        g_signal_connect(app, "activate", reinterpret_cast<GCallback>(+[](GtkApplication *app, gpointer data) {
            static_cast<Workbench *>(data)->open(app);
        }), &workbench);
        g_signal_connect(app, "open", reinterpret_cast<GCallback>(+[](GtkApplication *app, GFile **files, int count, const char *, gpointer data) {
            auto &workbench = *static_cast<Workbench *>(data);
            workbench.open(app);
            for (int i = 0; i < count; ++i) {
                auto *path = g_file_get_path(files[i]);
                if (path) workbench.window->openArgument(QString::fromUtf8(path));
                g_free(path);
            }
        }), &workbench);
#ifdef Q_OS_WIN
        auto **utf8Argv = g_win32_get_command_line();
        result = g_application_run(G_APPLICATION(app), g_strv_length(utf8Argv), utf8Argv);
        g_strfreev(utf8Argv);
#else
        result = g_application_run(G_APPLICATION(app), argc, argv);
#endif
        g_signal_handlers_disconnect_by_data(app, &workbench);
    }
    g_source_remove(tick);
    g_object_unref(app);
    return result;
}
