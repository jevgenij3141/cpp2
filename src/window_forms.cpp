#include "window.h"
#include "widgets.h"

#include <QDir>
#include <QDirIterator>
#include <QRegularExpression>
#include <QSet>
#include <QFile>
#include <QFileInfo>
#include <algorithm>

using namespace widgets;

namespace {
bool isForm(const QString &path) { return QFileInfo(path).suffix().compare("cwform", Qt::CaseInsensitive) == 0; }

bool createEvents(const QString &path, const QByteArray &text) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return false;
    if (file.write(text) == text.size() && file.flush()) return true;
    file.close();
    file.remove();
    return false;
}
}

GtkWidget *Window::makePalette() {
    auto *panel = box(GTK_ORIENTATION_VERTICAL, 4);
    auto *header = box(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_add_css_class(header, "classic-panel-header");
    gtk_widget_add_css_class(header, "sidebar-section-header");
    auto *caption = label("Components", "heading");
    gtk_label_set_ellipsize(GTK_LABEL(caption), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(caption, TRUE);
    append(header, caption);
    append(header, tool("new-form", "New Form", "Create a visual GTK form", "new", false));
    paletteCollapse_ = iconButton("up");
    click(paletteCollapse_, [this] { setSidebarSectionCollapsed(true, !paletteCollapsed_); });
    append(header, paletteCollapse_);
    append(panel, header);
    auto *items = box(GTK_ORIENTATION_VERTICAL, 2);
    paletteItems_ = items;
    const char *category = nullptr;
    for (const auto &component : forms::catalog()) {
        if (!category || g_strcmp0(category, component.category) != 0) {
            category = component.category;
            auto *heading = label(category, "dim-label");
            gtk_widget_set_margin_start(heading, 8);
            gtk_widget_set_margin_top(heading, 5);
            append(items, heading);
        }
        const QString type = QString::fromLatin1(component.type);
        auto *item = button(component.label, [this, type] {
            if (auto *form = currentForm()) form->add(type);
        });
        auto *name = GTK_LABEL(gtk_button_get_child(GTK_BUTTON(item)));
        gtk_label_set_xalign(name, 0);
        gtk_widget_add_css_class(item, "flat");
        gtk_widget_set_tooltip_text(item, "Drag onto the form, or click to insert");
        auto *source = gtk_drag_source_new();
        gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(source), GTK_PHASE_CAPTURE);
        gtk_drag_source_set_actions(source, GDK_ACTION_COPY);
        auto *content = gdk_content_provider_new_typed(G_TYPE_STRING, (QByteArray("workbench-form:") + component.type).constData());
        gtk_drag_source_set_content(source, content);
        g_object_unref(content);
        g_signal_connect(source, "drag-begin", reinterpret_cast<GCallback>(+[](GtkDragSource *source, GdkDrag *, gpointer) {
            auto *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(source));
            auto *paintable = gtk_widget_paintable_new(widget);
            gtk_drag_source_set_icon(source, paintable, 10, 10);
            g_object_unref(paintable);
        }), nullptr);
        gtk_widget_add_controller(item, GTK_EVENT_CONTROLLER(source));
        append(items, item);
    }
    gtk_widget_set_sensitive(items, FALSE);
    auto *view = scroll(items);
    gtk_widget_set_size_request(view, -1, 76);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(view), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    paletteContents_ = view;
    append(panel, view);
    return panel;
}

void Window::openPath(const QString &path) {
    if (isForm(path)) openForm(path);
    else openFile(path);
}

FormDesigner *Window::currentForm() const {
    const int page = gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook_));
    if (page < 0) return nullptr;
    auto *widget = gtk_notebook_get_nth_page(GTK_NOTEBOOK(notebook_), page);
    return widget ? static_cast<FormDesigner *>(g_object_get_data(G_OBJECT(widget), "form-designer")) : nullptr;
}

void Window::newForm() {
    choose(GTK_FILE_CHOOSER_ACTION_SAVE, "New GTK Form", "Window.cwform", [this](const QString &requested) {
        const auto filename = isForm(requested) ? requested : requested + ".cwform";
        if (QFileInfo::exists(filename)) {
            openForm(filename);
            return;
        }
        QString error;
        if (!forms::create(filename, forms::blank(QFileInfo(filename).completeBaseName()), error)) {
            notice(error);
            return;
        }
        refreshProject();
        openForm(filename);
    });
}

