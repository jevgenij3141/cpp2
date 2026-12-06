#include "window.h"
#include "widgets.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <algorithm>
#include <utility>

using namespace widgets;

namespace {
constexpr qint64 maxDiffBytes = 512 * 1024;

struct GitResult {
    int code = -1;
    QByteArray output;
};

GitResult git(const QString &directory, const QStringList &arguments, std::stop_token stop) {
    if (stop.stop_requested()) return {};
    QProcess process;
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert("GIT_OPTIONAL_LOCKS", "0");
    process.setProcessEnvironment(environment);
    process.setWorkingDirectory(directory);
    process.start("git", arguments);
    if (!process.waitForStarted(1500)) return {};
    QElapsedTimer timer;
    timer.start();
    while (!process.waitForFinished(40) && process.state() != QProcess::NotRunning) {
        if (stop.stop_requested() || timer.elapsed() > 6000) {
            process.kill();
            process.waitForFinished();
            return {};
        }
    }
    return {process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1,
            process.readAllStandardOutput()};
}

struct Change {
    QString path, previous;
    QByteArray status;
};

QList<Change> parseStatus(const QByteArray &output) {
    const auto records = output.split('\0');
    QList<Change> changes;
    for (qsizetype i = 0; i < records.size(); ++i) {
        const auto &record = records.at(i);
        if (record.size() < 4) continue;
        const auto status = record.left(2);
        const auto path = QString::fromUtf8(record.mid(3));
        QString previous = path;
        if ((status.contains('R') || status.contains('C')) && i + 1 < records.size())
            previous = QString::fromUtf8(records.at(++i));
        changes.append({path, previous, status});
    }
    return changes;
}

struct DiffSide {
    QString text;
    QList<int> changed, padding;
    int rows = 0;

    void append(const QString &line, bool color, bool blank) {
        if (color) changed.append(rows);
        if (blank) padding.append(rows);
        if (rows++) text += '\n';
        text += line;
    }
};

struct Comparison {
    DiffSide current, previous;
    QString error;
};

QStringList lines(const QByteArray &bytes) {
    if (bytes.isEmpty()) return {};
    auto result = QString::fromUtf8(bytes).split('\n');
    if (result.back().isEmpty()) result.removeLast();
    for (auto &line : result) if (line.endsWith('\r')) line.chop(1);
    return result;
}

Comparison compare(const QString &root, const QString &path, const QString &previous,
                   bool added, std::stop_token stop) {
    Comparison result;
    QByteArray before, after;
    if (!added) {
        const auto old = git(root, {"show", "HEAD:" + previous}, stop);
        if (old.code) { result.error = "Could not read the previous version from HEAD."; return result; }
        before = old.output;
    }
    QFile file(QDir(root).filePath(path));
    const QFileInfo info(file.fileName());
    if (info.isSymLink() || (info.exists() && !info.isFile())) {
        result.error = "Side-by-side comparison is available for regular text files.";
        return result;
    }
    if (info.exists()) {
        if (!file.open(QIODevice::ReadOnly)) { result.error = "Could not read the working file."; return result; }
        after = file.read(maxDiffBytes + 1);
        if (file.error() != QFileDevice::NoError) { result.error = "Could not read the working file."; return result; }
    }
    if (before.size() > maxDiffBytes || after.size() > maxDiffBytes || before.contains('\0') ||
        after.contains('\0') || !before.isValidUtf8() || !after.isValidUtf8()) {
        result.error = "The file is binary, is outside UTF-8, or exceeds the 512 KiB comparison limit.";
        return result;
    }

    QTemporaryDir scratch;
    QFile oldFile(scratch.filePath("previous")), newFile(scratch.filePath("current"));
    const auto write = [](QFile &target, const QByteArray &contents) {
        if (!target.open(QIODevice::WriteOnly)) return false;
        const bool ok = target.write(contents) == contents.size() && target.flush();
        target.close();
        return ok;
    };
    if (!scratch.isValid() || !write(oldFile, before) || !write(newFile, after)) {
        result.error = "Could not prepare the comparison.";
        return result;
    }
    const auto diff = git(scratch.path(), {"diff", "--no-index", "--no-ext-diff", "--no-textconv",
        "--no-color", "--unified=0", "--", "previous", "current"}, stop);
    if (diff.code != 0 && diff.code != 1) { result.error = "Git could not compare these versions."; return result; }

    const auto oldLines = lines(before), newLines = lines(after);
    int oldLine = 0, newLine = 0;
    static const QRegularExpression header(R"(^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@)");
    for (const auto &line : diff.output.split('\n')) {
        if (stop.stop_requested()) return {};
        if (!line.startsWith("@@ ")) continue;
        const auto match = header.match(QString::fromLatin1(line));
        if (!match.hasMatch()) continue;
        const int oldCount = match.capturedLength(2) ? match.captured(2).toInt() : 1;
        const int newCount = match.capturedLength(4) ? match.captured(4).toInt() : 1;
        const int oldStart = match.captured(1).toInt() - (oldCount != 0);
        const int newStart = match.captured(3).toInt() - (newCount != 0);
        while (oldLine < oldStart && newLine < newStart) {
            result.previous.append(oldLines.value(oldLine++), false, false);
            result.current.append(newLines.value(newLine++), false, false);
        }
        for (int i = 0; i < std::max(oldCount, newCount); ++i) {
            result.previous.append(i < oldCount ? oldLines.value(oldLine++) : QString{}, i < oldCount, i >= oldCount);
            result.current.append(i < newCount ? newLines.value(newLine++) : QString{}, i < newCount, i >= newCount);
        }
    }
    while (oldLine < oldLines.size() || newLine < newLines.size()) {
        result.previous.append(oldLines.value(oldLine++), false, false);
        result.current.append(newLines.value(newLine++), false, false);
    }
    return result;
}

GtkWidget *diffPane(const char *title, const DiffSide &side, bool current, GtkAdjustment *vertical) {
    auto *pane = box(GTK_ORIENTATION_VERTICAL, 4);
    auto *caption = label(title, "heading");
    gtk_widget_add_css_class(caption, "classic-panel-header");
    append(pane, caption);
    auto *text = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(text), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(text), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(text), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(text), GTK_WRAP_NONE);
    auto *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(text));
    gtk_text_buffer_set_text(buffer, (side.text + '\n').toUtf8().constData(), -1);
    auto *change = gtk_text_buffer_create_tag(buffer, nullptr, "paragraph-background", current ? "#c4ebcc" : "#ffd0d0",
        "foreground", "#18241c", nullptr);
    auto *gap = gtk_text_buffer_create_tag(buffer, nullptr, "paragraph-background", "#9d9d9d", nullptr);
    const auto paint = [&](const QList<int> &rows, GtkTextTag *tag) {
        for (const int line : rows) {
            GtkTextIter start, end;
            if (!gtk_text_buffer_get_iter_at_line(buffer, &start, line)) continue;
            end = start;
            if (!gtk_text_iter_forward_line(&end)) gtk_text_buffer_get_end_iter(buffer, &end);
            gtk_text_buffer_apply_tag(buffer, tag, &start, &end);
        }
    };
    paint(side.changed, change);
    paint(side.padding, gap);
    auto *frame = scroll(text);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(frame), GTK_POLICY_ALWAYS, GTK_POLICY_ALWAYS);
    gtk_scrolled_window_set_vadjustment(GTK_SCROLLED_WINDOW(frame), vertical);
    append(pane, frame);
    return pane;
}
}

