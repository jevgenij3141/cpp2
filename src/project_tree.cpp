#include "window.h"
#include "widgets.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <algorithm>
#include <utility>
#ifdef Q_OS_WIN
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#endif

namespace {
struct TreeRow {
    QString path;
    GtkWidget *folder;
};

const TreeRow *rowData(GtkWidget *widget) {
    return static_cast<const TreeRow *>(g_object_get_data(G_OBJECT(widget), "project-tree-row"));
}

GtkWidget *rowAt(GtkWidget *tree, double x, double y) {
    for (auto *widget = gtk_widget_pick(tree, x, y, GTK_PICK_DEFAULT);
         widget && widget != tree; widget = gtk_widget_get_parent(widget)) {
        if (rowData(widget)) return widget;
        if (GTK_IS_EXPANDER(widget)) {
            auto *heading = gtk_expander_get_label_widget(GTK_EXPANDER(widget));
            if (heading && rowData(heading)) return heading;
        }
    }
    return nullptr;
}

void collectRows(GtkWidget *widget, QList<GtkWidget *> &rows) {
    if (rowData(widget)) rows.append(widget);
    for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
        collectRows(child, rows);
}

GdkContentProvider *fileProvider(const QSet<QString> &paths) {
    std::vector<GFile *> files;
    files.reserve(paths.size());
    for (const auto &path : paths) files.push_back(g_file_new_for_path(path.toUtf8().constData()));
    GValue value = G_VALUE_INIT;
    g_value_init(&value, GDK_TYPE_FILE_LIST);
    g_value_take_boxed(&value, gdk_file_list_new_from_array(files.data(), files.size()));
    for (auto *file : files) g_object_unref(file);
    auto *provider = gdk_content_provider_new_for_value(&value);
    g_value_unset(&value);
    return provider;
}

QStringList filePaths(const GValue *value) {
    QStringList paths;
    if (!value || !G_VALUE_HOLDS(value, GDK_TYPE_FILE_LIST)) return paths;
    auto *files = static_cast<GdkFileList *>(g_value_get_boxed(value));
    if (!files) return paths;
    for (auto *node = gdk_file_list_get_files(files); node; node = node->next) {
        auto *path = g_file_get_path(G_FILE(node->data));
        if (path) paths.append(QDir::fromNativeSeparators(QString::fromUtf8(path)));
        g_free(path);
    }
    return paths;
}

bool validName(const QString &name) {
    if (name.trimmed().isEmpty() || name == "." || name == ".." ||
        name.contains('/') || name.contains('\\') || name.contains(QChar::Null)) return false;
#ifdef Q_OS_WIN
    for (const auto c : name) {
        if (c.unicode() < 32 || QStringLiteral("<>:\"|?*").contains(c)) return false;
    }
    if (name.endsWith('.') || name.endsWith(' ')) return false;
    const auto base = name.section('.', 0, 0).trimmed().toUpper();
    if (base == "CON" || base == "PRN" || base == "AUX" || base == "NUL" ||
        base == "CONIN$" || base == "CONOUT$") return false;
    if (base.size() == 4 && (base.startsWith("COM") || base.startsWith("LPT")) &&
        QStringLiteral("123456789¹²³").contains(base.back())) return false;
#endif
    return true;
}
}

