#pragma once

#include <QString>
#include <gtk/gtk.h>
#include <functional>
#include <initializer_list>

namespace widgets {
GtkWidget *label(const QString &text, const char *style = nullptr);
void setText(GtkWidget *widget, const QString &text);
GtkWidget *box(GtkOrientation orientation, int spacing = 0);
void append(GtkWidget *parent, GtkWidget *child);
GtkWidget *scroll(GtkWidget *child);
void margins(GtkWidget *widget, int amount);
void click(GtkWidget *button, std::function<void()> callback);
GtkWidget *button(const char *text, std::function<void()> callback);
void modal(GtkWindow *parent, const char *title, GtkWidget *content,
           std::initializer_list<std::pair<const char *, int>> actions,
           std::function<void(int)> respond, int width = 0);
void promptEntry(GtkWindow *parent, const char *title, const char *caption, const QString &initial,
                 std::function<void(QString)> callback);
}
