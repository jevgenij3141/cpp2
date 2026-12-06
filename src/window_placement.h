#pragma once

#include <QPoint>
#include <gtk/gtk.h>
#include <optional>

std::optional<QPoint> windowOrigin(GtkWidget *widget);
void requestWindowOrigin(GtkWidget *widget, const QPoint &origin);
void requestWindowSize(GtkWidget *widget, int width, int height);
void cancelWindowOrigin(GtkWidget *widget);