bool Window::openForm(const QString &filename) {
    const auto path = QFileInfo(filename).canonicalFilePath();
    for (const auto &form : forms_) {
        if (form->path() != path) continue;
        gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook_), gtk_notebook_page_num(GTK_NOTEBOOK(notebook_), form->widget()));
        if (!restoringLayout_) rememberRecent(recentFiles_, "recent/files", path);
        form->focusCanvas();
        return true;
    }
    QString error;
    auto model = forms::load(path, error);
    if (!model) {
        notice(error);
        return false;
    }
    auto designer = std::make_unique<FormDesigner>(path, std::move(*model),
        [this](const QString &message) { notice(message); });
    auto *form = designer.get();
    form->onChange = [this, form] {
        if (closing_) return;
        updateFormTab(*form);
        updateActions();
    };
    form->onSelectionChange = [this] { updateActions(); };
    form->onSave = [this, form] { saveForm(*form); };
    form->onEvent = [this, form](const forms::Control &control) { return editFormEvent(*form, control); };
    form->onExport = [this, form] { exportForm(*form); };
    form->onRun = [this, form] { runForm(form->path()); };
    g_object_set_data(G_OBJECT(form->widget()), "form-designer", form);
    auto *tab = box(GTK_ORIENTATION_HORIZONTAL, 6);
    auto *name = label(QFileInfo(path).fileName());
    gtk_widget_set_tooltip_text(name, path.toUtf8().constData());
    g_object_set_data(G_OBJECT(form->widget()), "tab-label", name);
    append(tab, icon("float", 18));
    append(tab, name);
    auto *close = iconButton("close");
    gtk_widget_add_css_class(close, "flat");
    gtk_widget_set_tooltip_text(close, "Close form");
    click(close, [this, form] { closeForm(form); });
    append(tab, close);
    forms_.push_back(std::move(designer));
    const int page = gtk_notebook_append_page(GTK_NOTEBOOK(notebook_), form->widget(), tab);
    gtk_notebook_set_tab_reorderable(GTK_NOTEBOOK(notebook_), form->widget(), TRUE);
    gtk_stack_set_visible_child_name(GTK_STACK(editorArea_), "editors");
    gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook_), page);
    updateActions();
    updateStatus();
    if (!restoringLayout_) rememberRecent(recentFiles_, "recent/files", path);
    form->focusCanvas();
    return true;
}

bool Window::saveForm(FormDesigner &form) {
    QString error;
    if (form.save(error)) return true;
    notice(error);
    return false;
}

void Window::closeForm(FormDesigner *form) {
    if (!form->modified()) { removeForm(form); return; }
    confirm("Save changes to " + QFileInfo(form->path()).fileName() + '?',
            [this, form] { if (saveForm(*form)) removeForm(form); },
            [this, form] { removeForm(form); });
}

void Window::removeForm(FormDesigner *form) {
    gtk_notebook_remove_page(GTK_NOTEBOOK(notebook_), gtk_notebook_page_num(GTK_NOTEBOOK(notebook_), form->widget()));
    std::erase_if(forms_, [form](const auto &entry) { return entry.get() == form; });
    if (gtk_notebook_get_n_pages(GTK_NOTEBOOK(notebook_)) == 0)
        gtk_stack_set_visible_child_name(GTK_STACK(editorArea_), "welcome");
    updateActions();
    updateStatus();
}

bool Window::hasUnsavedDocuments() const {
    const auto modified = [](const auto &entry) { return entry->modified(); };
    return std::any_of(editors_.cbegin(), editors_.cend(), modified) ||
           std::any_of(forms_.cbegin(), forms_.cend(), modified);
}

void Window::updateFormTab(FormDesigner &form) {
    auto *name = GTK_WIDGET(g_object_get_data(G_OBJECT(form.widget()), "tab-label"));
    setText(name, QFileInfo(form.path()).fileName() + (form.modified() ? " *" : ""));
}

