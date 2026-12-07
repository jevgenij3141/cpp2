#include "window.h"
#include "project_wsl.h"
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
    QString error;
};

GitResult git(const QString &distribution, const QString &directory, const QStringList &arguments,
              std::stop_token stop, int timeout = 6000) {
    if (stop.stop_requested()) return {};
    QProcess process;
    if (distribution.isEmpty()) {
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("GIT_OPTIONAL_LOCKS", "0");
        process.setProcessEnvironment(environment);
        process.setWorkingDirectory(directory);
        process.start("git", arguments);
    } else {
        auto command = projectWsl::arguments(distribution, directory);
        command += {"--exec", "env", "GIT_OPTIONAL_LOCKS=0", "git"};
        process.start("wsl.exe", command + arguments);
    }
    if (!process.waitForStarted(1500)) return {-1, {}, process.errorString()};
    process.closeWriteChannel();
    QElapsedTimer timer;
    timer.start();
    while (!process.waitForFinished(40) && process.state() != QProcess::NotRunning) {
        if (stop.stop_requested() || (timeout && timer.elapsed() > timeout)) {
            process.kill();
            process.waitForFinished();
            return {-1, {}, "Git did not finish in time."};
        }
    }
    return {process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1,
            process.readAllStandardOutput(), QString::fromUtf8(process.readAllStandardError()).trimmed()};
}

struct Change {
    QString path, previous;
    QByteArray status;

