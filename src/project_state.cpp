#include "window.h"
#include "window_placement.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>


namespace {
constexpr const char *panelKeys[]{"layout/projectExplorer", "layout/debugger", "layout/output"};
constexpr int defaultThickness[]{218, 242, 175};


void saveGeometry(QSettings &settings, const QString &key, GtkWidget *widget) {
    int width, height;
    gtk_window_get_default_size(GTK_WINDOW(widget), &width, &height);
    if (width > 0 && height > 0) {
        settings.setValue(key + "/width", width);
        settings.setValue(key + "/height", height);
    }
    const bool maximized = gtk_window_is_maximized(GTK_WINDOW(widget));
    settings.setValue(key + "/maximized", maximized);
    if (gtk_widget_get_mapped(widget) && !maximized) {
        if (const auto origin = windowOrigin(widget)) {
            settings.setValue(key + "/x", origin->x());
            settings.setValue(key + "/y", origin->y());
        }
    }
}

bool inside(const QString &relative) {
    return !relative.isEmpty() && !QDir::isAbsolutePath(relative) &&
           relative != ".." && !relative.startsWith("../");
}
}

QVariant Window::projectValue(const QString &key, const QVariant &fallback) const {
    if (projectState_ && projectState_->contains(key)) return projectState_->value(key);
    if (key.startsWith("project/") && !project_.isEmpty()) {
        const auto digest = QCryptographicHash::hash(project_.toUtf8(), QCryptographicHash::Sha256).toHex();
        return settings_.value("projects/" + QString::fromLatin1(digest) + "/" + key.mid(8), fallback);
    }
    if (key.startsWith("appearance/") || key == "editor/highlighting" ||
        key == "window/width" || key == "window/height")
        return settings_.value(key, fallback);
    return fallback;
}

void Window::setProjectValue(const QString &key, const QVariant &value) {
    if (projectState_) projectState_->setValue(key, value);
}

QString Window::relativeProjectPath(const QString &path) const {
    if (path.isEmpty()) return {};
    const auto relative = QDir(project_).relativeFilePath(path);
    return inside(relative) ? relative : QString{};
}

void Window::rememberDockSize(Panel &panel) {
    if (!panel.visible || panel.floating || panel.restoreThickness || !gtk_widget_get_mapped(panel.root)) return;
    const bool vertical = gtk_orientable_get_orientation(GTK_ORIENTABLE(panel.dock)) == GTK_ORIENTATION_VERTICAL;
    const int current = vertical ? gtk_widget_get_height(panel.root) : gtk_widget_get_width(panel.root);
    if (current > 0) panel.thickness = current;
}

void Window::saveFloatingGeometry(PanelId id) {
    auto &panel = panels_[static_cast<size_t>(id)];
    if (projectState_ && panel.floating && gtk_widget_get_mapped(panel.floating))
        saveGeometry(*projectState_, QString(panelKeys[static_cast<size_t>(id)]) + "/window", panel.floating);
}

void Window::restoreFloatingGeometry(PanelId id) {
    auto &panel = panels_[static_cast<size_t>(id)];
    const bool output = id == PanelId::Output;
    const QString key = QString(panelKeys[static_cast<size_t>(id)]) + "/window";
    gtk_window_set_default_size(GTK_WINDOW(panel.floating),
        qBound(160, projectValue(key + "/width", output ? 790 : 350).toInt(), 8192),
        qBound(100, projectValue(key + "/height", output ? 275 : 490).toInt(), 8192));
    const auto x = projectValue(key + "/x");
    const auto y = projectValue(key + "/y");
    if (x.isValid() && y.isValid()) requestWindowOrigin(panel.floating, {x.toInt(), y.toInt()});
    if (projectValue(key + "/maximized", false).toBool()) gtk_window_maximize(GTK_WINDOW(panel.floating));
}