GtkWidget *Window::makeGitPanel() {
    auto *panel = box(GTK_ORIENTATION_VERTICAL, 4);
    auto *header = box(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_add_css_class(header, "classic-panel-header");
    gitStatus_ = label("Git Changes");
    gtk_label_set_ellipsize(GTK_LABEL(gitStatus_), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(gitStatus_, TRUE);
    append(header, gitStatus_);
    auto *refresh = iconButton("refresh");
    gtk_widget_set_tooltip_text(refresh, "Refresh Git changes");
    click(refresh, [this] { refreshGit(); });
    append(header, refresh);
    append(panel, header);
    gitFiles_ = box(GTK_ORIENTATION_VERTICAL, 2);
    auto *frame = scroll(gitFiles_);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(frame), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    append(panel, frame);
    return panel;
}

bool Window::gitVisible() const {
    return sidebarStack_ && g_strcmp0(gtk_stack_get_visible_child_name(GTK_STACK(sidebarStack_)), "git") == 0;
}

void Window::showGitPanel() {
    showPanel(PanelId::Project, true);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(gitMode_), TRUE);
    gtk_stack_set_visible_child_name(GTK_STACK(sidebarStack_), "git");
    refreshGit();
}

void Window::resetGit() {
    gitWorker_.request_stop();
    ++gitGeneration_;
    closeGitDiff();
    while (auto *child = gtk_widget_get_first_child(gitFiles_)) gtk_box_remove(GTK_BOX(gitFiles_), child);
    setText(gitStatus_, "Git Changes");
}

void Window::refreshGit() {
    gitWorker_.request_stop();
    const auto generation = ++gitGeneration_;
    while (auto *child = gtk_widget_get_first_child(gitFiles_)) gtk_box_remove(GTK_BOX(gitFiles_), child);
    setText(gitStatus_, "Reading Git…");
    gitWorker_ = std::jthread([this, generation, project = project_](std::stop_token stop) {
        const bool installed = !QStandardPaths::findExecutable("git").isEmpty();
        const auto top = installed ? git(project, {"rev-parse", "--show-toplevel"}, stop) : GitResult{};
        auto rootBytes = top.output;
        if (rootBytes.endsWith('\n')) rootBytes.chop(1);
        const auto root = QString::fromUtf8(rootBytes);
        QString branch, message;
        QList<Change> changes;
        if (!installed) message = "Git is not installed.";
        else if (top.code) message = "No Git repository found.";
        else {
            auto name = git(root, {"symbolic-ref", "--short", "-q", "HEAD"}, stop);
            branch = QString::fromUtf8(name.output.trimmed());
            if (branch.isEmpty()) {
                const auto commit = git(root, {"rev-parse", "--short", "HEAD"}, stop);
                branch = "Detached HEAD " + QString::fromUtf8(commit.output.trimmed());
            }
            const auto scope = QDir(root).relativeFilePath(project);
            const auto status = git(root, {"--literal-pathspecs", "status", "--porcelain=v1", "-z",
                "--untracked-files=all", "--", scope}, stop);
            if (status.code) message = "Could not read Git status.";
            else {
                changes = parseStatus(status.output);
                if (changes.isEmpty()) message = "Working tree is clean.";
            }
        }
        if (stop.stop_requested()) return;
        QMetaObject::invokeMethod(this, [this, generation, root, branch, message, changes = std::move(changes)] {
            if (closing_ || generation != gitGeneration_) return;
            setText(gitStatus_, branch.isEmpty() ? QString("Git Changes") : branch);
            gtk_widget_set_tooltip_text(gitStatus_, branch.toUtf8().constData());
            if (!message.isEmpty()) {
                auto *note = label(message, "dim-label");
                margins(note, 5);
                gtk_label_set_wrap(GTK_LABEL(note), TRUE);
                append(gitFiles_, note);
            }
            for (const auto &change : changes) {
                const bool added = change.status.startsWith('A') || change.status == "??" || change.status == "AA";
                auto *item = button("", [this, root, change, added] {
                    openGitDiff(root, change.path, change.previous, added);
                });
                gtk_widget_add_css_class(item, "flat");
                auto *content = box(GTK_ORIENTATION_HORIZONTAL, 7);
                append(content, label(QString::fromLatin1(change.status), "dim-label"));
                auto *filename = label(change.path);
                gtk_label_set_ellipsize(GTK_LABEL(filename), PANGO_ELLIPSIZE_MIDDLE);
                append(content, filename);
                gtk_button_set_child(GTK_BUTTON(item), content);
                gtk_widget_set_tooltip_text(item, change.path.toUtf8().constData());
                append(gitFiles_, item);
            }
        }, Qt::QueuedConnection);
    });
}

void Window::openGitDiff(const QString &root, const QString &path, const QString &previous, bool added) {
    closeGitDiff();
    const auto generation = ++gitDiffGeneration_;
    gitDiff_ = box(GTK_ORIENTATION_VERTICAL);
    auto *tab = box(GTK_ORIENTATION_HORIZONTAL, 5);
    append(tab, icon("git-branch", 16));
    append(tab, label(QFileInfo(path).fileName() + " (Git)"));
    auto *close = iconButton("close");
    gtk_widget_add_css_class(close, "flat");
    click(close, [this] { closeGitDiff(); });
    append(tab, close);
    auto *loading = label("Comparing…", "dim-label");
    margins(loading, 8);
    append(gitDiff_, loading);
    const int page = gtk_notebook_append_page(GTK_NOTEBOOK(notebook_), gitDiff_, tab);
    gtk_stack_set_visible_child_name(GTK_STACK(editorArea_), "editors");
    gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook_), page);
    updateActions();
    gitDiffWorker_ = std::jthread([this, generation, root, path, previous, added](std::stop_token stop) {
        auto comparison = compare(root, path, previous, added, stop);
        if (stop.stop_requested()) return;
        QMetaObject::invokeMethod(this, [this, generation, comparison = std::move(comparison)] {
            if (closing_ || generation != gitDiffGeneration_ || !gitDiff_) return;
            auto *message = gtk_widget_get_first_child(gitDiff_);
            if (!comparison.error.isEmpty()) { setText(message, comparison.error); return; }
            gtk_box_remove(GTK_BOX(gitDiff_), message);
            auto *split = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
            gtk_widget_set_vexpand(split, TRUE);
            gtk_paned_set_wide_handle(GTK_PANED(split), TRUE);
            auto *vertical = GTK_ADJUSTMENT(gtk_adjustment_new(0, 0, 0, 0, 0, 0));
            gtk_paned_set_start_child(GTK_PANED(split), diffPane("Current · Working tree", comparison.current, true, vertical));
            gtk_paned_set_end_child(GTK_PANED(split), diffPane("Previous · HEAD", comparison.previous, false, vertical));
            gtk_paned_set_position(GTK_PANED(split), gtk_widget_get_width(gitDiff_) / 2);
            append(gitDiff_, split);
        }, Qt::QueuedConnection);
    });
}

void Window::closeGitDiff() {
    if (!gitDiff_) return;
    gitDiffWorker_.request_stop();
    ++gitDiffGeneration_;
    auto *page = std::exchange(gitDiff_, nullptr);
    gtk_notebook_remove_page(GTK_NOTEBOOK(notebook_), gtk_notebook_page_num(GTK_NOTEBOOK(notebook_), page));
    if (gtk_notebook_get_n_pages(GTK_NOTEBOOK(notebook_)) == 0)
        gtk_stack_set_visible_child_name(GTK_STACK(editorArea_), "welcome");
    updateActions();
}
