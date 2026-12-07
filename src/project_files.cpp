#include "window.h"
#include "widgets.h"

#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>
#include <algorithm>
#include <utility>
#ifdef Q_OS_WIN
#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#endif

namespace {
#ifdef Q_OS_WIN
constexpr auto pathCase = Qt::CaseInsensitive;
#else
constexpr auto pathCase = Qt::CaseSensitive;
#endif

bool within(const QString &path, const QString &parent) {
    return !parent.isEmpty() && (path.compare(parent, pathCase) == 0 ||
           path.startsWith(parent.endsWith('/') ? parent : parent + '/', pathCase));
}

bool exists(const QString &path) {
    const QFileInfo info(path);
    return info.exists() || info.isSymLink();
}

QStringList topLevelItems(QStringList paths) {
    std::sort(paths.begin(), paths.end(), [](const QString &left, const QString &right) {
        return left.size() == right.size() ? left < right : left.size() < right.size();
    });
    QStringList result;
    for (const auto &path : paths) {
        if (std::none_of(result.cbegin(), result.cend(), [&](const QString &parent) { return within(path, parent); }))
            result.append(path);
    }
    return result;
}

QString gioError(GError *error) {
    const auto message = error ? QString::fromUtf8(error->message) : QStringLiteral("Unknown file system error.");
    g_clear_error(&error);
    return message;
}

bool moveItem(const QString &source, const QString &destination, QString &error) {
#ifdef Q_OS_WIN
    const auto from = QDir::toNativeSeparators(source).toStdWString();
    const auto to = QDir::toNativeSeparators(destination).toStdWString();
    if (MoveFileExW(from.c_str(), to.c_str(), 0)) return true;
    error = QString("Windows error %1 while moving %2.").arg(GetLastError()).arg(QFileInfo(source).fileName());
    return false;
#else
    auto *from = g_file_new_for_path(source.toUtf8().constData());
    auto *to = g_file_new_for_path(destination.toUtf8().constData());
    GError *problem = nullptr;
    const bool success = g_file_move(from, to, G_FILE_COPY_NOFOLLOW_SYMLINKS, nullptr, nullptr, nullptr, &problem);
    g_object_unref(from);
    g_object_unref(to);
    if (!success) error = gioError(problem);
    return success;
#endif
}

bool copyItem(const QString &source, const QString &destination, QString &error) {
    const QFileInfo info(source);
    if (info.isDir() && !info.isSymLink() && !info.isJunction()) {
        if (!QDir().mkdir(destination)) {
            error = "Could not create " + destination;
            return false;
        }
        for (const auto &child : QDir(source).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::System | QDir::Hidden))
            if (!copyItem(QDir(source).filePath(child), QDir(destination).filePath(child), error)) return false;
        return true;
    }
    auto *from = g_file_new_for_path(source.toUtf8().constData());
    auto *to = g_file_new_for_path(destination.toUtf8().constData());
    GError *problem = nullptr;
    const bool success = g_file_copy(from, to, G_FILE_COPY_NOFOLLOW_SYMLINKS, nullptr, nullptr, nullptr, &problem);
    g_object_unref(from);
    g_object_unref(to);
    if (!success) error = gioError(problem);
    return success;
}

bool trashItem(const QString &path, QString &error) {
#ifdef Q_OS_WIN
    const auto initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    auto result = initialized;
    if (SUCCEEDED(initialized) || initialized == RPC_E_CHANGED_MODE) {
        IFileOperation *operation = nullptr;
        result = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&operation));
        if (SUCCEEDED(result)) {
            result = operation->SetOperationFlags(FOFX_RECYCLEONDELETE | FOF_SILENT | FOF_NOERRORUI);
            IShellItem *item = nullptr;
            const auto nativePath = QDir::toNativeSeparators(path).toStdWString();
            if (SUCCEEDED(result)) result = SHCreateItemFromParsingName(nativePath.c_str(), nullptr, IID_PPV_ARGS(&item));
            if (SUCCEEDED(result)) result = operation->DeleteItem(item, nullptr);
            if (SUCCEEDED(result)) result = operation->PerformOperations();
            if (item) item->Release();
            operation->Release();
        }
    }
    if (SUCCEEDED(initialized)) CoUninitialize();
    if (SUCCEEDED(result) && !exists(path)) return true;
    error = "Could not send " + QFileInfo(path).fileName() + " to the Recycle Bin.";
    return false;
#else
    auto *file = g_file_new_for_path(path.toUtf8().constData());
    GError *problem = nullptr;
    const bool success = g_file_trash(file, nullptr, &problem);
    g_object_unref(file);
    if (!success) error = gioError(problem);
    return success;
#endif
}
}

