#include "window.h"
#include "widgets.h"
#include "icons.h"
#include "language.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QSaveFile>
#include <algorithm>

using namespace widgets;

namespace {
void emptyBox(GtkWidget *widget) {
    while (auto *child = gtk_widget_get_first_child(widget)) gtk_box_remove(GTK_BOX(widget), child);
}

bool writeFile(const QString &path, const QByteArray &data) {
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
}

bool writeNewFile(const QString &path, const QByteArray &data) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return false;
    const bool written = file.write(data) == data.size() && file.flush();
    file.close();
    if (!written) file.remove();
    return written;
}

}

bool Window::isCpp(const QString &path) {
    return languageForPath(path) == Language::Cpp;
}



bool Window::isTranslationUnit(const QString &path) {
    static const QStringList suffixes{"c", "cc", "cpp", "cxx", "c++"};
    return suffixes.contains(QFileInfo(path).suffix().toLower());
}

void Window::choose(GtkFileChooserAction mode, const char *title, const QString &suggestion,
                    std::function<void(QString)> callback) {
    auto *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, title);
    auto *initial = g_file_new_for_path(project_.toUtf8().constData());
    gtk_file_dialog_set_initial_folder(dialog, initial);
    g_object_unref(initial);
    if (!suggestion.isEmpty()) gtk_file_dialog_set_initial_name(dialog, suggestion.toUtf8().constData());
    struct Request {
        QPointer<Window> window;
        GtkFileChooserAction mode;
        std::function<void(QString)> callback;
    };
    auto *request = new Request{this, mode, std::move(callback)};
    auto finished = +[](GObject *object, GAsyncResult *result, gpointer data) {
        const std::unique_ptr<Request> request(static_cast<Request *>(data));
        auto *dialog = GTK_FILE_DIALOG(object);
        GFile *file = nullptr;
        GError *error = nullptr;
        switch (request->mode) {
        case GTK_FILE_CHOOSER_ACTION_OPEN: file = gtk_file_dialog_open_finish(dialog, result, &error); break;
        case GTK_FILE_CHOOSER_ACTION_SAVE: file = gtk_file_dialog_save_finish(dialog, result, &error); break;
        case GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER: file = gtk_file_dialog_select_folder_finish(dialog, result, &error); break;
        }
        auto *path = file ? g_file_get_path(file) : nullptr;
        if (request->window && !request->window->closing_) {
            if (path) request->callback(QString::fromUtf8(path));
            else if (file) request->window->notice("Select a file or folder on the local filesystem.");
            else if (error && !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED) &&
                     !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
                request->window->notice(QString::fromUtf8(error->message));
        }
        g_free(path);
        g_clear_object(&file);
        g_clear_error(&error);
    };
    auto *parent = GTK_WINDOW(window_);
    switch (mode) {
    case GTK_FILE_CHOOSER_ACTION_OPEN: gtk_file_dialog_open(dialog, parent, nullptr, finished, request); break;
    case GTK_FILE_CHOOSER_ACTION_SAVE: gtk_file_dialog_save(dialog, parent, nullptr, finished, request); break;
    case GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER: gtk_file_dialog_select_folder(dialog, parent, nullptr, finished, request); break;
    }
    g_object_unref(dialog);
}

void Window::confirm(const QString &prompt, std::function<void()> save, std::function<void()> discard) {
    auto *message = label(prompt);
    gtk_label_set_wrap(GTK_LABEL(message), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(message), 52);
    modal(GTK_WINDOW(window_), "Keep Changes", message, {{"_Cancel", GTK_RESPONSE_CANCEL},
         {"_Discard", GTK_RESPONSE_REJECT}, {"_Save", GTK_RESPONSE_ACCEPT}},
         [save = std::move(save), discard = std::move(discard)](int response) {
        if (response == GTK_RESPONSE_ACCEPT) save();
        if (response == GTK_RESPONSE_REJECT) discard();
    });
}

void Window::notice(const QString &message) {
    auto *text = label(message);
    gtk_label_set_wrap(GTK_LABEL(text), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(text), 60);
    modal(GTK_WINDOW(window_), "Visual CPP2", text, {{"_OK", GTK_RESPONSE_ACCEPT}}, [](int) {});
}

void Window::newFile() {
    choose(GTK_FILE_CHOOSER_ACTION_SAVE, "Create C++ File", "main.cpp", [this](const QString &path) {
        if (QFileInfo::exists(path)) { openFile(path); return; }
        if (!writeNewFile(path, {})) { notice("Could not create " + path); return; }
        refreshProject();
        openFile(path);
    });
}