void Window::scheduleDockLayout() {
    if (dockLayoutTick_) gtk_widget_remove_tick_callback(window_, dockLayoutTick_);
    dockLayoutTick_ = gtk_widget_add_tick_callback(window_, +[](GtkWidget *, GdkFrameClock *, gpointer data) -> gboolean {
        auto &self = *static_cast<Window *>(data);
        // Wait for the first allocation after changing the window size or reattaching a panel.
        if (!self.layoutAllocated_) {
            self.layoutAllocated_ = true;
            return G_SOURCE_CONTINUE;
        }
        for (auto &panel : self.panels_) {
            if (!panel.restoreThickness || !panel.visible || panel.floating) continue;
            const bool vertical = gtk_orientable_get_orientation(GTK_ORIENTABLE(panel.dock)) == GTK_ORIENTATION_VERTICAL;
            const int current = vertical ? gtk_widget_get_height(panel.root) : gtk_widget_get_width(panel.root);
            if (current > 0 && panel.thickness > 0) {
                auto *paned = GTK_PANED(panel.dock);
                const int position = panel.start ? panel.thickness :
                    gtk_paned_get_position(paned) + current - panel.thickness;
                gtk_paned_set_position(paned, qMax(0, position));
            }
            panel.restoreThickness = false;
        }
        if (gtk_widget_get_mapped(self.paletteSplit_)) {
            auto *split = GTK_PANED(self.paletteSplit_);
            if (self.treeCollapsed_) gtk_paned_set_position(split, 0);
            else if (self.paletteCollapsed_) gtk_paned_set_position(split, gtk_widget_get_height(self.paletteSplit_));
            else if (self.paletteSplitPending_ != -2) {
                const int position = self.paletteSplitPending_ >= 0 ? self.paletteSplitPending_ :
                                     gtk_widget_get_height(self.paletteSplit_) / 2;
                gtk_paned_set_position(split, position);
                self.paletteSplitPending_ = -2;
            }
        }
        if (self.restoreTreeScroll_ >= 0 && gtk_widget_get_mapped(self.projectScroll_)) {
            auto *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(self.projectScroll_));
            gtk_adjustment_set_value(adjustment, self.restoreTreeScroll_);
            self.restoreTreeScroll_ = -1;
        }
        self.dockLayoutTick_ = 0;
        return G_SOURCE_REMOVE;
    }, this, nullptr);
    layoutAllocated_ = false;
}

void Window::saveProjectState() {
    if (!projectState_) return;
    saveGeometry(*projectState_, "window", window_);
    for (size_t i = 0; i < panels_.size(); ++i) {
        auto &panel = panels_[i];
        rememberDockSize(panel);
        saveFloatingGeometry(static_cast<PanelId>(i));
        const QString key = panelKeys[i];
        projectState_->setValue(key + "/visible", panel.visible);
        projectState_->setValue(key + "/floating", panel.floating != nullptr);
        projectState_->setValue(key + "/thickness", panel.thickness > 0 ? panel.thickness : defaultThickness[i]);
    }
    QStringList expanded(expandedFolders_.cbegin(), expandedFolders_.cend());
    expanded.removeAll(QString{});
    expanded.sort();
    projectState_->setValue("tree/expanded", expanded);
    if (restoreTreeScroll_ >= 0) projectState_->setValue("tree/scroll", restoreTreeScroll_);
    else if (gtk_widget_get_mapped(projectScroll_)) {
        auto *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(projectScroll_));
        projectState_->setValue("tree/scroll", gtk_adjustment_get_value(adjustment));
    }
    projectState_->setValue("layout/outputTab", gtk_notebook_get_current_page(GTK_NOTEBOOK(outputTabs_)));
    if (paletteSplitPending_ != -2) projectState_->setValue("layout/paletteSplit", paletteSplitPending_);
    else if (!treeCollapsed_ && !paletteCollapsed_ && gtk_widget_get_height(paletteSplit_) > 0)
        projectState_->setValue("layout/paletteSplit", gtk_paned_get_position(GTK_PANED(paletteSplit_)));
    QStringList tabs;
    QVariantMap carets;
    for (int i = 0; i < gtk_notebook_get_n_pages(GTK_NOTEBOOK(notebook_)); ++i) {
        auto *page = gtk_notebook_get_nth_page(GTK_NOTEBOOK(notebook_), i);
        const auto *editor = static_cast<const Editor *>(g_object_get_data(G_OBJECT(page), "editor"));
        const auto *form = static_cast<const FormDesigner *>(g_object_get_data(G_OBJECT(page), "form-designer"));
        const auto path = editor ? relativeProjectPath(editor->path) : form ? relativeProjectPath(form->path()) : QString{};
        if (path.isEmpty()) continue;
        tabs.append(path);
        if (editor) carets.insert(path, QVariantList{editor->line(), editor->column()});
    }
    projectState_->setValue("session/tabs", tabs);
    projectState_->setValue("session/carets", carets);
    const auto *form = currentForm();
    projectState_->setValue("session/activeFile", current() ? relativeProjectPath(current()->path) :
                            form ? relativeProjectPath(form->path()) : QString{});
    auto breakpoints = retainedBreakpoints_;
    for (const auto &editor : editors_) breakpoints.insert(editor->path, editor->breakpoints());
    QVariantMap savedBreakpoints;
    for (auto it = breakpoints.cbegin(); it != breakpoints.cend(); ++it) {
        const auto relative = relativeProjectPath(it.key());
        if (relative.isEmpty() || it.value().isEmpty()) continue;
        QVariantList lines;
        for (const auto line : it.value()) lines.append(line);
        savedBreakpoints.insert(relative, lines);
    }
    projectState_->setValue("session/breakpoints", savedBreakpoints);
    projectState_->setValue("editor/search", searchText_);
    projectState_->setValue("editor/highlighting", lineHighlighting_);
    // Materialize previous global defaults into the portable project file.
    projectState_->setValue("appearance/theme", projectValue("appearance/theme", "System"));
    projectState_->setValue("appearance/iconPack", projectValue("appearance/iconPack", "Theme Default"));
    projectState_->setValue("appearance/editorFontSize", projectValue("appearance/editorFontSize", 11));
    projectState_->setValue("appearance/lineNumbers", projectValue("appearance/lineNumbers", true));
    projectState_->setValue("appearance/minimap", projectValue("appearance/minimap", true));
    projectState_->setValue("project/formatStyle", projectValue("project/formatStyle", "file"));
    projectState_->setValue("project/formatFallback", projectValue("project/formatFallback", "LLVM"));
    projectState_->setValue("project/buildCommand", options_.command);
    projectState_->setValue("project/executable", options_.executable);
    projectState_->setValue("project/arguments", options_.arguments);
    projectState_->setValue("project/compiler", options_.compiler);
    projectState_->setValue("project/standard", options_.standard);
    projectState_->setValue("project/watches", watches_);
    projectState_->sync();
    if (projectState_->status() != QSettings::NoError)
        g_warning("Could not save project settings: %s", qPrintable(projectState_->fileName()));
}