void Window::setupProjectTree(GtkWidget *heading) {
    gtk_widget_set_vexpand(files_, TRUE);
    gtk_widget_set_focusable(files_, TRUE);
    for (auto *target : {files_, heading}) {
        auto *menu = gtk_gesture_click_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(menu), GDK_BUTTON_SECONDARY);
        gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(menu), GTK_PHASE_CAPTURE);
        g_signal_connect(menu, "pressed", G_CALLBACK(+[](GtkGestureClick *gesture, int, double x, double y, gpointer data) {
            auto &self = *static_cast<Window *>(data);
            auto *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
            auto *row = widget == self.files_ ? rowAt(widget, x, y) : nullptr;
            const auto path = row ? rowData(row)->path : QString{};
            if (!path.isEmpty() && !self.treeSelection_.contains(path)) self.selectProjectItems(path);
            gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
            self.showProjectMenu(path, widget, x, y);
        }), this);
        gtk_widget_add_controller(target, GTK_EVENT_CONTROLLER(menu));

        auto *drop = gtk_drop_target_new(GDK_TYPE_FILE_LIST, GDK_ACTION_MOVE);
        g_signal_connect(drop, "drop", G_CALLBACK(+[](GtkDropTarget *drop, const GValue *value, double x, double y, gpointer data) -> gboolean {
            auto &self = *static_cast<Window *>(data);
            auto *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(drop));
            auto *row = widget == self.files_ ? rowAt(widget, x, y) : nullptr;
            const auto folder = row ? self.projectDirectory(rowData(row)->path) : self.project_;
            return self.transferProjectItems(filePaths(value), folder, true);
        }), this);
        gtk_widget_add_controller(target, GTK_EVENT_CONTROLLER(drop));
    }

    auto *selection = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(selection), GDK_BUTTON_PRIMARY);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(selection), GTK_PHASE_CAPTURE);
    g_signal_connect(selection, "pressed", G_CALLBACK(+[](GtkGestureClick *gesture, int, double x, double y, gpointer data) {
        auto &self = *static_cast<Window *>(data);
        auto *row = rowAt(self.files_, x, y);
        if (!row) return;
        const auto modifiers = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(gesture));
        const auto &path = rowData(row)->path;
        if (modifiers & (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) {
            self.selectProjectItems(path, modifiers);
            gtk_widget_grab_focus(self.files_);
            gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
        } else if (!self.treeSelection_.contains(path)) {
            self.selectProjectItems(path);
        }
    }), this);
    gtk_widget_add_controller(files_, GTK_EVENT_CONTROLLER(selection));

    auto *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(keys), GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint key, guint, GdkModifierType modifiers, gpointer data) -> gboolean {
        auto &self = *static_cast<Window *>(data);
        if (self.treeNameEntry_) return FALSE;
        if (key == GDK_KEY_Delete && !self.treeSelection_.isEmpty()) self.deleteProjectItems();
        else if (key == GDK_KEY_F2 && self.treeSelection_.size() == 1)
            self.editProjectName(*self.treeSelection_.begin(), true);
        else if ((modifiers & GDK_CONTROL_MASK) && (key == GDK_KEY_c || key == GDK_KEY_x) && !self.treeSelection_.isEmpty())
            self.copyProjectItems(key == GDK_KEY_x);
        else if ((modifiers & GDK_CONTROL_MASK) && key == GDK_KEY_v)
            self.pasteProjectItems(self.treeSelection_.size() == 1 ? self.projectDirectory(*self.treeSelection_.begin()) : self.project_);
        else return FALSE;
        return TRUE;
    }), this);
    gtk_widget_add_controller(files_, GTK_EVENT_CONTROLLER(keys));
}

void Window::bindProjectTreeRow(GtkWidget *row, const QString &path, GtkWidget *folder) {
    g_object_set_data_full(G_OBJECT(row), "project-tree-row", new TreeRow{path, folder},
                           +[](gpointer data) { delete static_cast<TreeRow *>(data); });
    if (treeSelection_.contains(path)) gtk_widget_add_css_class(row, "project-selected");
    auto *drag = gtk_drag_source_new();
    gtk_drag_source_set_actions(drag, GDK_ACTION_MOVE);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(drag), GTK_PHASE_CAPTURE);
    g_signal_connect(drag, "prepare", G_CALLBACK(+[](GtkDragSource *source, double, double, gpointer data) -> GdkContentProvider * {
        auto &self = *static_cast<Window *>(data);
        auto *row = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(source));
        const auto &path = rowData(row)->path;
        if (!self.treeSelection_.contains(path)) self.selectProjectItems(path);
        return self.treeSelection_.isEmpty() ? nullptr : fileProvider(self.treeSelection_);
    }), this);
    gtk_widget_add_controller(row, GTK_EVENT_CONTROLLER(drag));
}