    bool conflicted() const { return status.contains('U') || status == "AA" || status == "DD"; }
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

GitResult readStatus(const QString &distribution, const QString &root, const QString &scope, std::stop_token stop) {
    return git(distribution, root, {"--literal-pathspecs", "status", "--porcelain=v1", "-z",
        "--untracked-files=all", "--", scope}, stop);
}

QString gitFailure(const GitResult &result, const QString &fallback) {
    return result.error.isEmpty() ? fallback : result.error;
}

bool inScope(const QString &path, const QString &scope) {
    return scope == "." || path == scope || path.startsWith(scope + '/');
}

struct OperationResult {
    QString error;
    QStringList restored;
};

OperationResult commitProject(const QString &distribution, const QString &root, const QString &scope,
                              const QString &message, const QList<Change> &changes, std::stop_token stop) {
    const auto unmerged = git(distribution, root, {"ls-files", "-u", "-z"}, stop);
    if (unmerged.code) return {gitFailure(unmerged, "Could not check the Git index."), {}};
    if (!unmerged.output.isEmpty()) return {"Resolve the merge conflicts before committing.", {}};
    QStringList untracked;
    for (const auto &change : changes)
        if (change.status == "??") untracked.append(change.path);
    if (!untracked.isEmpty()) {
        const auto add = git(distribution, root,
            QStringList{"--literal-pathspecs", "add", "--intent-to-add", "--"} + untracked, stop, 0);
        if (add.code) return {gitFailure(add, "Could not add new project files."), {}};
    }
    const auto commit = git(distribution, root,
        {"--literal-pathspecs", "commit", "--only", "-m", message, "--", scope}, stop, 0);
    if (!commit.code) return {};
    const auto output = QString::fromUtf8(commit.output).trimmed();
    return {gitFailure(commit, output.isEmpty() ? QStringLiteral("Git could not create the commit.") : output), {}};
}

OperationResult discardProject(const QString &distribution, const QString &root, const QString &scope,
                               const QList<Change> &changes, std::stop_token stop) {
    QStringList tracked, untracked;
    for (const auto &change : changes) {
        if (change.status == "??") {
            untracked.append(change.path);
        } else {
            tracked.append(change.path);
            if (change.status.contains('R') && inScope(change.previous, scope)) tracked.append(change.previous);
        }
    }
    tracked.removeDuplicates();
    OperationResult result;
    if (!tracked.isEmpty()) {
        const auto head = git(distribution, root, {"rev-parse", "--verify", "--quiet", "HEAD"}, stop);
        if (head.code != 0 && head.code != 1) return {gitFailure(head, "Could not read HEAD."), {}};
        const auto restore = head.code == 1
            ? git(distribution, root, QStringList{"--literal-pathspecs", "rm", "--cached", "-f", "--ignore-unmatch", "--"} + tracked, stop, 0)
            : git(distribution, root, QStringList{"--literal-pathspecs", "restore", "--source=HEAD", "--staged", "--worktree", "--"} + tracked, stop, 0);
        if (restore.code) return {gitFailure(restore, "Could not restore the tracked files."), {}};
        if (head.code == 1) untracked += tracked;
        else {
            for (const auto &path : tracked) untracked.removeAll(path);
            result.restored = tracked;
        }
    }
    if (!untracked.isEmpty()) {
        untracked.removeDuplicates();
        const auto clean = git(distribution, root, QStringList{"--literal-pathspecs", "clean", "-f", "--"} + untracked, stop, 0);
        for (const auto &path : untracked) {
            const QFileInfo file(QDir(root).filePath(path));
            if (!file.exists() && !file.isSymLink()) result.restored.append(path);
        }
        const bool remaining = std::any_of(untracked.cbegin(), untracked.cend(), [&](const QString &path) {
            return !result.restored.contains(path);
        });
        if (clean.code || remaining) result.error = gitFailure(clean, "Some new files could not be removed.");
    }
    return result;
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

Comparison compare(const QString &distribution, const QString &root, const QString &path, const QString &previous,
                   bool added, std::stop_token stop) {
    Comparison result;
    QByteArray before, after;
    if (!added) {
        const auto old = git(distribution, root, {"show", "HEAD:" + previous}, stop);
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
    const auto diff = git(distribution, scratch.path(), {"diff", "--no-index", "--no-ext-diff", "--no-textconv",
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
    gitRefresh_ = iconButton("refresh");
    gtk_widget_set_tooltip_text(gitRefresh_, "Refresh Git changes");
    click(gitRefresh_, [this] { refreshGit(); });
    append(header, gitRefresh_);
    gitDiscard_ = button("Discard", [this] { showGitDiscardDialog(); });
    gtk_widget_set_tooltip_text(gitDiscard_, "Discard all changes in this project");
    append(header, gitDiscard_);
    gitCommit_ = button("Commit", [this] { showGitCommitDialog(); });
    gtk_widget_set_tooltip_text(gitCommit_, "Commit the changes in this project");
    append(header, gitCommit_);
    updateGitActions();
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
    gitRoot_.clear();
    gitConflictCheckRunning_ = false;
    gitConflicts_.clear();
    updateProjectConflictMarkers();
    gitHasChanges_ = false;
    updateGitActions();
    closeGitFileMenu();
    closeGitDiff();
    while (auto *child = gtk_widget_get_first_child(gitFiles_)) gtk_box_remove(GTK_BOX(gitFiles_), child);
    setText(gitStatus_, "Git Changes");
}

void Window::refreshGit() {
    if (gitOperationRunning_) return;
    gitWorker_.request_stop();
    const auto generation = ++gitGeneration_;
    gitConflictCheckRunning_ = false;
    gitRoot_.clear();
    gitHasChanges_ = false;
    updateGitActions();
    closeGitFileMenu();
    while (auto *child = gtk_widget_get_first_child(gitFiles_)) gtk_box_remove(GTK_BOX(gitFiles_), child);
    setText(gitStatus_, "Reading Git…");
    gitWorker_ = std::jthread([this, generation, project = project_](std::stop_token stop) {
        const auto distribution = projectWsl::distribution(project);
        const bool installed = distribution.isEmpty() ? !QStandardPaths::findExecutable("git").isEmpty()
            : git(distribution, project, {"--version"}, stop).code == 0;
        // A relative path back to the root also works when Git reports Linux paths
        // and the editor reads files through a Windows drive or a WSL share.
        const auto top = installed ? git(distribution, project, {"rev-parse", "--show-cdup"}, stop) : GitResult{};
        auto rootBytes = top.output;
        if (rootBytes.endsWith('\n')) rootBytes.chop(1);
        if (rootBytes.endsWith('\r')) rootBytes.chop(1);
        const auto root = rootBytes.isEmpty() ? project : QDir::cleanPath(QDir(project).absoluteFilePath(QString::fromUtf8(rootBytes)));
        QString branch, message;
        QList<Change> changes;
        if (!installed) message = distribution.isEmpty() ? QStringLiteral("Git is not installed.")
            : QString("Could not run Git in WSL (%1).").arg(distribution);
        else if (top.code) message = "No Git repository found.";
        else {
            auto name = git(distribution, root, {"symbolic-ref", "--short", "-q", "HEAD"}, stop);
            branch = QString::fromUtf8(name.output.trimmed());
            if (branch.isEmpty()) {
                const auto commit = git(distribution, root, {"rev-parse", "--short", "HEAD"}, stop);
                branch = "Detached HEAD " + QString::fromUtf8(commit.output.trimmed());
            }
            const auto scope = QDir(root).relativeFilePath(project);
            const auto status = readStatus(distribution, root, scope, stop);
            if (status.code) message = "Could not read Git status.";
            else {
                changes = parseStatus(status.output);
                std::stable_partition(changes.begin(), changes.end(), [](const Change &change) { return change.conflicted(); });
                if (changes.isEmpty()) message = "Working tree is clean.";
            }
        }
        if (stop.stop_requested()) return;
        QMetaObject::invokeMethod(this, [this, generation, root, branch, message, changes = std::move(changes)] {
            if (closing_ || generation != gitGeneration_) return;
            gitRoot_ = branch.isEmpty() ? QString{} : root;
            gitHasChanges_ = !changes.isEmpty();
            const QDir repository(root);
            QSet<QString> conflicts;
            for (const auto &change : changes)
                if (change.conflicted()) conflicts.insert(repository.absoluteFilePath(change.path));
            if (conflicts != gitConflicts_) {
                gitConflicts_ = std::move(conflicts);
                updateProjectConflictMarkers();
                for (const auto &editor : editors_) editor->setMergeConflictMode(gitConflicts_.contains(editor->path));
            }
            updateGitActions();
            setText(gitStatus_, branch.isEmpty() ? QString("Git Changes") : branch);
            gtk_widget_set_tooltip_text(gitStatus_, branch.toUtf8().constData());
            if (!message.isEmpty()) {
                auto *note = label(message, "dim-label");
                margins(note, 5);
                gtk_label_set_wrap(GTK_LABEL(note), TRUE);
                append(gitFiles_, note);
            }
            for (const auto &change : changes) {
                const bool added = change.status.startsWith('A') || change.status == "??";
                const auto absolutePath = repository.absoluteFilePath(change.path);
                auto *item = button("", [this, root, change, absolutePath, added] {
                    if (change.conflicted()) openGitConflict(absolutePath);
                    else openGitDiff(root, change.path, change.previous, added);
                });
                gtk_widget_add_css_class(item, "flat");
                auto *content = box(GTK_ORIENTATION_HORIZONTAL, 7);
                append(content, label(QString::fromLatin1(change.status), "dim-label"));
                auto *filename = label(change.path);
                gtk_label_set_ellipsize(GTK_LABEL(filename), PANGO_ELLIPSIZE_MIDDLE);
                gtk_widget_set_hexpand(filename, TRUE);
                append(content, filename);
                auto tooltip = change.path;
                if (change.conflicted()) {
                    append(content, icon("git-conflict", 16));
                    tooltip += "\nUnresolved Git conflict";
                    gtk_accessible_update_property(GTK_ACCESSIBLE(item), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                                   "Unresolved Git conflict", -1);
                }
                gtk_button_set_child(GTK_BUTTON(item), content);
                gtk_widget_set_tooltip_text(item, tooltip.toUtf8().constData());
                append(gitFiles_, item);
                struct FileMenu { Window *window; QString path, previous; };
                auto *context = gtk_gesture_click_new();
                gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(context), GDK_BUTTON_SECONDARY);
                g_signal_connect_data(context, "pressed", G_CALLBACK(+[](GtkGestureClick *gesture, int, double x, double y, gpointer data) {
                    const auto *menu = static_cast<FileMenu *>(data);
                    menu->window->showGitFileMenu(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture)),
                                                  x, y, menu->path, menu->previous);
                }), new FileMenu{this, change.path, change.status.contains('R') ? change.previous : change.path},
                +[](gpointer data, GClosure *) { delete static_cast<FileMenu *>(data); }, G_CONNECT_DEFAULT);
                gtk_widget_add_controller(item, GTK_EVENT_CONTROLLER(context));
            }
        }, Qt::QueuedConnection);
    });
}

void Window::checkGitConflicts() {
    if (closing_ || gitOperationRunning_ || gitConflictCheckRunning_ || gitRoot_.isEmpty()) return;
    gitConflictCheckRunning_ = true;
    const auto generation = gitGeneration_;
    const auto root = gitRoot_;
    const auto scope = QDir(root).relativeFilePath(project_);
    gitWorker_ = std::jthread([this, generation, root, scope](std::stop_token stop) {
        const auto result = git(projectWsl::distribution(root), root,
            {"--literal-pathspecs", "ls-files", "--unmerged", "-z", "--", scope}, stop);
        if (stop.stop_requested()) return;
        QSet<QString> conflicts;
        const QDir repository(root);
        for (const auto &record : result.output.split('\0')) {
            const auto tab = record.indexOf('\t');
            if (tab >= 0) conflicts.insert(repository.absoluteFilePath(QString::fromUtf8(record.mid(tab + 1))));
        }
        QMetaObject::invokeMethod(this, [this, generation, ok = result.code == 0, conflicts = std::move(conflicts)] {
            if (closing_ || gitGeneration_ != generation) return;
            gitConflictCheckRunning_ = false;
            if (ok && conflicts != gitConflicts_) refreshGit();
        }, Qt::QueuedConnection);
    });
}

void Window::openGitConflict(const QString &path) {
    if (!QFileInfo(path).isFile()) {
        notice("Git reports an unresolved conflict for this path. There is no file to open in the working tree.");
        return;
    }

    const auto canonical = QFileInfo(path).canonicalFilePath();
    const auto open = std::find_if(editors_.cbegin(), editors_.cend(), [&](const auto &editor) {
        return editor->path == canonical;
    });
    if (open != editors_.cend() && !(*open)->modified()) {
        QFile source(canonical);
        constexpr qint64 maxEditorBytes = 8 * 1024 * 1024;
        if (source.size() <= maxEditorBytes && source.open(QIODevice::ReadOnly)) {
            auto bytes = source.read(maxEditorBytes + 1);
            source.close();
            if (bytes.size() <= maxEditorBytes && bytes.isValidUtf8() && !bytes.contains('\0')) {
                if (bytes.startsWith("\xef\xbb\xbf")) bytes.remove(0, 3);
                const auto disk = QString::fromUtf8(bytes.replace("\r\n", "\n"));
                if (disk != (*open)->text() && Editor::firstMergeConflictLine(disk)) reloadGitFiles({canonical});
            }
        }
    }
    auto *editor = openFile(path);
    if (!editor) return;
    editor->setMergeConflictMode(true);
    const int line = Editor::firstMergeConflictLine(editor->text());
    if (line) editor->goTo(line);
    else notice("Git still reports an unresolved conflict for this file. No text conflict marker was found.");
}

void Window::updateGitActions() {
    const bool ready = !gitOperationRunning_ && gitHasChanges_ && !gitRoot_.isEmpty();
    gtk_widget_set_sensitive(gitRefresh_, !gitOperationRunning_);
    gtk_widget_set_sensitive(gitCommit_, ready);
    gtk_widget_set_sensitive(gitDiscard_, ready);
}

void Window::closeGitFileMenu() {
    if (auto *menu = std::exchange(gitFileMenu_, nullptr)) gtk_widget_unparent(menu);
}

void Window::showGitFileMenu(GtkWidget *row, double x, double y, const QString &path, const QString &previous) {
    if (gitOperationRunning_) return;
    closeGitFileMenu();
    auto *menu = gtk_popover_new();
    gitFileMenu_ = menu;
    gtk_widget_set_parent(menu, row);
    gtk_popover_set_has_arrow(GTK_POPOVER(menu), FALSE);
    const GdkRectangle location{static_cast<int>(x), static_cast<int>(y), 1, 1};
    gtk_popover_set_pointing_to(GTK_POPOVER(menu), &location);
    g_signal_connect(menu, "closed", G_CALLBACK(+[](GtkPopover *menu, gpointer data) {
        auto &self = *static_cast<Window *>(data);
        if (self.gitFileMenu_ == GTK_WIDGET(menu)) self.closeGitFileMenu();
    }), this);
    auto *discard = button("", [this, path, previous] { showGitDiscardDialog(path, previous); });
    gtk_widget_add_css_class(discard, "flat");
    auto *content = box(GTK_ORIENTATION_HORIZONTAL, 7);
    append(content, icon("remove", 17));
    append(content, label("Discard Changes…"));
    gtk_button_set_child(GTK_BUTTON(discard), content);
    gtk_accessible_update_property(GTK_ACCESSIBLE(discard), GTK_ACCESSIBLE_PROPERTY_LABEL, "Discard Changes", -1);
    gtk_popover_set_child(GTK_POPOVER(menu), discard);
    gtk_popover_popup(GTK_POPOVER(menu));
}

void Window::showGitCommitDialog() {
    if (!gitHasChanges_ || gitOperationRunning_ || gitRoot_.isEmpty()) return;
    auto *content = box(GTK_ORIENTATION_VERTICAL, 8);
    append(content, label("Commit message"));
    auto *entry = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(entry), GTK_WRAP_WORD_CHAR);
    gtk_widget_set_size_request(entry, 420, 100);
    gtk_accessible_update_property(GTK_ACCESSIBLE(entry), GTK_ACCESSIBLE_PROPERTY_LABEL, "Commit message", -1);
    append(content, scroll(entry));
    const auto project = project_;
    modal(GTK_WINDOW(window_), "Commit Project Changes", content,
          {{"_Cancel", GTK_RESPONSE_CANCEL}, {"_Commit", GTK_RESPONSE_ACCEPT}},
          [this, entry, project](int response) {
        if (response != GTK_RESPONSE_ACCEPT || project_ != project || gitOperationRunning_) return;
        GtkTextIter start, end;
        auto *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(entry));
        gtk_text_buffer_get_bounds(buffer, &start, &end);
        auto *raw = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
        const auto message = QString::fromUtf8(raw).trimmed();
        g_free(raw);
        if (message.isEmpty()) { notice("Enter a commit message."); return; }
        if (hasUnsavedDocuments()) { notice("Save open files before committing."); return; }
        runGitOperation(GitOperation::Commit, message);
    });
    gtk_widget_grab_focus(entry);
}