void Window::setProject(const QString &directory, const QString &entry) {
    if (gitOperationRunning_) {
        notice("Wait for the Git operation to finish before switching projects.");
        return;
    }
    const auto canonical = QFileInfo(directory).canonicalFilePath();
    if (canonical.isEmpty() || !QFileInfo(canonical).isDir()) return;
    if (canonical == project_) {
        rememberRecent(recentProjects_, "recent/projects", canonical);
        refreshProject();
        if (!entry.isEmpty()) openPath(entry);
        refreshGit();
        return;
    }
    if (builder_.busy() || debugger_.state() != Debugger::State::Idle || program_.running()) {
        notice("Stop the running build or program before switching projects.");
        return;
    }
    const auto activate = [this, canonical, entry] {
        activateProject(canonical, entry);
        rememberRecent(recentProjects_, "recent/projects", canonical);
    };
    if (hasUnsavedDocuments()) {
        confirm("Save modified files before switching projects?", [this, activate] {
            if (saveAll()) activate();
        }, activate);
    } else activate();
}

void Window::activateProject(const QString &directory, const QString &entry) {
    if (gtk_widget_get_mapped(window_)) saveProjectState();
    restoringLayout_ = true;
    resetGit();
    while (!editors_.empty()) removeEditor(editors_.back().get());
    while (!forms_.empty()) removeForm(forms_.back().get());
    retainedBreakpoints_.clear();
    treeActivePath_.clear();
    treeSelection_.clear();
    treeAnchor_.clear();
    project_ = directory;
    projectState_ = std::make_unique<QSettings>(QDir(project_).filePath(".classiccpp.ini"), QSettings::IniFormat);

    options_.command = projectValue("project/buildCommand").toString();
    options_.executable = projectValue("project/executable").toString();
    options_.arguments = projectValue("project/arguments").toString();
    options_.compiler = projectValue("project/compiler", "g++").toString();
    options_.standard = projectValue("project/standard", "c++20").toString();
    watches_ = projectValue("project/watches").toStringList();
    searchText_ = projectValue("editor/search").toString();
    resetProjectSearch();
    lineHighlighting_ = projectValue("editor/highlighting", true).toBool();
    completion_.configure(project_, options_.standard);
    refreshWatches();
    auto *log = gtk_text_view_get_buffer(GTK_TEXT_VIEW(log_));
    gtk_text_buffer_set_text(log, "", 0);
    appendLog("Project directory: " + project_ + "\n");
    shell_.launchShell(project_);
    program_.stop();
    gtk_window_set_title(GTK_WINDOW(window_), (QDir(project_).dirName() + " — Visual CPP2").toUtf8().constData());
    applyAppearance();
    restoreProjectState();
    restoringLayout_ = false;
    if (!entry.isEmpty()) openPath(entry);
    updateActions();
    updateBreakpoints();
    updateStatus();
    refreshGit();
}

void Window::createProject(const QString &directory, const QMap<QString, QByteArray> &files, const QString &entry) {
    if (builder_.busy() || debugger_.state() != Debugger::State::Idle || program_.running()) {
        notice("Stop the running build or program before creating a project.");
        return;
    }
    QDir folder(directory);
    auto entries = folder.entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    entries.removeAll(".classiccpp.ini");
    if (!entries.isEmpty()) {
        notice("Choose an empty folder for the new project.");
        return;
    }
    QStringList created;
    for (auto file = files.cbegin(); file != files.cend(); ++file) {
        const auto path = folder.filePath(file.key());
        if (file.value().isEmpty() || !writeNewFile(path, file.value())) {
            for (const auto &saved : created) QFile::remove(saved);
            notice("Could not create " + path);
            return;
        }
        created.append(path);
    }
    setProject(directory, folder.filePath(entry));
}

void Window::refreshProject() {
    closeProjectMenu();
    cancelProjectName();
    const auto title = QDir(project_).dirName();
    setText(projectName_, title.isEmpty() ? project_ : title);
    gtk_widget_set_tooltip_text(projectName_, project_.toUtf8().constData());
    emptyBox(files_);
    populate(files_, project_, 0);
    updateProjectSelection();
}

namespace {
void selectTreeFile(GtkWidget *widget, const QByteArray &path) {
    if (const auto *file = static_cast<const char *>(g_object_get_data(G_OBJECT(widget), "project-path"))) {
        if (path == file) gtk_widget_add_css_class(widget, "current-file");
        else gtk_widget_remove_css_class(widget, "current-file");
        return;
    }
    for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
        selectTreeFile(child, path);
}
}

