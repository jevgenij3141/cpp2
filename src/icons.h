#pragma once

#include <gtk/gtk.h>
#include <QString>

namespace icons {
GtkWidget *image(const QString &role, const QString &pack, int size = 20);
GIcon *menuIcon(const QString &role, const QString &pack);
void setRole(GtkImage *image, const QString &role, const QString &pack);
void refresh(GtkWidget *root, const QString &pack);
QString fileRole(const QString &name);
}
