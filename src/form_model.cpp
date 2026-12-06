#include "form_model.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QUuid>
#include <QXmlStreamWriter>
#include <array>
#include <algorithm>

namespace forms {
namespace {
constexpr std::array components{
    Component{"button", "Button", "Buttons", "GtkButton", "clicked", 112, 36},
    Component{"toggle", "Toggle button", "Buttons", "GtkToggleButton", "toggled", 132, 36},
    Component{"check", "Check box", "Buttons", "GtkCheckButton", "toggled", 128, 30},
    Component{"switch", "Switch", "Buttons", "GtkSwitch", "notify::active", 56, 30},
    Component{"label", "Label", "Text", "GtkLabel", "", 130, 30},
    Component{"entry", "Text field", "Text", "GtkEntry", "changed", 180, 36},
    Component{"password", "Password field", "Text", "GtkPasswordEntry", "changed", 180, 36},
    Component{"search", "Search field", "Text", "GtkSearchEntry", "search-changed", 180, 36},
    Component{"text", "Text area", "Text", "GtkScrolledWindow", "", 220, 104},
    Component{"spin", "Number field", "Input", "GtkSpinButton", "value-changed", 115, 36},
    Component{"slider", "Slider", "Input", "GtkScale", "value-changed", 175, 36},
    Component{"dropdown", "Drop-down", "Input", "GtkDropDown", "notify::selected", 160, 36},
    Component{"calendar", "Calendar", "Input", "GtkCalendar", "day-selected", 242, 204},
    Component{"color", "Color picker", "Input", "GtkColorDialogButton", "notify::rgba", 100, 36},
    Component{"font", "Font picker", "Input", "GtkFontDialogButton", "notify::font-desc", 160, 36},
    Component{"list", "List", "Containers", "GtkListBox", "row-activated", 164, 104},
    Component{"frame", "Group frame", "Containers", "GtkFrame", "", 236, 126},
    Component{"tabs", "Tabs", "Containers", "GtkNotebook", "switch-page", 240, 132},
    Component{"scroll", "Scrolled area", "Containers", "GtkScrolledWindow", "", 220, 118},
    Component{"image", "Image", "Display", "GtkImage", "", 90, 70},
    Component{"progress", "Progress bar", "Display", "GtkProgressBar", "", 168, 24},
    Component{"level", "Level indicator", "Display", "GtkLevelBar", "", 168, 20},
    Component{"separator", "Separator", "Display", "GtkSeparator", "", 174, 10},
};
const QRegularExpression identifier(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]{0,63}$"));
const QRegularExpression stableId(QStringLiteral("^w[1-9][0-9]{0,7}$"));

void object(QXmlStreamWriter &xml, const QString &klass, const QString &id = {}) {
    xml.writeStartElement("object");
    xml.writeAttribute("class", klass);
    if (!id.isEmpty()) xml.writeAttribute("id", id);
}
void property(QXmlStreamWriter &xml, const QString &name, const QString &value) {
    xml.writeStartElement("property");
    xml.writeAttribute("name", name);
    xml.writeCharacters(value);
    xml.writeEndElement();
}
void childLabel(QXmlStreamWriter &xml, const QString &text) {
    xml.writeStartElement("child");
    object(xml, "GtkLabel");
    property(xml, "label", text);
    xml.writeEndElement();
    xml.writeEndElement();
}

void widgetXml(QXmlStreamWriter &xml, const Control &control) {
    const auto &type = control.type;
    object(xml, component(type)->gtkClass, control.id);
    property(xml, "name", control.name);
    if (!control.enabled) property(xml, "sensitive", "false");
    if (!control.visible) property(xml, "visible", "false");
    if (!control.tooltip.isEmpty()) property(xml, "tooltip-text", control.tooltip);
    if (type == "switch" || type == "toggle" || type == "check") property(xml, "active", control.active ? "true" : "false");
    if (type == "button" || type == "check" || type == "toggle" || type == "label" || type == "frame")
        property(xml, "label", control.text);
    if (type == "label") property(xml, "wrap", "true");
    if (type == "entry" || type == "password" || type == "search")
        property(xml, "placeholder-text", control.text);
    if (type == "spin" || type == "slider") {
        xml.writeStartElement("property");
        xml.writeAttribute("name", "adjustment");
        object(xml, "GtkAdjustment");
        property(xml, "upper", "100");
        property(xml, "step-increment", "1");
        property(xml, "page-increment", "10");
        property(xml, "value", QString::number(control.value));
        xml.writeEndElement();
        xml.writeEndElement();
    }
    if (type == "dropdown") {
        xml.writeStartElement("property");
        xml.writeAttribute("name", "model");
        object(xml, "GtkStringList");
        xml.writeStartElement("items");
        for (const auto &item : control.text.split('|', Qt::SkipEmptyParts)) xml.writeTextElement("item", item.trimmed());
        xml.writeEndElement();
        xml.writeEndElement();
        xml.writeEndElement();
        property(xml, "selected", QString::number(qMax(0, qMin(control.value, int(control.text.split('|', Qt::SkipEmptyParts).size()) - 1))));
    }
    if (type == "color" || type == "font") {
        xml.writeStartElement("property");
        xml.writeAttribute("name", "dialog");
        object(xml, type == "color" ? "GtkColorDialog" : "GtkFontDialog");
        xml.writeEndElement();
        xml.writeEndElement();
    }
    if (type == "text" || type == "scroll") {
        xml.writeStartElement("child");
        if (type == "text") {
            object(xml, "GtkTextView");
            property(xml, "wrap-mode", "word-char");
            xml.writeStartElement("property");
            xml.writeAttribute("name", "buffer");
            object(xml, "GtkTextBuffer");
            property(xml, "text", control.text);
            xml.writeEndElement();
            xml.writeEndElement();
        } else {
            object(xml, "GtkLabel");
            property(xml, "label", control.text);
            property(xml, "wrap", "true");
        }
        xml.writeEndElement();
        xml.writeEndElement();
    }
    if (type == "list") {
        for (const auto &item : control.text.split('|', Qt::SkipEmptyParts)) childLabel(xml, item.trimmed());
    }
    if (type == "tabs") {
        for (const auto &item : control.text.split('|', Qt::SkipEmptyParts)) {
            childLabel(xml, item.trimmed());
            xml.writeStartElement("child");
            xml.writeAttribute("type", "tab");
            object(xml, "GtkLabel");
            property(xml, "label", item.trimmed());
            xml.writeEndElement();
            xml.writeEndElement();
        }
    }
    if (type == "image") {
        property(xml, "icon-name", control.text.isEmpty() ? QString("image-x-generic") : control.text);
        property(xml, "pixel-size", "48");
    }
    if (type == "progress") {
        property(xml, "fraction", QString::number(control.value / 100.0));
        property(xml, "show-text", control.text.isEmpty() ? "false" : "true");
        property(xml, "text", control.text);
    }
    if (type == "level") property(xml, "value", QString::number(control.value / 100.0));
    xml.writeEndElement();
}

QByteArray xmlFor(const QList<Control> &controls) {
    QByteArray bytes;
    QXmlStreamWriter xml(&bytes);
    xml.setAutoFormatting(true);
    xml.writeStartDocument();
    xml.writeStartElement("interface");
    for (const auto &control : controls) widgetXml(xml, control);
    xml.writeEndElement();
    xml.writeEndDocument();
    return bytes;
}

QByteArray jsonFor(const Document &form) {
    QJsonArray controls;
    for (const auto &item : form.controls)
        controls.append(QJsonObject{{"id", item.id}, {"type", item.type}, {"name", item.name},
            {"text", item.text}, {"handler", item.handler}, {"x", item.x}, {"y", item.y},
            {"width", item.width}, {"height", item.height}, {"enabled", item.enabled}, {"visible", item.visible},
            {"tooltip", item.tooltip}, {"foreground", item.foreground}, {"background", item.background},
            {"fontSize", item.fontSize}, {"value", item.value}, {"active", item.active}});
    return QJsonDocument(QJsonObject{{"version", 1}, {"id", form.id}, {"title", form.title}, {"width", form.width},
        {"height", form.height}, {"nextId", form.nextId}, {"controls", controls}}).toJson();
}

QByteArray literal(const QByteArray &value) {
    QByteArray tag = "form";
    while (value.contains(")" + tag + '"')) tag += '_';
    return "R\"" + tag + "(" + value + ")" + tag + '"';
}

QString cssFor(const Control &control) {
    QString css;
    const auto addColor = [&](const char *name, const QString &value) {
        GdkRGBA color;
        if (value.isEmpty() || !gdk_rgba_parse(&color, value.toUtf8().constData())) return;
        auto *encoded = gdk_rgba_to_string(&color);
        css += QString::fromLatin1(name) + ':' + QString::fromUtf8(encoded) + ';';
        g_free(encoded);
    };
    addColor("color", control.foreground);
    addColor("background-color", control.background);
    if (control.fontSize > 0) css += "font-size:" + QString::number(control.fontSize) + "pt;";
    return css.isEmpty() ? QString{} : "* {" + css + '}';
}

QByteArray generate(const Document &form) {
    QByteArray out = "// Generated by Classic C++ Form Designer. Edit the .cwform and the events source.\n"
        "#pragma once\n#include <gtk/gtk.h>\n\nnamespace " + codeNamespace(form).toUtf8() + " {\n";
    for (const auto &control : form.controls)
        if (!control.handler.isEmpty()) out += "void " + control.handler.toUtf8() + "(GtkWidget *widget);\n";
    if (std::any_of(form.controls.cbegin(), form.controls.cend(), [](const auto &item) { return !cssFor(item).isEmpty(); })) {
        out += "\nG_GNUC_BEGIN_IGNORE_DEPRECATIONS\n"
               "inline void applyWidgetStyle(GtkWidget *widget, const char *css) {\n"
               "    auto *provider = gtk_css_provider_new();\n"
               "    gtk_css_provider_load_from_string(provider, css);\n"
               "    gtk_style_context_add_provider(gtk_widget_get_style_context(widget), GTK_STYLE_PROVIDER(provider), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);\n"
               "    g_object_unref(provider);\n}\nG_GNUC_END_IGNORE_DEPRECATIONS\n";
    }
    out += "\ninline GtkWindow *createWindow(GtkApplication *app = nullptr) {\n"
        "    auto *window = GTK_WINDOW(app ? gtk_application_window_new(app) : gtk_window_new());\n"
        "    gtk_window_set_title(window, " + literal(form.title.toUtf8()) + ");\n"
        "    auto *fixed = GTK_FIXED(gtk_fixed_new());\n"
        "    gtk_window_set_child(window, GTK_WIDGET(fixed));\n"
        "    gtk_window_set_default_size(window, " + QByteArray::number(form.width) + ", " + QByteArray::number(form.height) + ");\n"
        "    auto *builder = gtk_builder_new();\n"
        "    GError *error = nullptr;\n"
        "    if (!gtk_builder_add_from_string(builder, " + literal(xmlFor(form.controls)) + ", -1, &error)) {\n"
        "        g_warning(\"Could not build form: %s\", error->message);\n"
        "        g_error_free(error);\n        g_object_unref(builder);\n        gtk_window_destroy(window);\n        return nullptr;\n    }\n";
    for (const auto &item : form.controls) {
        const auto id = item.id.toUtf8();
        out += "    auto *" + id + " = GTK_WIDGET(gtk_builder_get_object(builder, \"" + id + "\"));\n";
        out += "    gtk_widget_set_size_request(" + id + ", " + QByteArray::number(item.width) + ", " + QByteArray::number(item.height) + ");\n";
        out += "    gtk_fixed_put(fixed, " + id + ", " + QByteArray::number(item.x) + ", " + QByteArray::number(item.y) + ");\n";
        const auto css = cssFor(item);
        if (!css.isEmpty()) out += "    applyWidgetStyle(" + id + ", " + literal(css.toUtf8()) + ");\n";
        if (item.handler.isEmpty()) continue;
        const QByteArray signal(component(item.type)->signal);
        const auto handler = item.handler.toUtf8();
        if (signal.isEmpty()) {
            const auto gesture = id + "_click";
            out += "    auto *" + gesture + " = gtk_gesture_click_new();\n";
            out += "    g_signal_connect(" + gesture + ", \"pressed\", reinterpret_cast<GCallback>(+[](GtkGestureClick *event, int, double, double, gpointer) {\n"
                "        " + handler + "(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(event)));\n"
                "    }), nullptr);\n    gtk_widget_add_controller(" + id + ", GTK_EVENT_CONTROLLER(" + gesture + "));\n";
        } else {
            QByteArray args;
            if (signal.startsWith("notify::")) args = ", GParamSpec *";
            else if (signal == "row-activated") args = ", GtkListBoxRow *";
            else if (signal == "switch-page") args = ", GtkWidget *, guint";
            out += "    g_signal_connect(" + id + ", \"" + signal + "\", reinterpret_cast<GCallback>(+[](GtkWidget *widget" + args +
                ", gpointer) { " + handler + "(widget); }), nullptr);\n";
        }
    }
    out += "    g_object_unref(builder);\n    return window;\n}\n"
        "\ninline void openWindow() {\n"
        "    auto *application = g_application_get_default();\n"
        "    auto *app = GTK_IS_APPLICATION(application) ? GTK_APPLICATION(application) : nullptr;\n"
        "    if (auto *window = createWindow(app)) gtk_window_present(window);\n"
        "}\n}\n";
    return out;
}

QString stem(const QString &path, const Document &form) {
    auto name = QFileInfo(path).completeBaseName();
    static const QRegularExpression unsafe("[^A-Za-z0-9_-]");
    name.replace(unsafe, "_");
    return name.left(80) + '_' + form.id.left(8);
}

bool writeNew(const QString &path, const QByteArray &data, QString &error) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        error = path + ": " + file.errorString();
        return false;
    }
    if (file.write(data) == data.size() && file.flush()) return true;
    error = path + ": " + file.errorString();
    file.close();
    file.remove();
    return false;
}
}