void Window::showGitDiscardDialog(const QString &path, const QString &previous) {
    closeGitFileMenu();
    if (!gitHasChanges_ || gitOperationRunning_ || gitRoot_.isEmpty()) return;
    const auto project = project_;
    const auto root = gitRoot_;
    const auto prompt = path.isEmpty()
        ? QStringLiteral("Discard all Git changes in the open project?")
        : QString("Discard Git changes to %1?").arg(path);
    auto *text = label(prompt + "\nTracked files will be restored to the last commit and new files will be removed.");
    gtk_label_set_wrap(GTK_LABEL(text), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(text), 54);
    modal(GTK_WINDOW(window_), "Discard Git Changes", text,
          {{"_Cancel", GTK_RESPONSE_CANCEL}, {"_Discard", GTK_RESPONSE_ACCEPT}},
          [this, project, root, path, previous](int response) {
        if (response != GTK_RESPONSE_ACCEPT || project_ != project || gitRoot_ != root || gitOperationRunning_) return;
        const auto affected = [&](const QString &file) {
            const auto relative = QDir(root).relativeFilePath(file);
            return path.isEmpty() ? inScope(relative, QDir(root).relativeFilePath(project)) :
                relative == path || relative == previous;
        };
        const bool unsaved = std::any_of(editors_.cbegin(), editors_.cend(), [&](const auto &editor) {
            return editor->modified() && affected(editor->path);
        }) || std::any_of(forms_.cbegin(), forms_.cend(), [&](const auto &form) {
            return form->modified() && affected(form->path());
        });
        if (unsaved) { notice("Save or close the affected open files before discarding Git changes."); return; }
        runGitOperation(GitOperation::Discard, {}, path);
    });
}