bool Window::editFormEvent(FormDesigner &form, const forms::Control &control) {
    const auto path = forms::eventsPath(form.path(), form.document());
    const auto marker = "// workbench-event: " + control.handler + '\n';
    const auto stub = forms::eventStub(form.document(), control);
    if (!QFileInfo::exists(path)) {
        if (!createEvents(path, forms::initialEvents(form.path(), form.document()) + stub.toUtf8())) {
            notice("Could not create " + path);
            return false;
        }
        refreshProject();
    }
    auto *editor = openFile(path);
    if (!editor) return false;
    auto text = editor->text();
    auto position = text.indexOf(marker);
    if (position < 0) {
        const bool wasModified = editor->modified();
        GtkTextIter end;
        gtk_text_buffer_get_end_iter(editor->buffer(), &end);
        auto *buffer = editor->buffer();
        gtk_text_buffer_begin_user_action(buffer);
        gtk_text_buffer_insert(buffer, &end, stub.toUtf8().constData(), -1);
        gtk_text_buffer_end_user_action(buffer);
        position = editor->text().indexOf(marker);
        if (!wasModified && !save(*editor)) return false;
    }
    editor->goTo(editor->text().left(position).count('\n') + 4, 5);
    return true;
}

QStringList Window::projectForms() const {
    QStringList paths;
    QDirIterator entries(project_, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
    while (entries.hasNext()) {
        const auto path = entries.next();
        if (isForm(path)) paths.append(relativeProjectPath(path));
    }
    paths.sort(Qt::CaseInsensitive);
    return paths;
}

void Window::insertOpenWindow() {
    auto *editor = current();
    if (!editor || !isCpp(editor->path)) return;
    const auto choices = projectForms();
    if (choices.isEmpty()) { notice("Create a GTK form in this project first."); return; }
    const auto sourcePath = editor->path;
    const auto project = project_;
    auto *names = gtk_string_list_new(nullptr);
    for (const auto &path : choices) gtk_string_list_append(names, path.toUtf8().constData());
    auto *choice = gtk_drop_down_new(G_LIST_MODEL(names), nullptr);
    modal(GTK_WINDOW(window_), "Insert Open Window", choice, {{"_Cancel", GTK_RESPONSE_CANCEL},
        {"_Insert", GTK_RESPONSE_ACCEPT}}, [this, sourcePath, project, choices, choice](int response) {
        const auto selected = gtk_drop_down_get_selected(GTK_DROP_DOWN(choice));
        if (response != GTK_RESPONSE_ACCEPT || selected >= choices.size() || project_ != project) return;
        auto *editor = current();
        if (!editor || editor->path != sourcePath) return;
        const auto target = QDir(project).filePath(choices.at(selected));
        QString error;
        const auto model = forms::load(target, error);
        if (!model) { notice(error); return; }
        const auto header = QDir(QFileInfo(sourcePath).absolutePath()).relativeFilePath(forms::headerPath(target, *model));
        if (header.contains(QRegularExpression(R"pattern(["\\
])pattern"))) {
            notice("The form path cannot be used in a C++ include.");
            return;
        }
        // Regenerate older headers so they expose the window-opening helper.
        if (!forms::refreshHeader(target, *model, error)) { notice(error); return; }
        auto *buffer = editor->buffer();
        const auto include = "#include \"" + header + "\"";
        const bool needsInclude = !editor->text().split('\n').contains(include);
        auto call = (forms::codeNamespace(*model) + "::openWindow();").toUtf8();
        gtk_text_buffer_begin_user_action(buffer);
        if (needsInclude) {
            GtkTextIter start;
            gtk_text_buffer_get_start_iter(buffer, &start);
            const auto line = (include + '\n').toUtf8();
            auto *caret = gtk_text_buffer_get_insert(buffer);
            GtkTextIter insertion;
            gtk_text_buffer_get_iter_at_mark(buffer, &insertion, caret);
            const bool atStart = gtk_text_iter_is_start(&insertion);
            gtk_text_buffer_insert(buffer, &start, line.constData(), line.size());
            if (atStart) gtk_text_buffer_place_cursor(buffer, &start);
        }
        GtkTextIter insertion;
        gtk_text_buffer_get_iter_at_mark(buffer, &insertion, gtk_text_buffer_get_insert(buffer));
        const auto next = gtk_text_iter_get_char(&insertion);
        if (next != 0 && !g_unichar_isspace(next)) call += ' ';
        gtk_text_buffer_insert_at_cursor(buffer, call.constData(), call.size());
        gtk_text_buffer_end_user_action(buffer);
        gtk_widget_grab_focus(editor->view());
    }, 420);
}

std::optional<forms::Source> Window::readFormSource(const QString &path) {
    QString error;
    auto model = forms::load(path, error);
    if (!model) { notice(error); return std::nullopt; }
    const auto eventFile = forms::eventsPath(path, *model);
    for (const auto &editor : editors_) {
        if (editor->path == eventFile) return forms::Source{path, std::move(*model), editor->text().toUtf8()};
    }
    QFile file(eventFile);
    if (!file.exists()) return forms::Source{path, std::move(*model), {}};
    if (file.open(QIODevice::ReadOnly)) return forms::Source{path, std::move(*model), file.readAll()};
    notice("Could not read " + eventFile);
    return std::nullopt;
}

std::optional<QList<forms::Source>> Window::formDependencies(const forms::Source &entry) {
    QMap<QString, QString> pathsByHeader;
    const QDir root(project_);
    for (const auto &relative : projectForms()) {
        const auto path = root.filePath(relative);
        QString error;
        if (auto form = forms::load(path, error)) pathsByHeader.insert(forms::headerPath(path, *form), path);
    }
    QList<forms::Source> dependencies;
    QSet<QString> seen{entry.path};
    static const QRegularExpression include(R"pattern(^[ \t]*#[ \t]*include[ \t]*"([^"\r\n]+)")pattern",
                                            QRegularExpression::MultilineOption);
    for (qsizetype i = -1; i < dependencies.size(); ++i) {
        const auto source = i < 0 ? entry : dependencies.at(i);
        const QDir directory(QFileInfo(source.path).absolutePath());
        auto includes = include.globalMatch(QString::fromUtf8(source.events));
        while (includes.hasNext()) {
            const auto header = QDir::cleanPath(directory.absoluteFilePath(includes.next().captured(1)));
            const auto path = pathsByHeader.value(header);
            if (path.isEmpty() || seen.contains(path)) continue;
            auto dependency = readFormSource(path);
            if (!dependency) return std::nullopt;
            seen.insert(path);
            dependencies.append(std::move(*dependency));
        }
    }
    for (auto &dependency : dependencies) dependency.path = relativeProjectPath(dependency.path);
    return dependencies;
}

void Window::exportForm(FormDesigner &form) {
    if (!saveForm(form)) return;
    auto entry = readFormSource(form.path());
    if (!entry) return;
    auto dependencies = formDependencies(*entry);
    if (!dependencies) return;
    const auto relative = relativeProjectPath(entry->path);
    entry->path = relative.isEmpty() ? QFileInfo(entry->path).fileName() : relative;
    choose(GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, "Export Form to an Empty Folder", {},
        [this, entry = std::move(*entry), dependencies = std::move(*dependencies)](const QString &directory) {
        QString error;
        if (!forms::exportProject(directory, entry, dependencies, error)) {
            notice(error);
            return;
        }
        notice("GTK project exported to " + directory + ". Open that folder as a project to build and run it.");
        refreshProject();
    });
}

void Window::runForm(const QString &path) {
    if (builder_.busy() || program_.running() || debugger_.state() != Debugger::State::Idle) {
        notice("Stop the current build or program before running a form.");
        return;
    }
    const auto formPath = path;
    if (!saveAll()) return;
    auto entry = readFormSource(formPath);
    if (!entry) return;
    auto dependencies = formDependencies(*entry);
    if (!dependencies) return;
    const auto relative = relativeProjectPath(entry->path);
    entry->path = relative.isEmpty() ? QFileInfo(entry->path).fileName() : relative;
    auto directory = std::make_unique<QTemporaryDir>();
    if (!directory->isValid()) { notice("Could not prepare a temporary form build."); return; }
    QString error;
    if (!forms::exportProject(directory->path(), *entry, *dependencies, error)) {
        notice(error);
        return;
    }
    formRunDirectory_ = std::move(directory);
    const auto source = formRunDirectory_->path();
    buildDirectory_ = QDir(source).filePath("build");
    BuildPlan plan;
    plan.directory = source;
    auto configure = cmakeConfigureArguments(source, buildDirectory_);
#ifdef Q_OS_WIN
    configure.append("-DCMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG=" + buildDirectory_);
#endif
    plan.commands = {{"cmake", configure},
                     {"cmake", {"--build", buildDirectory_, "--config", "Debug", "--parallel"}}};
    plan.executable = QDir(buildDirectory_).filePath("workbench-form");
#ifdef Q_OS_WIN
    plan.executable += ".exe";
#endif
    pendingLaunch_ = Launch::Form;
    showPanel(PanelId::Output, true);
    gtk_notebook_set_current_page(GTK_NOTEBOOK(outputTabs_), 0);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(log_)), "", 0);
    appendLog("Building GTK form: " + formPath + '\n');
    builder_.start(plan);
    updateActions();
    updateStatus();
}