std::span<const Component> catalog() { return components; }

const Component *component(const QString &type) {
    for (const auto &entry : components) if (type == entry.type) return &entry;
    return nullptr;
}

Document blank(const QString &title) {
    auto id = QUuid::createUuid().toString(QUuid::Id128);
    return {id, title, 720, 480, 1, {}};
}

std::optional<Document> load(const QString &path, QString &error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 2 * 1024 * 1024) {
        error = "Cannot read form: " + path;
        return std::nullopt;
    }
    const auto root = QJsonDocument::fromJson(file.readAll()).object();
    const auto id = root["id"].toString();
    const auto controls = root["controls"].toArray();
    static const QRegularExpression uuid("^[0-9a-f]{32}$");
    if (root["version"].toInt() != 1 || !uuid.match(id).hasMatch() || !root["controls"].isArray() || controls.size() > 300) {
        error = "Unsupported or invalid form: " + path;
        return std::nullopt;
    }
    Document form{id, root["title"].toString("Window").left(150),
        qBound(200, root["width"].toInt(720), 4096), qBound(150, root["height"].toInt(480), 4096),
        qBound(1, root["nextId"].toInt(1), 10000000), {}};
    QSet<QString> ids, names, handlers;
    for (const auto &value : controls) {
        const auto item = value.toObject();
        Control control{item["id"].toString(), item["type"].toString(), item["name"].toString(),
            item["text"].toString().left(4096), item["handler"].toString(), qBound(0, item["x"].toInt(), 4095),
            qBound(0, item["y"].toInt(), 4095), qBound(24, item["width"].toInt(100), 4096),
            qBound(12, item["height"].toInt(32), 4096), item["enabled"].toBool(true), item["visible"].toBool(true),
            item["tooltip"].toString().left(300), item["foreground"].toString().left(60),
            item["background"].toString().left(60), qBound(0, item["fontSize"].toInt(), 48),
            qBound(0, item["value"].toInt(item["type"] == "dropdown" ? 0 : 25), 100), item["active"].toBool()};
        if (!component(control.type) || !stableId.match(control.id).hasMatch() || ids.contains(control.id) ||
            !identifier.match(control.name).hasMatch() || names.contains(control.name) ||
            (!control.handler.isEmpty() && (control.handler != eventName(control) || handlers.contains(control.handler)))) {
            error = "Invalid component in form: " + path;
            return std::nullopt;
        }
        control.width = qMin(control.width, form.width);
        control.height = qMin(control.height, form.height);
        control.x = qMin(control.x, form.width - control.width);
        control.y = qMin(control.y, form.height - control.height);
        ids.insert(control.id);
        names.insert(control.name);
        handlers.insert(control.handler);
        form.controls.append(control);
    }
    return form;
}