bool Window::projectItemExists(const QString &path) const {
    const QFileInfo info(path);
    return path != project_ && within(path, project_) && exists(path) &&
           within(QDir(info.absolutePath()).canonicalPath(), project_);
}

QString Window::projectDirectory(const QString &path) const {
    if (path.isEmpty()) return {};
    const QFileInfo info(path);
    const auto directory = (info.isDir() && !info.isSymLink() && !info.isJunction())
        ? info.canonicalFilePath() : (exists(path) ? QDir(info.absolutePath()).canonicalPath() : QString{});
    return within(directory, project_) ? directory : QString{};
}

bool Window::renameProjectItem(const QString &source, const QString &destination, QString &error) {
    if (builder_.busy() || debugger_.state() != Debugger::State::Idle || program_.running()) {
        error = "Stop the running build or program before renaming a project item.";
        return false;
    }
    const auto directory = QFileInfo(destination).absolutePath();
    if (!projectItemExists(source) || projectDirectory(directory) != directory) {
        error = "The file or folder is no longer available in this project.";
        return false;
    }
    if (exists(destination) && source.compare(destination, pathCase) != 0) {
        error = "That name is already in use.";
        return false;
    }
    if (!moveItem(source, destination, error)) return false;
    updateProjectPaths(source, destination);
    return true;
}

bool Window::transferProjectItems(QStringList paths, const QString &directory, bool move) {
    if (paths.isEmpty()) return false;
    if (directory.isEmpty() || projectDirectory(directory) != directory) {
        notice("Choose a destination folder inside the project.");
        return false;
    }
    if (move && (builder_.busy() || debugger_.state() != Debugger::State::Idle || program_.running())) {
        notice("Stop the running build or program before moving project items.");
        return false;
    }
    struct Transfer { QString source, destination, staged; };
    QList<Transfer> transfers;
    QSet<QString> destinations;
    for (auto &path : paths) {
        const QFileInfo info(path);
        const auto parent = QDir(info.absolutePath()).canonicalPath();
        if (parent.isEmpty() || !exists(path) || (move && !projectItemExists(path))) {
            notice("Could not find a transferable item at " + path);
            return false;
        }
        path = QDir(parent).filePath(info.fileName());
    }
    for (const auto &source : topLevelItems(paths)) {
        const QFileInfo info(source);
        if (info.isDir() && !info.isSymLink() && within(directory, source)) {
            notice("A folder cannot be placed inside itself.");
            return false;
        }
        auto destination = QDir(directory).filePath(info.fileName());
        if (source.compare(destination, pathCase) == 0) {
            if (move) continue;
            const auto base = info.isDir() || info.suffix().isEmpty() ? info.fileName() : info.completeBaseName();
            const auto extension = info.isDir() || info.suffix().isEmpty() ? QString{} : '.' + info.suffix();
            int number = 1;
            do {
                const auto suffix = number == 1 ? QStringLiteral(" - Copy") : QString(" - Copy %1").arg(number);
                destination = QDir(directory).filePath(base + suffix + extension);
                ++number;
            } while (exists(destination));
        }
        const auto key = pathCase == Qt::CaseSensitive ? destination : destination.toCaseFolded();
        if (exists(destination) || destinations.contains(key)) {
            notice("An item named " + QFileInfo(destination).fileName() + " already exists in the destination.");
            return false;
        }
        destinations.insert(key);
        transfers.append({source, destination, {}});
    }
    if (transfers.isEmpty()) return false;

    std::unique_ptr<QTemporaryDir> staging;
    QString error;
    if (!move) {
        staging = std::make_unique<QTemporaryDir>(QDir(directory).filePath(".visual-cpp2-copy-XXXXXX"));
        if (!staging->isValid()) {
            notice("Could not prepare the destination folder for copying.");
            return false;
        }
        for (qsizetype i = 0; i < transfers.size(); ++i) {
            auto &item = transfers[i];
            item.staged = staging->filePath(QString::number(i));
            if (!copyItem(item.source, item.staged, error)) {
                notice(error);
                return false;
            }
        }
    }

    QList<Transfer> completed;
    bool failed = false;
    for (const auto &item : std::as_const(transfers)) {
        if (moveItem(move ? item.source : item.staged, item.destination, error)) {
            completed.append(item);
            continue;
        }
        failed = true;
        QString rollbackError;
        for (auto i = completed.size(); i > 0; --i) {
            const auto &previous = completed.at(i - 1);
            if (moveItem(previous.destination, move ? previous.source : previous.staged, rollbackError))
                completed.removeAt(i - 1);
        }
        if (!completed.isEmpty()) error += "\nSome items remain in the destination folder.";
        break;
    }

    if (!completed.isEmpty()) {
        if (move) {
            for (const auto &item : completed) updateProjectPaths(item.source, item.destination);
        }
        treeSelection_.clear();
        for (const auto &item : completed) treeSelection_.insert(item.destination);
        treeAnchor_ = completed.first().destination;
        const auto relative = relativeProjectPath(directory);
        if (!relative.isEmpty() && relative != ".") expandedFolders_.insert(relative);
        refreshProjectItems();
    }
    if (failed) notice(error);
    return !failed;
}