void Window::selectProjectItems(const QString &path, GdkModifierType modifiers) {
    if (modifiers & GDK_SHIFT_MASK) {
        QList<GtkWidget *> rows;
        collectRows(files_, rows);
        QStringList visible;
        for (auto *row : rows)
            if (gtk_widget_get_mapped(row)) visible.append(rowData(row)->path);
        const auto first = visible.indexOf(treeAnchor_);
        const auto last = visible.indexOf(path);
        if (first >= 0 && last >= 0) {
            if (!(modifiers & GDK_CONTROL_MASK)) treeSelection_.clear();
            for (auto i = std::min(first, last); i <= std::max(first, last); ++i) treeSelection_.insert(visible.at(i));
            updateProjectSelection();
            return;
        }
    }
    if (modifiers & GDK_CONTROL_MASK) {
        if (!treeSelection_.remove(path)) treeSelection_.insert(path);
    } else {
        treeSelection_ = {path};
    }
    treeAnchor_ = path;
    updateProjectSelection();
}

void Window::updateProjectSelection() {
    QList<GtkWidget *> rows;
    collectRows(files_, rows);
    for (auto *row : rows) {
        if (treeSelection_.contains(rowData(row)->path)) gtk_widget_add_css_class(row, "project-selected");
        else gtk_widget_remove_css_class(row, "project-selected");
    }
}

void Window::updateProjectConflictMarkers() {
    QList<GtkWidget *> rows;
    collectRows(files_, rows);
    for (auto *row : rows)
        if (auto *icon = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(row), "git-conflict-icon")))
            gtk_widget_set_visible(icon, gitConflicts_.contains(rowData(row)->path));
}

void Window::closeProjectMenu() {
    if (auto *menu = std::exchange(projectMenu_, nullptr)) gtk_widget_unparent(menu);
}