void Window::markProjectFile() {
    auto *editor = current();
    auto *form = currentForm();
    const auto path = editor ? editor->path : form ? form->path() : QString{};
    if (path == treeActivePath_) return;
    treeActivePath_ = path;
    selectTreeFile(files_, path.toUtf8());
}

void Window::populate(GtkWidget *container, const QString &directory, int depth) {
    const auto entries = QDir(directory).entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot,
                                                       QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);
    if (depth > 64) return;
    for (const auto &info : entries) {
        const auto path = info.absoluteFilePath();
        if (info.isDir() && !info.isSymLink() && !info.isJunction()) {
            auto *expander = gtk_expander_new(nullptr);
            auto *name = label(info.fileName());
            gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
            auto *heading = box(GTK_ORIENTATION_HORIZONTAL, 6);
            auto *folderIcon = icon("folder", 19);
            append(heading, folderIcon);
            append(heading, name);
            gtk_expander_set_label_widget(GTK_EXPANDER(expander), heading);
            gtk_widget_add_css_class(expander, "project-folder");
            auto *contents = box(GTK_ORIENTATION_VERTICAL);
            gtk_widget_set_margin_start(contents, 16);
            gtk_widget_add_css_class(contents, "project-branch");
            gtk_expander_set_child(GTK_EXPANDER(expander), contents);
            gtk_widget_set_tooltip_text(expander, path.toUtf8().constData());
            using Expand = std::function<void(bool)>;
            g_signal_connect_data(expander, "notify::expanded", reinterpret_cast<GCallback>(+[](GObject *object, GParamSpec *, gpointer data) {
                (*static_cast<Expand *>(data))(gtk_expander_get_expanded(GTK_EXPANDER(object)));
            }), new Expand([this, contents, path, depth, folderIcon](bool expanded) {
                icons::setRole(GTK_IMAGE(folderIcon), expanded ? "folder-open" : "folder", iconPack_);
                const auto relative = relativeProjectPath(path);
                if (expanded) expandedFolders_.insert(relative);
                else expandedFolders_.remove(relative);
                if (!expanded || g_object_get_data(G_OBJECT(contents), "expanded-once")) return;
                g_object_set_data(G_OBJECT(contents), "expanded-once", GINT_TO_POINTER(1));
                populate(contents, path, depth + 1);
            }),
            +[](gpointer pointer, GClosure *) { delete static_cast<Expand *>(pointer); }, G_CONNECT_DEFAULT);
            bindProjectTreeRow(heading, path, expander);
            append(container, expander);
            if (expandedFolders_.contains(relativeProjectPath(path)))
                gtk_expander_set_expanded(GTK_EXPANDER(expander), TRUE);
        } else if (info.isFile()) {
            auto *item = button("", [this, path] {
                selectProjectItems(path);
                if (gitConflicts_.contains(path)) openGitConflict(path);
                else openPath(path);
            });
            auto *content = box(GTK_ORIENTATION_HORIZONTAL, 6);
            append(content, icon(icons::fileRole(info.fileName()), 22));
            auto *name = label(info.fileName());
            gtk_widget_set_hexpand(name, TRUE);
            append(content, name);
            gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
            auto *conflict = icon("git-conflict", 16);
            gtk_widget_set_tooltip_text(conflict, "Unresolved Git conflict");
            gtk_widget_set_visible(conflict, gitConflicts_.contains(path));
            append(content, conflict);
            g_object_set_data(G_OBJECT(item), "git-conflict-icon", conflict);
            gtk_button_set_child(GTK_BUTTON(item), content);
            gtk_widget_add_css_class(item, "flat");
            gtk_widget_add_css_class(item, "project-file");
            g_object_set_data_full(G_OBJECT(item), "project-path", g_strdup(path.toUtf8().constData()), g_free);
            if (path == treeActivePath_) gtk_widget_add_css_class(item, "current-file");
            gtk_widget_set_tooltip_text(item, path.toUtf8().constData());
            bindProjectTreeRow(item, path);
            append(container, item);
        }
    }
    if (entries.isEmpty()) append(container, label("Empty folder", "dim-label"));
}