QString headerPath(const QString &path, const Document &form) {
    return QDir(QFileInfo(path).absolutePath()).filePath(stem(path, form) + ".generated.hpp");
}
QString eventsPath(const QString &path, const Document &form) {
    return QDir(QFileInfo(path).absolutePath()).filePath(stem(path, form) + ".events.cpp");
}
QString codeNamespace(const Document &form) { return "workbench_form_" + form.id; }
QString eventName(const Control &control) { return "on_" + control.type + '_' + control.id; }

QString eventStub(const Document &form, const Control &control) {
    return "\nnamespace " + codeNamespace(form) + " {\n// workbench-event: " + control.handler + "\nvoid " +
        control.handler + "(GtkWidget *widget) {\n    (void)widget;\n    // Add your event code here.\n}\n}\n";
}

QByteArray initialEvents(const QString &path, const Document &form) {
    return "// Application event handlers. This file is yours to edit.\n#include \"" +
        QFileInfo(headerPath(path, form)).fileName().toUtf8() + "\"\n";
}

bool create(const QString &path, const Document &form, QString &error) {
    if (!writeNew(path, jsonFor(form), error)) return false;
    if (writeNew(headerPath(path, form), generate(form), error)) return true;
    QFile::remove(path);
    return false;
}

bool refreshHeader(const QString &path, const Document &form, QString &error) {
    const auto headerName = headerPath(path, form);
    QSaveFile header(headerName);
    const auto code = generate(form);
    if (header.open(QIODevice::WriteOnly) && header.write(code) == code.size() && header.commit()) return true;
    error = headerName + ": " + header.errorString();
    return false;
}

