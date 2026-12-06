#include "window.h"
#include "widgets.h"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QXmlStreamReader>
#include <algorithm>
#include <optional>

namespace {
const QStringList presets{"LLVM", "Google", "Chromium", "Mozilla", "WebKit", "Microsoft", "GNU"};

std::optional<QList<Editor::Replacement>> parseEdits(const QByteArray &xml, const QByteArray &source) {
    QXmlStreamReader reader(xml);
    if (!reader.readNextStartElement() || reader.name() != u"replacements" ||
        reader.attributes().value("incomplete_format") == u"true") return std::nullopt;
    QList<Editor::Replacement> edits;
    qsizetype previous = 0;
    int characters = 0;
    const auto boundary = [&](qsizetype offset) {
        return offset == source.size() || (static_cast<unsigned char>(source.at(offset)) & 0xc0) != 0x80;
    };
    while (reader.readNextStartElement()) {
        if (reader.name() != u"replacement") return std::nullopt;
        bool offsetValid, lengthValid;
        const auto offset = reader.attributes().value("offset").toLongLong(&offsetValid);
        const auto length = reader.attributes().value("length").toLongLong(&lengthValid);
        if (!offsetValid || !lengthValid || offset < previous || offset > source.size() ||
            length < 0 || length > source.size() - offset || !boundary(offset) || !boundary(offset + length))
            return std::nullopt;
        characters += g_utf8_strlen(source.constData() + previous, offset - previous);
        const int count = g_utf8_strlen(source.constData() + offset, length);
        auto replacement = reader.readElementText();
        replacement.replace("\r\n", "\n").replace('\r', '\n');
        if (replacement.toUtf8() != source.mid(offset, length))
            edits.append({characters, characters + count, std::move(replacement)});
        characters += count;
        previous = offset + length;
    }
    while (!reader.atEnd()) reader.readNext();
    if (reader.hasError()) return std::nullopt;
    return edits;
}

GtkDropDown *stylePicker(const QStringList &choices, const QString &value) {
    auto *strings = gtk_string_list_new(nullptr);
    for (const auto &choice : choices) gtk_string_list_append(strings, choice.toUtf8().constData());
    auto *picker = GTK_DROP_DOWN(gtk_drop_down_new(G_LIST_MODEL(strings), nullptr));
    gtk_drop_down_set_selected(picker, qMax<qsizetype>(0, choices.indexOf(value)));
    return picker;
}
}

void Window::formatCode() {
    auto *editor = current();
    if (!editor || !isCpp(editor->path) || formatProcess_) return;
    const auto formatter = QStandardPaths::findExecutable("clang-format");
    if (formatter.isEmpty()) {
        notice("Install clang-format and make it available on PATH to format C++ code.");
        return;
    }
    const auto path = editor->path;
    const auto source = editor->text().toUtf8();
    const auto style = projectValue("project/formatStyle", "file").toString();
    const auto fallback = projectValue("project/formatFallback", "LLVM").toString();
    QStringList arguments{"--style=" + style, "--fallback-style=" + fallback,
                          "--assume-filename=" + path, "--output-replacements-xml"};
    GtkTextIter first, last;
    if (gtk_text_buffer_get_selection_bounds(editor->buffer(), &first, &last)) {
        const int firstLine = gtk_text_iter_get_line(&first);
        int lastLine = gtk_text_iter_get_line(&last);
        if (lastLine > firstLine && gtk_text_iter_starts_line(&last)) --lastLine;
        arguments.append(QString("--lines=%1:%2").arg(firstLine + 1).arg(lastLine + 1));
    }
    const std::shared_ptr<GtkTextBuffer> buffer(
        GTK_TEXT_BUFFER(g_object_ref(editor->buffer())), [](GtkTextBuffer *value) { g_object_unref(value); });
    auto *process = new QProcess(this);
    formatProcess_ = process;
    updateActions();
    process->setWorkingDirectory(QFileInfo(path).absolutePath());
    connect(process, &QProcess::started, this, [process, source] {
        process->write(source);
        process->closeWriteChannel();
    });
    const auto done = [this, process] {
        formatProcess_ = nullptr;
        process->deleteLater();
        if (!closing_) updateActions();
    };
    connect(process, &QProcess::errorOccurred, this, [this, done](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        done();
        if (!closing_) notice("Could not start clang-format.");
    });
    connect(process, &QProcess::finished, this, [this, process, done, buffer, path, source](int code, QProcess::ExitStatus status) {
        done();
        if (closing_) return;
        const auto found = std::find_if(editors_.begin(), editors_.end(), [&](const auto &entry) {
            return entry->buffer() == buffer.get() && entry->path == path;
        });
        if (found == editors_.end()) return;
        auto &target = **found;
        if (target.text().toUtf8() != source) {
            notice("The document changed while clang-format was running. Run Format Code again.");
            return;
        }
        if (status != QProcess::NormalExit || code != 0) {
            const auto error = QString::fromUtf8(process->readAllStandardError()).trimmed();
            notice(error.isEmpty() ? QString("clang-format failed.") : error.left(1200));
            return;
        }
        const auto edits = parseEdits(process->readAllStandardOutput(), source);
        if (!edits) {
            notice("clang-format could not format the complete range. Check the code for syntax errors.");
            return;
        }
        target.applyFormatting(*edits);
    });
    process->start(formatter, arguments);
}

void Window::formattingSettings() {
    using namespace widgets;
    QStringList choices{"Project configuration"};
    choices += presets;
    const auto style = projectValue("project/formatStyle", "file").toString();
    auto *styleField = stylePicker(choices, style == "file" ? choices.first() : style);
    auto *fallbackField = stylePicker(presets, projectValue("project/formatFallback", "LLVM").toString());
    gtk_widget_set_sensitive(GTK_WIDGET(fallbackField), gtk_drop_down_get_selected(styleField) == 0);
    g_signal_connect(styleField, "notify::selected", reinterpret_cast<GCallback>(+[](GtkDropDown *selection, GParamSpec *, gpointer data) {
        gtk_widget_set_sensitive(GTK_WIDGET(data), gtk_drop_down_get_selected(selection) == 0);
    }), fallbackField);
    auto *form = box(GTK_ORIENTATION_VERTICAL, 8);
    append(form, label("Style"));
    append(form, GTK_WIDGET(styleField));
    append(form, label("Fallback when the project has no .clang-format"));
    append(form, GTK_WIDGET(fallbackField));
    modal(GTK_WINDOW(window_), "Code Formatting", form, {{"_Cancel", GTK_RESPONSE_CANCEL}, {"_Apply", GTK_RESPONSE_ACCEPT}},
        [this, styleField, fallbackField](int response) {
            if (response != GTK_RESPONSE_ACCEPT) return;
            const auto style = gtk_drop_down_get_selected(styleField);
            const auto fallback = gtk_drop_down_get_selected(fallbackField);
            setProjectValue("project/formatStyle", style == 0 ? QString("file") : presets.value(style - 1, "LLVM"));
            setProjectValue("project/formatFallback", presets.value(fallback, "LLVM"));
        }, 420);
}