Editor *Window::openFile(const QString &file) {
    if (file.isEmpty()) return nullptr;
    const QFileInfo info(file);
    const auto path = info.canonicalFilePath();
    for (auto &editor : editors_) {
        if (editor->path != path) continue;
        gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook_), gtk_notebook_page_num(GTK_NOTEBOOK(notebook_), editor->widget()));
        gtk_widget_grab_focus(editor->view());
        if (!restoringLayout_) rememberRecent(recentFiles_, "recent/files", path);
        return editor.get();
    }
    QFile source(path);
    if (!info.isFile() || !source.open(QIODevice::ReadOnly)) {
        notice("Could not open " + file);
        return nullptr;
    }
    if (source.size() > 8 * 1024 * 1024) {
        notice("The editor supports text files up to 8 MiB.");
        return nullptr;
    }
    auto bytes = source.readAll();
    if (source.error() != QFileDevice::NoError || bytes.contains('\0') || !bytes.isValidUtf8()) {
        notice("Could not read a UTF-8 text file at " + path);
        return nullptr;
    }
    const bool bom = bytes.startsWith("\xef\xbb\xbf");
    if (bom) bytes.remove(0, 3);
    const bool crlf = bytes.contains("\r\n");
    if (crlf) bytes.replace("\r\n", "\n");
    auto editor = std::make_unique<Editor>(path, QString::fromUtf8(bytes));
    auto *pointer = editor.get();
    pointer->setMergeConflictMode(gitConflicts_.contains(path));
    g_object_set_data(G_OBJECT(pointer->widget()), "editor", pointer);
    g_object_set_data(G_OBJECT(pointer->widget()), "bom", GINT_TO_POINTER(bom));
    g_object_set_data(G_OBJECT(pointer->widget()), "crlf", GINT_TO_POINTER(crlf));
    pointer->setHighlighting(lineHighlighting_);
    pointer->setTheme(projectValue("appearance/theme").toString());
    pointer->setLineNumbers(projectValue("appearance/lineNumbers", true).toBool());
    pointer->setMinimapVisible(projectValue("appearance/minimap", true).toBool());
    if (isCpp(path)) {
        pointer->setCompletion(&completion_);
        completion_.update(path, QString::fromUtf8(bytes));
    }
    for (const int line : retainedBreakpoints_.take(path)) pointer->toggleBreakpoint(line);
    auto *tab = box(GTK_ORIENTATION_HORIZONTAL, 6);
    auto *name = label(info.fileName());
    gtk_widget_set_tooltip_text(name, path.toUtf8().constData());
    g_object_set_data(G_OBJECT(pointer->widget()), "tab-label", name);
    auto *fileIcon = icon(icons::fileRole(info.fileName()), 18);
    g_object_set_data(G_OBJECT(pointer->widget()), "tab-file-icon", fileIcon);
    append(tab, fileIcon);
    append(tab, name);
    auto *close = iconButton("close");
    click(close, [this, pointer] { closeEditor(pointer); });
    gtk_widget_add_css_class(close, "flat");
    gtk_widget_set_tooltip_text(close, "Close file");
    append(tab, close);
    editors_.push_back(std::move(editor));
    const int page = gtk_notebook_append_page(GTK_NOTEBOOK(notebook_), pointer->widget(), tab);
    gtk_notebook_set_tab_reorderable(GTK_NOTEBOOK(notebook_), pointer->widget(), TRUE);
    pointer->onChange = [this, pointer] {
        if (closing_) return;
        updateTab(*pointer);
        updateStatus();
        updateActions();
        updateBreakpoints();
    };
    gtk_stack_set_visible_child_name(GTK_STACK(editorArea_), "editors");
    gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook_), page);
    gtk_widget_grab_focus(pointer->view());
    updateTab(*pointer);
    updateStatus();
    updateActions();
    updateBreakpoints();
    if (!restoringLayout_) rememberRecent(recentFiles_, "recent/files", path);
    return pointer;
}

Editor *Window::current() const {
    const int page = gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook_));
    if (page < 0) return nullptr;
    auto *widget = gtk_notebook_get_nth_page(GTK_NOTEBOOK(notebook_), page);
    return widget ? static_cast<Editor *>(g_object_get_data(G_OBJECT(widget), "editor")) : nullptr;
}

bool Window::save(Editor &editor) {
    auto data = editor.text().toUtf8();
    if (g_object_get_data(G_OBJECT(editor.widget()), "crlf")) data.replace("\n", "\r\n");
    if (g_object_get_data(G_OBJECT(editor.widget()), "bom")) data.prepend("\xef\xbb\xbf");
    if (!writeFile(editor.path, data)) {
        notice("Could not save " + editor.path);
        return false;
    }
    gtk_text_buffer_set_modified(editor.buffer(), FALSE);
    if (gitVisible()) refreshGit();
    return true;
}