void Window::runGitOperation(GitOperation operation, const QString &message, const QString &path) {
    if (gitOperationRunning_ || gitRoot_.isEmpty()) return;
    const auto root = gitRoot_;
    const auto scope = QDir(root).relativeFilePath(project_);
    const auto distribution = projectWsl::distribution(root);
    gitWorker_.request_stop();
    ++gitGeneration_;
    closeGitFileMenu();
    closeGitDiff();
    gitOperationRunning_ = true;
    updateGitActions();
    setText(gitStatus_, operation == GitOperation::Commit ? "Committing…" : "Discarding…");
    gitOperationWorker_ = std::jthread([this, operation, root, scope, distribution, path, message](std::stop_token stop) {
        OperationResult result;
        const auto status = readStatus(distribution, root, scope, stop);
        if (status.code) {
            result.error = gitFailure(status, "Could not read Git status.");
        } else {
            auto changes = parseStatus(status.output);
            if (!path.isEmpty()) changes.removeIf([&](const Change &change) { return change.path != path; });
            if (changes.isEmpty()) result.error = "There are no matching changes.";
            else if (operation == GitOperation::Commit)
                result = commitProject(distribution, root, scope, message, changes, stop);
            else
                result = discardProject(distribution, root, scope, changes, stop);
        }
        if (stop.stop_requested()) return;
        for (auto &file : result.restored) file = QDir(root).absoluteFilePath(file);
        QMetaObject::invokeMethod(this, [this, result = std::move(result)] {
            gitOperationRunning_ = false;
            if (closing_) return;
            if (!result.restored.isEmpty()) {
                reloadGitFiles(result.restored);
                refreshProject();
            }
            refreshGit();
            if (!result.error.isEmpty()) notice(result.error);
        }, Qt::QueuedConnection);
    });
}