bool save(const QString &path, const Document &form, QString &error) {
    QSaveFile model(path);
    const auto json = jsonFor(form);
    if (!model.open(QIODevice::WriteOnly) || model.write(json) != json.size()) {
        error = path + ": " + model.errorString();
        return false;
    }
    if (!refreshHeader(path, form, error)) return false;
    if (model.commit()) return true;
    error = path + ": " + model.errorString();
    return false;
}

bool exportProject(const QString &directory, const Source &entry, const QList<Source> &dependencies, QString &error) {
    QDir folder(directory);
    if (!folder.entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System).isEmpty()) {
        error = "Choose an empty folder for the GTK project.";
        return false;
    }
    const auto headerName = QDir::current().relativeFilePath(headerPath(entry.path, entry.form));
    QByteArray runner = "#include \"" + headerName.toUtf8() + "\"\n\nint main(int argc, char **argv) {\n"
        "    auto *app = gtk_application_new(\"org.classiccpp.FormPreview\", G_APPLICATION_NON_UNIQUE);\n"
        "    g_signal_connect(app, \"activate\", reinterpret_cast<GCallback>(+[](GtkApplication *app, gpointer) {\n"
        "        if (auto *window = " + codeNamespace(entry.form).toUtf8() + "::createWindow(app)) gtk_window_present(window);\n"
        "    }), nullptr);\n    const int status = g_application_run(G_APPLICATION(app), argc, argv);\n"
        "    g_object_unref(app);\n    return status;\n}\n";
    QByteArray cmake = "cmake_minimum_required(VERSION 3.21)\nproject(WorkbenchForm LANGUAGES CXX)\n"
        "find_package(PkgConfig REQUIRED)\npkg_check_modules(GTK4 REQUIRED IMPORTED_TARGET gtk4>=4.12)\n"
        "add_executable(workbench-form main.cpp";
    QMap<QString, QByteArray> outputs{{"main.cpp", runner}};
    const auto add = [&](const Source &source) {
        const auto header = QDir::current().relativeFilePath(headerPath(source.path, source.form));
        const auto events = QDir::current().relativeFilePath(eventsPath(source.path, source.form));
        QByteArray delimiter;
        while (events.toUtf8().contains("]" + delimiter + "]")) delimiter += '=';
        cmake += " [" + delimiter + "[" + events.toUtf8() + "]" + delimiter + "]";
        outputs.insert(events, source.events.isEmpty() ? initialEvents(source.path, source.form) : source.events);
        outputs.insert(header, generate(source.form));
        outputs.insert(source.path, jsonFor(source.form));
    };
    add(entry);
    for (const auto &dependency : dependencies) add(dependency);
    cmake += ")\ntarget_compile_features(workbench-form PRIVATE cxx_std_20)\n"
        "target_link_libraries(workbench-form PRIVATE PkgConfig::GTK4)\n";
    outputs.insert("CMakeLists.txt", cmake);
    QStringList written;
    for (auto item = outputs.cbegin(); item != outputs.cend(); ++item) {
        const auto filename = folder.filePath(item.key());
        if (!folder.mkpath(QFileInfo(item.key()).path())) {
            error = "Could not create the output directory for " + item.key();
            for (const auto &previous : written) QFile::remove(previous);
            return false;
        }
        if (!writeNew(filename, item.value(), error)) {
            for (const auto &previous : written) QFile::remove(previous);
            return false;
        }
        written.append(filename);
    }
    return true;
}

