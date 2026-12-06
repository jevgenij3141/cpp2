#pragma once

#include <QList>
#include <QString>
#include <gtk/gtk.h>
#include <optional>
#include <span>

namespace forms {
struct Component {
    const char *type;
    const char *label;
    const char *category;
    const char *gtkClass;
    const char *signal;
    int width;
    int height;
};

struct Control {
    QString id, type, name, text, handler;
    int x = 20, y = 20, width = 120, height = 36;
    bool enabled = true;
    bool visible = true;
    QString tooltip, foreground, background;
    int fontSize = 0, value = 25;
    bool active = false;
};

struct Document {
    QString id, title;
    int width = 720, height = 480;
    int nextId = 1;
    QList<Control> controls;
};

struct Source {
    QString path;
    Document form;
    QByteArray events;
};

std::span<const Component> catalog();
const Component *component(const QString &type);
Document blank(const QString &title);
std::optional<Document> load(const QString &path, QString &error);
bool create(const QString &path, const Document &form, QString &error);
bool save(const QString &path, const Document &form, QString &error);
bool refreshHeader(const QString &path, const Document &form, QString &error);
QString headerPath(const QString &path, const Document &form);
QString eventsPath(const QString &path, const Document &form);
QString codeNamespace(const Document &form);
QString eventName(const Control &control);
QString eventStub(const Document &form, const Control &control);
QByteArray initialEvents(const QString &path, const Document &form);
bool exportProject(const QString &directory, const Source &entry, const QList<Source> &dependencies, QString &error);
void applyStyle(GtkWidget *widget, const Control &control);
GtkBuilder *makeBuilder(const Document &form, QString &error);
GtkWindow *preview(const Document &form, QString &error);
}