void Window::deleteProjectItems() {
    if (treeSelection_.isEmpty()) return;
    if (builder_.busy() || debugger_.state() != Debugger::State::Idle || program_.running()) {
        notice("Stop the running build or program before deleting project items.");
        return;
    }
    const auto paths = topLevelItems(QStringList(treeSelection_.cbegin(), treeSelection_.cend()));
    const auto root = project_;
    const auto message = paths.size() == 1
        ? QString("Move %1 to the Trash?").arg(QFileInfo(paths.first()).fileName())
        : QString("Move %1 selected items to the Trash?").arg(paths.size());
    widgets::modal(GTK_WINDOW(window_), "Delete Project Items",
        widgets::label(message + "\nUnsaved changes in their tabs will be discarded."),
        {{"_Cancel", GTK_RESPONSE_CANCEL}, {"_Delete", GTK_RESPONSE_ACCEPT}},
        [this, root, paths](int response) {
            if (response != GTK_RESPONSE_ACCEPT || project_ != root) return;
            if (builder_.busy() || debugger_.state() != Debugger::State::Idle || program_.running()) return;
            QStringList errors;
            for (const auto &path : paths) {
                QString error;
                if (!projectItemExists(path)) errors.append("Item is no longer available: " + path);
                else if (trashItem(path, error)) updateProjectPaths(path, {});
                else errors.append(error);
            }
            refreshProjectItems();
            if (!errors.isEmpty()) notice(errors.join('\n'));
        });
}

void Window::updateProjectPaths(const QString &source, const QString &destination) {
    const auto replacement = [&](const QString &path) {
        if (!within(path, source)) return path;
        return destination.isEmpty() ? QString{} : destination + path.mid(source.size());
    };
    for (size_t i = editors_.size(); i > 0; --i) {
        auto &editor = *editors_[i - 1];
        if (!within(editor.path, source)) continue;
        if (destination.isEmpty()) removeEditor(&editor);
        else rebindEditorPath(editor, editor.path, replacement(editor.path));
    }
    for (size_t i = forms_.size(); i > 0; --i) {
        auto &form = *forms_[i - 1];
        if (!within(form.path(), source)) continue;
        if (destination.isEmpty()) removeForm(&form);
        else {
            form.setPath(replacement(form.path()));
            updateFormTab(form);
        }
    }

    QMap<QString, QList<int>> breakpoints;
    for (auto item = retainedBreakpoints_.cbegin(); item != retainedBreakpoints_.cend(); ++item) {
        const auto path = replacement(item.key());
        if (!path.isEmpty()) breakpoints.insert(path, item.value());
    }
    retainedBreakpoints_ = std::move(breakpoints);
    QSet<QString> expanded;
    for (const auto &folder : std::as_const(expandedFolders_)) {
        const auto relative = relativeProjectPath(replacement(QDir(project_).filePath(folder)));
        if (!relative.isEmpty()) expanded.insert(relative);
    }
    expandedFolders_ = std::move(expanded);
    QSet<QString> selection;
    for (const auto &path : std::as_const(treeSelection_)) {
        if (const auto newPath = replacement(path); !newPath.isEmpty()) selection.insert(newPath);
    }
    treeSelection_ = std::move(selection);
    treeAnchor_ = replacement(treeAnchor_);

    auto recent = settings_.value("recent/files").toStringList();
    for (auto &path : recent) path = replacement(path);
    recent.removeAll(QString{});
    recent.removeDuplicates();
    settings_.setValue("recent/files", recent);
    populateRecent(recentFiles_, "recent/files");
    const auto startup = projectValue("project/startupForm").toString();
    if (!startup.isEmpty()) {
        const auto path = QDir(project_).absoluteFilePath(startup);
        if (within(path, source)) setProjectValue("project/startupForm", relativeProjectPath(replacement(path)));
    }
    if (!options_.executable.isEmpty()) {
        const auto path = QDir(project_).absoluteFilePath(options_.executable);
        if (within(path, source)) {
            options_.executable = replacement(path);
            setProjectValue("project/executable", options_.executable);
        }
    }
}

void Window::refreshProjectItems() {
    treeActivePath_.clear();
    refreshProject();
    updateStatus();
    updateActions();
    updateBreakpoints();
    if (gitVisible()) refreshGit();
}