G_GNUC_BEGIN_IGNORE_DEPRECATIONS
void applyStyle(GtkWidget *widget, const Control &control) {
    const auto css = cssFor(control);
    if (css.isEmpty()) return;
    auto *provider = gtk_css_provider_new();
    gtk_css_provider_load_from_string(provider, css.toUtf8().constData());
    gtk_style_context_add_provider(gtk_widget_get_style_context(widget), GTK_STYLE_PROVIDER(provider),
                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(provider);
}
G_GNUC_END_IGNORE_DEPRECATIONS

GtkBuilder *makeBuilder(const Document &form, QString &error) {
    auto *builder = gtk_builder_new();
    const auto xml = xmlFor(form.controls);
    GError *failure = nullptr;
    if (gtk_builder_add_from_string(builder, xml.constData(), xml.size(), &failure)) return builder;
    error = QString::fromUtf8(failure->message);
    g_error_free(failure);
    g_object_unref(builder);
    return nullptr;
}

GtkWindow *preview(const Document &form, QString &error) {
    auto *builder = makeBuilder(form, error);
    if (!builder) return nullptr;
    auto *window = GTK_WINDOW(gtk_window_new());
    const auto title = form.title.toUtf8();
    gtk_window_set_title(window, title.constData());
    gtk_window_set_default_size(window, form.width, form.height);
    auto *fixed = GTK_FIXED(gtk_fixed_new());
    gtk_window_set_child(window, GTK_WIDGET(fixed));
    for (const auto &control : form.controls) {
        auto *widget = GTK_WIDGET(gtk_builder_get_object(builder, control.id.toUtf8().constData()));
        applyStyle(widget, control);
        gtk_widget_set_size_request(widget, control.width, control.height);
        gtk_fixed_put(fixed, widget, control.x, control.y);
    }
    g_object_unref(builder);
    return window;
}
}