bool Window::saveAll() {
    for (const auto &form : forms_) if (form->modified() && !saveForm(*form)) return false;
    for (const auto &editor : editors_) if (editor->modified() && !save(*editor)) return false;
    return true;
}

void Window::saveAs(Editor *editor) {
    choose(GTK_FILE_CHOOSER_ACTION_SAVE, "Save File As", QFileInfo(editor->path).fileName(),
           [this, editor](const QString &path) {
        const QFileInfo info(path);
        const auto canonicalDirectory = QDir(info.absolutePath()).canonicalPath();
        const auto destination = info.exists() ? info.canonicalFilePath() : QDir(canonicalDirectory).filePath(info.fileName());
        for (const auto &other : editors_) {
            if (other.get() != editor && other->path == destination) {
                notice("This file is already open in another tab.");
                return;
            }
        }
        const auto previous = editor->path;
        editor->path = destination;
        if (!save(*editor)) {
            editor->path = previous;
            return;
        }
        rebindEditorPath(*editor, previous, destination);
        updateBreakpoints();
        updateStatus();
        refreshProject();
    });
}

void Window::rebindEditorPath(Editor &editor, const QString &previous, const QString &destination) {
    if (previous != destination) completion_.close(previous);
    editor.path = destination;
    editor.setCompletion(isCpp(destination) ? &completion_ : nullptr);
    if (isCpp(destination)) completion_.update(destination, editor.text());
    editor.setHighlighting(lineHighlighting_);
    auto *fileIcon = GTK_IMAGE(g_object_get_data(G_OBJECT(editor.widget()), "tab-file-icon"));
    icons::setRole(fileIcon, icons::fileRole(QFileInfo(destination).fileName()), iconPack_);
    updateTab(editor);
}

void Window::closeEditor(Editor *editor) {
    if (!editor->modified()) { removeEditor(editor); return; }
    confirm("Save changes to " + QFileInfo(editor->path).fileName() + '?',
            [this, editor] { if (save(*editor)) removeEditor(editor); },
            [this, editor] { removeEditor(editor); });
}

void Window::removeEditor(Editor *editor) {
    completion_.close(editor->path);
    retainedBreakpoints_.insert(editor->path, editor->breakpoints());
    gtk_notebook_remove_page(GTK_NOTEBOOK(notebook_), gtk_notebook_page_num(GTK_NOTEBOOK(notebook_), editor->widget()));
    std::erase_if(editors_, [editor](const auto &entry) { return entry.get() == editor; });
    if (gtk_notebook_get_n_pages(GTK_NOTEBOOK(notebook_)) == 0) gtk_stack_set_visible_child_name(GTK_STACK(editorArea_), "welcome");
    updateStatus();
    updateActions();
    updateBreakpoints();
}

void Window::updateTab(Editor &editor) {
    auto *name = GTK_WIDGET(g_object_get_data(G_OBJECT(editor.widget()), "tab-label"));
    setText(name, QFileInfo(editor.path).fileName() + (editor.modified() ? " *" : ""));
    gtk_widget_set_tooltip_text(name, editor.path.toUtf8().constData());
}

void Window::updateBreakpoints() {
    auto all = retainedBreakpoints_;
    for (const auto &editor : editors_) all.insert(editor->path, editor->breakpoints());
    QSet<QString> locations;
    for (auto it = all.cbegin(); it != all.cend(); ++it)
        for (const auto line : it.value()) locations.insert(it.key() + ':' + QString::number(line));
    debugger_.setBreakpoints(locations);
}

void Window::find(bool backwards) {
    auto *editor = current();
    if (!editor) return;
    auto search = [this, editor, backwards](const QString &pattern) {
        searchText_ = pattern;
        auto *buffer = editor->buffer();
        GtkTextIter at, start, end;
        if (gtk_text_buffer_get_selection_bounds(buffer, &start, &end)) at = backwards ? start : end;
        else gtk_text_buffer_get_iter_at_mark(buffer, &at, gtk_text_buffer_get_insert(buffer));
        const auto needle = pattern.toUtf8();
        const auto match = [&](const GtkTextIter &position) {
            if (backwards) return gtk_text_iter_backward_search(&position, needle.constData(), GTK_TEXT_SEARCH_TEXT_ONLY, &start, &end, nullptr);
            return gtk_text_iter_forward_search(&position, needle.constData(), GTK_TEXT_SEARCH_TEXT_ONLY, &start, &end, nullptr);
        };
        if (!match(at)) {
            if (backwards) gtk_text_buffer_get_end_iter(buffer, &at);
            else gtk_text_buffer_get_start_iter(buffer, &at);
            if (!match(at)) { notice("Text not found: " + pattern); return; }
        }
        gtk_text_buffer_select_range(buffer, &start, &end);
        gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(editor->view()), gtk_text_buffer_get_insert(buffer), .15, FALSE, 0, 0);
        gtk_widget_grab_focus(editor->view());
    };
    if (searchText_.isEmpty())
        promptEntry(GTK_WINDOW(window_), "Find", "Search for text in the current document", searchText_, search);
    else search(searchText_);
}