void Window::restoreProjectState() {
    const auto width = qBound(480, projectValue("window/width", 1220).toInt(), 8192);
    const auto height = qBound(340, projectValue("window/height", 800).toInt(), 8192);
    const bool maximized = projectValue("window/maximized", false).toBool();
    if (maximized) gtk_window_maximize(GTK_WINDOW(window_));
    else gtk_window_unmaximize(GTK_WINDOW(window_));
    gtk_window_set_default_size(GTK_WINDOW(window_), width, height);
    if (!maximized) requestWindowSize(window_, width, height);
    const auto x = projectValue("window/x");
    const auto y = projectValue("window/y");
    cancelWindowOrigin(window_);
    if (x.isValid() && y.isValid() && !maximized)
        requestWindowOrigin(window_, {x.toInt(), y.toInt()});

    const auto expanded = projectValue("tree/expanded").toStringList();
    expandedFolders_ = QSet<QString>(expanded.cbegin(), expanded.cend());
    refreshProject();
    restoreTreeScroll_ = projectValue("tree/scroll", 0).toDouble();
    for (size_t i = 0; i < panels_.size(); ++i) {
        auto &panel = panels_[i];
        const auto id = static_cast<PanelId>(i);
        const QString key = panelKeys[i];
        const bool floating = projectValue(key + "/floating", false).toBool();
        // Tear down old transient windows so a different project's geometry can be restored before mapping.
        if (panel.floating) floatPanel(id);
        panel.thickness = qBound(40, projectValue(key + "/thickness", defaultThickness[i]).toInt(), 8192);
        panel.restoreThickness = true;
        if (floating) floatPanel(id);
        showPanel(id, projectValue(key + "/visible", true).toBool());
    }
    paletteSplitPending_ = projectValue("layout/paletteSplit", -1).toInt();
    treeCollapsed_ = projectValue("layout/treeCollapsed", false).toBool();
    paletteCollapsed_ = projectValue("layout/componentsCollapsed", false).toBool();
    updateSidebarSections();
    scheduleDockLayout();
    gtk_notebook_set_current_page(GTK_NOTEBOOK(outputTabs_),
        qBound(0, projectValue("layout/outputTab", 0).toInt(), gtk_notebook_get_n_pages(GTK_NOTEBOOK(outputTabs_)) - 1));

    const auto resolve = [this](const QString &relative) {
        if (!inside(QDir::cleanPath(relative))) return QString{};
        const QFileInfo file(QDir(project_).absoluteFilePath(relative));
        const auto canonical = file.canonicalFilePath();
        return file.isFile() && file.isReadable() && !relativeProjectPath(canonical).isEmpty() ? canonical : QString{};
    };
    const auto breakpoints = projectValue("session/breakpoints").toMap();
    for (auto it = breakpoints.cbegin(); it != breakpoints.cend(); ++it) {
        const auto path = resolve(it.key());
        if (path.isEmpty()) continue;
        for (const auto &line : it.value().toList())
            if (line.toInt() > 0) retainedBreakpoints_[path].append(line.toInt());
    }
    const auto carets = projectValue("session/carets").toMap();
    for (const auto &relative : projectValue("session/tabs").toStringList()) {
        const auto path = resolve(relative);
        if (path.isEmpty()) continue;
        if (QFileInfo(path).suffix().compare("cwform", Qt::CaseInsensitive) == 0) { openForm(path); continue; }
        auto *editor = openFile(path);
        const auto position = carets.value(relative).toList();
        if (editor && position.size() == 2) editor->goTo(qMax(1, position[0].toInt()), qMax(1, position[1].toInt()));
    }
    const auto active = resolve(projectValue("session/activeFile").toString());
    if (!active.isEmpty()) openPath(active);
}