void Window::showProjectMenu(const QString &path, GtkWidget *anchor, double x, double y) {
    closeProjectMenu();
    const auto directory = path.isEmpty() ? project_ : projectDirectory(path);
    const bool items = !path.isEmpty() && !treeSelection_.isEmpty();
    auto *clipboard = gtk_widget_get_clipboard(files_);
    auto *menu = gtk_popover_new();
    projectMenu_ = menu;
    gtk_widget_set_parent(menu, anchor);
    gtk_popover_set_has_arrow(GTK_POPOVER(menu), FALSE);
    const GdkRectangle location{static_cast<int>(x), static_cast<int>(y), 1, 1};
    gtk_popover_set_pointing_to(GTK_POPOVER(menu), &location);
    g_signal_connect(menu, "closed", G_CALLBACK(+[](GtkPopover *menu, gpointer data) {
        auto &self = *static_cast<Window *>(data);
        if (self.projectMenu_ == GTK_WIDGET(menu)) self.closeProjectMenu();
    }), this);
    auto *panel = widgets::box(GTK_ORIENTATION_VERTICAL, 2);
    widgets::margins(panel, 4);
    gtk_popover_set_child(GTK_POPOVER(menu), panel);

    const auto command = [&](const char *name, const char *role, bool enabled, std::function<void()> run) {
        auto *button = widgets::button("", [this, run = std::move(run)] {
            closeProjectMenu();
            run();
        });
        gtk_widget_add_css_class(button, "flat");
        auto *contents = widgets::box(GTK_ORIENTATION_HORIZONTAL, 8);
        widgets::append(contents, icon(role, 17));
        widgets::append(contents, widgets::label(name));
        gtk_button_set_child(GTK_BUTTON(button), contents);
        gtk_widget_set_sensitive(button, enabled);
        gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
        widgets::append(panel, button);
    };
    const auto separator = [&] { widgets::append(panel, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL)); };

    command("Create Empty File", "new", !directory.isEmpty(), [this, directory] { editProjectName(directory, false); });
    command("Rename", "format", items && treeSelection_.size() == 1, [this, path] { editProjectName(path, true); });
    separator();
    command("Cut", "cut", items, [this] { copyProjectItems(true); });
    command("Copy", "copy", items, [this] { copyProjectItems(false); });
    command("Paste", "paste", !directory.isEmpty() &&
            gdk_content_formats_contain_gtype(gdk_clipboard_get_formats(clipboard), GDK_TYPE_FILE_LIST),
            [this, directory] { pasteProjectItems(directory); });
    separator();
    command("Copy Path", "document", items || !directory.isEmpty(), [this, path, directory] {
        QStringList copied = path.isEmpty() ? QStringList{directory}
                                            : QStringList(treeSelection_.cbegin(), treeSelection_.cend());
        copied.sort();
        for (auto &entry : copied) entry = QDir::toNativeSeparators(entry);
        gdk_clipboard_set_text(gtk_widget_get_clipboard(files_), copied.join('\n').toUtf8().constData());
        g_clear_object(&projectCut_);
    });
    command("Show in File Manager", "folder-open", !directory.isEmpty(), [this, path, directory] {
#ifdef Q_OS_WIN
        if (!path.isEmpty() && QFileInfo(path).isFile()) {
            const auto initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            HRESULT result = initialized;
            if (SUCCEEDED(initialized) || initialized == RPC_E_CHANGED_MODE) {
                PIDLIST_ABSOLUTE item = nullptr;
                const auto nativePath = QDir::toNativeSeparators(path).toStdWString();
                result = SHParseDisplayName(nativePath.c_str(), nullptr, &item, 0, nullptr);
                if (SUCCEEDED(result)) result = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
                CoTaskMemFree(item);
            }
            if (SUCCEEDED(initialized)) CoUninitialize();
            if (SUCCEEDED(result)) return;
        }
        const auto nativeDirectory = QDir::toNativeSeparators(directory).toStdWString();
        const auto opened = ShellExecuteW(nullptr, L"open", nativeDirectory.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(opened) <= 32) notice("Could not open " + directory + " in File Explorer.");
#else
        auto *file = g_file_new_for_path(directory.toUtf8().constData());
        auto *launcher = gtk_file_launcher_new(file);
        gtk_file_launcher_launch(launcher, GTK_WINDOW(window_), nullptr,
            +[](GObject *object, GAsyncResult *result, gpointer data) {
                const std::unique_ptr<QPointer<Window>> self(static_cast<QPointer<Window> *>(data));
                GError *error = nullptr;
                if (!gtk_file_launcher_launch_finish(GTK_FILE_LAUNCHER(object), result, &error) &&
                    *self && !(*self)->closing_)
                    (*self)->notice("Could not open the file manager: " + QString::fromUtf8(error->message));
                g_clear_error(&error);
            }, new QPointer<Window>(this));
        g_object_unref(launcher);
        g_object_unref(file);
#endif
    });
    if (!directory.isEmpty() && (path.isEmpty() || directory == path))
        command("Search in This Folder", "find", true, [this, directory] { searchInDirectory(directory); });
    separator();
    command("Delete", "remove", items, [this] { deleteProjectItems(); });
    gtk_popover_popup(GTK_POPOVER(menu));
}

void Window::cancelProjectName() {
    if (auto *row = std::exchange(treeRenamedRow_, nullptr)) gtk_widget_set_visible(row, TRUE);
    if (auto *entry = std::exchange(treeNameEntry_, nullptr))
        gtk_box_remove(GTK_BOX(gtk_widget_get_parent(entry)), entry);
}