void Window::goToLine() {
    if (auto *editor = current()) {
        promptEntry(GTK_WINDOW(window_), "Go to Line", "Line number", QString::number(editor->line()), [this, editor](const QString &text) {
            bool ok;
            const int line = text.toInt(&ok);
            if (!ok || line < 1 || line > gtk_text_buffer_get_line_count(editor->buffer())) {
                notice("Enter a line number within the current document.");
                return;
            }
            editor->goTo(line);
            gtk_widget_grab_focus(editor->view());
        });
    }
}

void Window::projectSettings() {
    auto *form = box(GTK_ORIENTATION_VERTICAL, 10);
    auto *directory = label(project_, "dim-label");
    gtk_label_set_ellipsize(GTK_LABEL(directory), PANGO_ELLIPSIZE_MIDDLE);
    append(form, directory);
    const std::array<const char *, 5> captions{"Custom build command", "Executable path", "Program arguments",
        "Single-file compiler", "Single-file C++ standard"};
    const std::array<QString, 5> values{options_.command, options_.executable, options_.arguments, options_.compiler, options_.standard};
    const std::array<const char *, 5> hints{"Automatic (CMake or current C++ source)", "Automatic or path relative to project",
        "Optional shell-quoted arguments", "g++", "c++20"};
    std::array<GtkWidget *, 5> fields;
    for (size_t i = 0; i < fields.size(); ++i) {
        auto *row = box(GTK_ORIENTATION_VERTICAL, 3);
        append(row, label(captions[i]));
        fields[i] = gtk_entry_new();
        gtk_editable_set_text(GTK_EDITABLE(fields[i]), values[i].toUtf8().constData());
        gtk_entry_set_placeholder_text(GTK_ENTRY(fields[i]), hints[i]);
        gtk_entry_set_activates_default(GTK_ENTRY(fields[i]), TRUE);
        append(row, fields[i]);
        append(form, row);
    }
    auto startupForms = projectForms();
    const auto startup = projectValue("project/startupForm").toString();
    if (!startup.isEmpty() && !startupForms.contains(startup)) startupForms.append(startup);
    auto *formNames = gtk_string_list_new(nullptr);
    gtk_string_list_append(formNames, "Project executable");
    for (const auto &path : startupForms) gtk_string_list_append(formNames, path.toUtf8().constData());
    auto *startupChoice = gtk_drop_down_new(G_LIST_MODEL(formNames), nullptr);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(startupChoice), startupForms.indexOf(startup) + 1);
    append(form, label("Startup form (Run)"));
    append(form, startupChoice);
    modal(GTK_WINDOW(window_), "Project Settings", form, {{"_Cancel", GTK_RESPONSE_CANCEL},
        {"_Apply", GTK_RESPONSE_ACCEPT}}, [this, fields, startupChoice, startupForms](int response) {
        if (response != GTK_RESPONSE_ACCEPT) return;
        const auto value = [&](int i) { return QString::fromUtf8(gtk_editable_get_text(GTK_EDITABLE(fields[i]))).trimmed(); };
        options_ = {value(0), value(1), value(2), value(3).isEmpty() ? "g++" : value(3), value(4).isEmpty() ? "c++20" : value(4)};
        const auto selected = gtk_drop_down_get_selected(GTK_DROP_DOWN(startupChoice));
        setProjectValue("project/startupForm", selected > 0 && selected <= startupForms.size()
            ? startupForms.at(selected - 1) : QString{});
        setProjectValue("project/buildCommand", options_.command);
        setProjectValue("project/executable", options_.executable);
        setProjectValue("project/arguments", options_.arguments);
        setProjectValue("project/compiler", options_.compiler);
        setProjectValue("project/standard", options_.standard);
        completion_.configure(project_, options_.standard);
        updateActions();
    }, 580);
}