void Window::reloadGitFiles(const QStringList &paths) {
    struct Reopen { QString path; int line, column; };
    QList<Reopen> reopen;
    const auto *activeEditor = current();
    const auto activePath = activeEditor ? activeEditor->path : currentForm() ? currentForm()->path() : QString{};
    for (size_t i = editors_.size(); i > 0; --i) {
        auto *editor = editors_[i - 1].get();
        if (!paths.contains(editor->path) || editor->modified()) continue;
        if (QFileInfo(editor->path).isFile()) reopen.append({editor->path, editor->line(), editor->column()});
        removeEditor(editor);
    }
    for (size_t i = forms_.size(); i > 0; --i) {
        auto *form = forms_[i - 1].get();
        if (!paths.contains(form->path()) || form->modified()) continue;
        if (QFileInfo(form->path()).isFile()) reopen.append({form->path(), 0, 0});
        removeForm(form);
    }
    for (const auto &entry : reopen) {
        if (!entry.line) openForm(entry.path);
        else if (auto *editor = openFile(entry.path)) editor->goTo(entry.line, entry.column);
    }
    if (!activePath.isEmpty() && QFileInfo(activePath).isFile()) openPath(activePath);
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
        auto comparison = compare(projectWsl::distribution(root), root, path, previous, added, stop);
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