void Window::editProjectName(const QString &path, bool rename) {
    cancelProjectName();
    const auto directory = rename ? QFileInfo(path).absolutePath() : path;
    if (projectDirectory(directory) != directory || (rename && !projectItemExists(path))) return;
    GtkWidget *container = files_;
    GtkWidget *previous = nullptr;
    if (rename || directory != project_) {
        QList<GtkWidget *> rows;
        collectRows(files_, rows);
        const auto found = std::find_if(rows.begin(), rows.end(), [&](GtkWidget *row) { return rowData(row)->path == path; });
        if (found == rows.end()) return;
        const auto *node = rowData(*found);
        if (rename) {
            treeRenamedRow_ = node->folder ? node->folder : *found;
            container = gtk_widget_get_parent(treeRenamedRow_);
            previous = gtk_widget_get_prev_sibling(treeRenamedRow_);
            gtk_widget_set_visible(treeRenamedRow_, FALSE);
        } else if (node->folder) {
            gtk_expander_set_expanded(GTK_EXPANDER(node->folder), TRUE);
            container = gtk_expander_get_child(GTK_EXPANDER(node->folder));
        } else return;
    }
    auto *entry = gtk_entry_new();
    treeNameEntry_ = entry;
    gtk_widget_add_css_class(entry, "project-name-entry");
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "File name");
    if (rename) gtk_editable_set_text(GTK_EDITABLE(entry), QFileInfo(path).fileName().toUtf8().constData());
    gtk_box_insert_child_after(GTK_BOX(container), entry, previous);

    struct Edit { Window *window; QString directory; QString source; };
    g_signal_connect_data(entry, "activate", G_CALLBACK(+[](GtkEntry *entry, gpointer data) {
        const auto edit = *static_cast<Edit *>(data);
        auto &self = *edit.window;
        const auto name = QString::fromUtf8(gtk_editable_get_text(GTK_EDITABLE(entry)));
        QString error;
        QString destination;
        if (!validName(name)) {
            error = "Enter a valid file name without folder separators.";
        } else {
            destination = QDir(edit.directory).filePath(name);
            if (edit.source.isEmpty()) {
                QFile file(destination);
                if (self.projectDirectory(edit.directory) != edit.directory || !file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
                    error = "Could not create " + name + ": " + file.errorString();
            } else if (destination != edit.source) {
                self.renameProjectItem(edit.source, destination, error);
            }
        }
        if (!error.isEmpty()) {
            gtk_entry_set_icon_from_icon_name(entry, GTK_ENTRY_ICON_SECONDARY, "dialog-error-symbolic");
            gtk_entry_set_icon_tooltip_text(entry, GTK_ENTRY_ICON_SECONDARY, error.toUtf8().constData());
            gtk_widget_add_css_class(GTK_WIDGET(entry), "error");
            return;
        }
        self.cancelProjectName();
        self.selectProjectItems(destination);
        self.refreshProjectItems();
    }), new Edit{this, directory, rename ? path : QString{}},
    +[](gpointer data, GClosure *) { delete static_cast<Edit *>(data); }, G_CONNECT_DEFAULT);
    auto *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(keys), GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint key, guint, GdkModifierType, gpointer data) -> gboolean {
        if (key != GDK_KEY_Escape) return FALSE;
        auto &self = *static_cast<Window *>(data);
        self.cancelProjectName();
        gtk_widget_grab_focus(self.files_);
        return TRUE;
    }), this);
    gtk_widget_add_controller(entry, GTK_EVENT_CONTROLLER(keys));
    gtk_widget_grab_focus(entry);
    gtk_editable_select_region(GTK_EDITABLE(entry), 0, -1);
}

void Window::copyProjectItems(bool cut) {
    if (treeSelection_.isEmpty()) return;
    auto *provider = fileProvider(treeSelection_);
    g_clear_object(&projectCut_);
    if (gdk_clipboard_set_content(gtk_widget_get_clipboard(files_), provider) && cut)
        projectCut_ = GDK_CONTENT_PROVIDER(g_object_ref(provider));
    g_object_unref(provider);
}

void Window::pasteProjectItems(const QString &directory) {
    if (directory.isEmpty()) return;
    struct Paste { QPointer<Window> window; QString project; QString directory; };
    gdk_clipboard_read_value_async(gtk_widget_get_clipboard(files_), GDK_TYPE_FILE_LIST, G_PRIORITY_DEFAULT, nullptr,
        +[](GObject *object, GAsyncResult *result, gpointer data) {
        const std::unique_ptr<Paste> request(static_cast<Paste *>(data));
        auto *clipboard = GDK_CLIPBOARD(object);
        const auto *value = gdk_clipboard_read_value_finish(clipboard, result, nullptr);
        auto *self = request->window.data();
        if (!self || self->closing_ || self->project_ != request->project) return;
        const auto paths = filePaths(value);
        if (paths.isEmpty()) {
            self->notice("Copy or cut a file or folder before pasting.");
            return;
        }
        const bool cut = self->projectCut_ && gdk_clipboard_get_content(clipboard) == self->projectCut_;
        if (self->transferProjectItems(paths, request->directory, cut) && cut) {
            gdk_clipboard_set_content(clipboard, nullptr);
            g_clear_object(&self->projectCut_);
        }
    }, new Paste{this, project_, directory});
}
