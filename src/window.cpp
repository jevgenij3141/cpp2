#include "window.h"
#include "language.h"
#include "widgets.h"
#include "icons.h"

#include <QDir>
#include <QFileInfo>
#include <algorithm>
#include <array>

using namespace widgets;

namespace {
GtkWidget *list() {
    auto *widget = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(widget), GTK_SELECTION_SINGLE);
    return widget;
}

void setApplicationIcon(GtkWidget *widget, GtkApplication *application) {
    auto *surface = gtk_native_get_surface(GTK_NATIVE(widget));
    auto *texture = static_cast<GdkTexture *>(g_object_get_data(G_OBJECT(application), "workbench-icon"));
    if (!texture || !surface || !GDK_IS_TOPLEVEL(surface)) return;
    GList *icons = g_list_prepend(nullptr, texture);
    gdk_toplevel_set_icon_list(GDK_TOPLEVEL(surface), icons);
    g_list_free(icons);
}

void setMenuIcon(GMenuItem *item, const char *name, const QString &pack, const QString &role) {
    auto *icon = pack == "Workshop 98" ? icons::menuIcon(role, pack) : g_themed_icon_new_with_default_fallbacks(name);
    g_menu_item_set_icon(item, icon);
    g_object_unref(icon);
}

void gMenuItem(GMenu *menu, const char *label, const char *action, const QString &pack) {
    static const QHash<QByteArray, const char *> icons{
        {"new-file", "document-new-symbolic"}, {"new-project", "folder-new-symbolic"},
        {"new-form", "window-new-symbolic"}, {"open-file", "document-open-symbolic"},
        {"open-project", "folder-open-symbolic"}, {"save", "document-save-symbolic"},
        {"save-as", "document-save-as-symbolic"}, {"save-all", "document-save-symbolic"},
        {"close-file", "window-close-symbolic"}, {"quit", "application-exit-symbolic"},
        {"undo", "edit-undo-symbolic"}, {"redo", "edit-redo-symbolic"},
        {"cut", "edit-cut-symbolic"}, {"copy", "edit-copy-symbolic"}, {"paste", "edit-paste-symbolic"},
        {"select-all", "edit-select-all-symbolic"}, {"find", "edit-find-symbolic"},
        {"find-next", "go-down-symbolic"}, {"find-previous", "go-up-symbolic"},
        {"goto", "go-jump-symbolic"}, {"code-completion", "format-text-code-symbolic"},
        {"format-code", "document-edit-symbolic"}, {"breakpoint", "media-record-symbolic"},
        {"project-panel", "folder-symbolic"}, {"debug-panel", "system-search-symbolic"},
        {"output-panel", "utilities-terminal-symbolic"}, {"refresh", "view-refresh-symbolic"},
        {"build", "applications-engineering-symbolic"}, {"run", "media-playback-start-symbolic"},
        {"cancel-build", "process-stop-symbolic"}, {"stop-program", "media-playback-stop-symbolic"},
        {"debug", "system-search-symbolic"}, {"listen-xdebug", "network-server-symbolic"},
        {"continue", "media-playback-start-symbolic"}, {"pause", "media-playback-pause-symbolic"},
        {"step-over", "go-next-symbolic"}, {"step-into", "go-down-symbolic"}, {"step-out", "go-up-symbolic"},
        {"stop", "media-playback-stop-symbolic"}, {"watch", "list-add-symbolic"},
        {"project-settings", "preferences-system-symbolic"}, {"format-settings", "document-properties-symbolic"},
        {"appearance", "preferences-desktop-appearance-symbolic"}, {"highlight", "format-text-bold-symbolic"},
        {"restart-terminal", "utilities-terminal-symbolic"}, {"about", "help-about-symbolic"},
    };
    auto *item = g_menu_item_new(label, (QByteArray("win.") + action).constData());
    static const QHash<QByteArray, QString> roles{
        {"new-file", "new"}, {"new-project", "folder"}, {"new-form", "new"},
        {"open-file", "open"}, {"open-project", "folder-open"}, {"save", "save"},
        {"save-as", "save"}, {"save-all", "save"}, {"close-file", "close"}, {"quit", "close"},
        {"undo", "refresh"}, {"redo", "refresh"}, {"cut", "cut"}, {"copy", "copy"}, {"paste", "paste"},
        {"find", "find"}, {"find-next", "down"}, {"find-previous", "up"}, {"goto", "next"},
        {"format-code", "format"}, {"breakpoint", "stop"}, {"project-panel", "folder"},
        {"debug-panel", "debug"}, {"output-panel", "terminal"}, {"refresh", "refresh"}, {"build", "build"},
        {"run", "run"}, {"cancel-build", "cancel"}, {"stop-program", "stop"}, {"debug", "debug"},
        {"listen-xdebug", "debug"}, {"continue", "run"}, {"pause", "pause"}, {"step-over", "next"},
        {"step-into", "down"}, {"step-out", "up"}, {"stop", "stop"}, {"watch", "add"},
        {"project-settings", "build"}, {"format-settings", "format"}, {"appearance", "build"},
        {"restart-terminal", "terminal"}
    };
    setMenuIcon(item, icons.value(action, "emblem-system-symbolic"), pack, roles.value(action, "document"));
    g_menu_append_item(menu, item);
    g_object_unref(item);
}

void gMenuSubmenu(GMenu *menu, const char *label, GMenu *submenu, const char *icon, const QString &pack) {
    auto *item = g_menu_item_new_submenu(label, G_MENU_MODEL(submenu));
    setMenuIcon(item, icon, pack, "folder-open");
    g_menu_append_item(menu, item);
    g_object_unref(item);
}

void showMenuIcons(GtkWidget *widget) {
    const bool menuItem = g_str_equal(G_OBJECT_TYPE_NAME(widget), "GtkModelButton");
    for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        // GTK 4's menu rows hide their GIcon image when they also have a label.
        if (menuItem && GTK_IS_IMAGE(child) && gtk_image_get_gicon(GTK_IMAGE(child)))
            gtk_widget_set_visible(child, TRUE);
        showMenuIcons(child);
    }
}

void setPanelChild(GtkWidget *paned, bool start, GtkWidget *child) {
    if (start) gtk_paned_set_start_child(GTK_PANED(paned), child);
    else gtk_paned_set_end_child(GTK_PANED(paned), child);
}

GtkWidget *section(const char *text) { return label(text, "heading"); }
}

Window::Window(GtkApplication *application, Builder &builder, Debugger &debugger)
    : application_(application), builder_(builder), debugger_(debugger),
      window_(gtk_application_window_new(application)) {
    g_object_ref_sink(window_);
    gtk_window_set_title(GTK_WINDOW(window_), "Visual CPP2");
    gtk_window_set_default_size(GTK_WINDOW(window_), settings_.value("window/width", 1220).toInt(),
                               settings_.value("window/height", 800).toInt());
    makeActions();
    makeLayout();
    applyAppearance();
    auto *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", reinterpret_cast<GCallback>(+[](GtkEventControllerKey *,
            guint key, guint, GdkModifierType modifiers, gpointer data) -> gboolean {
        auto &self = *static_cast<Window *>(data);
        // GtkPopoverMenuBar also binds F10. Give the debugger priority while paused.
        if (key != GDK_KEY_F10 || modifiers & (GDK_SHIFT_MASK | GDK_CONTROL_MASK | GDK_ALT_MASK) ||
            self.debugger_.state() != Debugger::State::Paused) return FALSE;
        self.debugger_.stepOver();
        return TRUE;
    }), this);
    gtk_widget_add_controller(window_, keys);

    program_.onExit = [this] { if (!closing_) { updateActions(); updateStatus(); } };
    g_signal_connect(window_, "close-request", reinterpret_cast<GCallback>(+[](GtkWindow *, gpointer data) -> gboolean {
        auto &self = *static_cast<Window *>(data);
        if (self.closing_) return FALSE;
        if (self.gitOperationRunning_) {
            self.notice("Wait for the Git operation to finish before closing Visual CPP2.");
            return TRUE;
        }
        auto finish = [&self] {
            self.closing_ = true;
            self.saveProjectState();
            for (auto &panel : self.panels_) if (panel.floating) gtk_widget_set_visible(panel.floating, FALSE);
            self.builder_.cancel();
            self.debugger_.stop();
            self.program_.stop();
            g_signal_handlers_disconnect_by_data(self.notebook_, &self);
            gtk_window_destroy(GTK_WINDOW(self.window_));
            g_application_quit(G_APPLICATION(self.application_));
        };
        if (self.hasUnsavedDocuments()) {
            self.confirm("Save modified files before closing Visual CPP2?",
                         [&self, finish] { if (self.saveAll()) finish(); }, finish);
        } else finish();
        return TRUE;
    }), this);
    connect(&builder_, &Builder::output, this, &Window::appendLog);
    connect(&builder_, &Builder::completed, this, &Window::buildCompleted);
    connect(&debugger_, &Debugger::stateChanged, this, [this] {
        if (closing_) return;
        if (debugger_.state() == Debugger::State::Paused) showPanel(PanelId::Debugger, true);
        if (debugger_.state() == Debugger::State::Idle && executionActive_) {
            executionActive_ = false;
            if (auto *editor = current()) gtk_widget_grab_focus(editor->view());
        }
        if (debugger_.state() != Debugger::State::Paused) {
            showVariables({});
            showStack({});
        }
        updateActions();
        updateStatus();
    });
    connect(&debugger_, &Debugger::output, this, &Window::appendLog);
    connect(&debugger_, &Debugger::locationChanged, this, &Window::selectLocation);
    connect(&debugger_, &Debugger::variablesChanged, this, &Window::showVariables);
    connect(&debugger_, &Debugger::stackChanged, this, &Window::showStack);
    activateProject(QDir::current().canonicalPath(), {});
    gitConflictPoll_ = g_timeout_add_seconds(4, +[](gpointer data) -> gboolean {
        static_cast<Window *>(data)->checkGitConflicts();
        return G_SOURCE_CONTINUE;
    }, this);
    updateActions();
    updateStatus();
}

Window::~Window() {
    if (!closing_) g_signal_handlers_disconnect_by_data(notebook_, this);
    closing_ = true;
    g_source_remove(gitConflictPoll_);
    gitWorker_.request_stop();
    gitDiffWorker_.request_stop();
    gitOperationWorker_.request_stop();
    if (gitWorker_.joinable()) gitWorker_.join();
    if (gitDiffWorker_.joinable()) gitDiffWorker_.join();
    if (gitOperationWorker_.joinable()) gitOperationWorker_.join();
    searchWorker_.request_stop();
    if (searchWorker_.joinable()) searchWorker_.join();
    g_clear_object(&recentFiles_);
    g_clear_object(&recentProjects_);
    if (dockLayoutTick_) gtk_widget_remove_tick_callback(window_, dockLayoutTick_);
    if (formatProcess_) QObject::disconnect(formatProcess_, nullptr, this, nullptr);
    closeProjectMenu();
    closeGitFileMenu();
    g_clear_object(&projectCut_);
    if (appearanceStyle_) {
        gtk_style_context_remove_provider_for_display(gtk_widget_get_display(window_), GTK_STYLE_PROVIDER(appearanceStyle_));
        g_object_unref(appearanceStyle_);
    }
    QObject::disconnect(&builder_, nullptr, this, nullptr);
    QObject::disconnect(&debugger_, nullptr, this, nullptr);
    for (auto &panel : panels_) {
        if (panel.floating) gtk_window_destroy(GTK_WINDOW(panel.floating));
        if (panel.root) g_object_unref(panel.root);
    }
    gtk_window_destroy(GTK_WINDOW(window_));
    g_object_unref(window_);
}

void Window::present() const {
    gtk_window_present(GTK_WINDOW(window_));
    setApplicationIcon(window_, application_);
    for (const auto &panel : panels_) {
        if (!panel.floating || !panel.visible) continue;
        gtk_window_present(GTK_WINDOW(panel.floating));
        setApplicationIcon(panel.floating, application_);
    }
}

void Window::openArgument(const QString &argument) {
    const QFileInfo info(argument);
    if (info.isDir()) setProject(info.absoluteFilePath());
    else if (info.isFile()) {
        QDir location(info.absolutePath());
        const auto relative = QDir(project_).relativeFilePath(info.absoluteFilePath());
        while (!location.exists("CMakeLists.txt") && location.cdUp()) {}
        if (location.exists("CMakeLists.txt")) setProject(location.absolutePath(), info.absoluteFilePath());
        else if (relative == ".." || relative.startsWith("../")) setProject(info.absolutePath(), info.absoluteFilePath());
        else openPath(info.absoluteFilePath());
    }
}

void Window::action(const QString &name, std::function<void()> callback,
                    std::initializer_list<const char *> keys) {
    const auto id = name.toUtf8();
    auto *item = g_simple_action_new(id.constData(), nullptr);
    g_signal_connect_data(item, "activate", reinterpret_cast<GCallback>(+[](GSimpleAction *, GVariant *, gpointer data) {
        auto function = *static_cast<std::function<void()> *>(data);
        function();
    }), new std::function<void()>(std::move(callback)),
    +[](gpointer data, GClosure *) { delete static_cast<std::function<void()> *>(data); }, G_CONNECT_DEFAULT);
    g_action_map_add_action(G_ACTION_MAP(window_), G_ACTION(item));
    g_object_unref(item);
    if (keys.size()) {
        auto list = std::vector<const char *>(keys);
        list.push_back(nullptr);
        gtk_application_set_accels_for_action(application_, (QByteArray("win.") + id).constData(), list.data());
    }
}

void Window::enable(const char *name, bool enabled) {
    auto *item = g_action_map_lookup_action(G_ACTION_MAP(window_), name);
    g_simple_action_set_enabled(G_SIMPLE_ACTION(item), enabled);
}

void Window::populateRecent(GMenu *menu, const char *key) {
    g_menu_remove_all(menu);
    const bool projects = menu == recentProjects_;
    for (const auto &path : settings_.value(key).toStringList()) {
        const QFileInfo info(path);
        if (projects ? !info.isDir() : !info.isFile()) continue;
        auto *item = g_menu_item_new(path.toUtf8().constData(), nullptr);
        setMenuIcon(item, projects ? "folder-symbolic" : "text-x-generic-symbolic", iconPack_,
                    projects ? "folder" : "document");
        g_menu_item_set_action_and_target(item, projects ? "win.recent-project" : "win.recent-file",
                                          "s", path.toUtf8().constData());
        g_menu_append_item(menu, item);
        g_object_unref(item);
    }
    if (g_menu_model_get_n_items(G_MENU_MODEL(menu)) == 0)
        g_menu_append(menu, projects ? "No recent projects" : "No recent files", nullptr);
}

void Window::rememberRecent(GMenu *menu, const char *key, const QString &path) {
    auto paths = settings_.value(key).toStringList();
    paths.removeAll(path);
    paths.prepend(path);
    while (paths.size() > 10) paths.removeLast();
    settings_.setValue(key, paths);
    populateRecent(menu, key);
}

void Window::makeActions() {
    for (const auto *name : {"recent-file", "recent-project"}) {
        auto *item = g_simple_action_new(name, G_VARIANT_TYPE_STRING);
        g_signal_connect(item, "activate", reinterpret_cast<GCallback>(+[](GSimpleAction *action, GVariant *value, gpointer data) {
            auto &self = *static_cast<Window *>(data);
            const auto path = QString::fromUtf8(g_variant_get_string(value, nullptr));
            if (qstrcmp(g_action_get_name(G_ACTION(action)), "recent-project") == 0) {
                if (QFileInfo(path).isDir()) self.setProject(path);
                else self.notice("Could not open project folder " + path);
            } else if (!QFileInfo(path).isFile()) {
                self.notice("Could not open " + path);
            } else if (self.relativeProjectPath(path).isEmpty()) {
                self.openArgument(path);
            } else {
                self.openPath(path);
            }
        }), this);
        g_action_map_add_action(G_ACTION_MAP(window_), G_ACTION(item));
        g_object_unref(item);
    }
    action("new-file", [this] { newFile(); }, {"<Control>n"});
    action("new-project", [this] { newProject(); }, {"<Control><Shift>n"});
    action("new-form", [this] { newForm(); }, {"<Control><Alt>n"});
    action("open-file", [this] {
        choose(GTK_FILE_CHOOSER_ACTION_OPEN, "Open File", {}, [this](const QString &path) { openPath(path); });
    }, {"<Control>o"});
    action("open-project", [this] {
        choose(GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, "Open Project Folder", {},
               [this](const QString &path) { setProject(path); });
    }, {"<Control><Shift>o"});
    action("save", [this] { if (auto *form = currentForm()) saveForm(*form); else if (auto *editor = current()) save(*editor); }, {"<Control>s"});
    action("save-as", [this] { if (auto *editor = current()) saveAs(editor); }, {"<Control><Shift>s"});
    action("save-all", [this] { saveAll(); }, {"<Control><Alt>s"});
    action("close-file", [this] { if (auto *form = currentForm()) closeForm(form); else if (auto *editor = current()) closeEditor(editor); else closeGitDiff(); }, {"<Control>w"});
    action("quit", [this] { gtk_window_close(GTK_WINDOW(window_)); }, {"<Control>q"});
    action("undo", [this] { if (auto *form = currentForm()) form->undo(); else if (auto *editor = current()) gtk_text_buffer_undo(editor->buffer()); });
    action("redo", [this] { if (auto *form = currentForm()) form->redo(); else if (auto *editor = current()) gtk_text_buffer_redo(editor->buffer()); });
    action("cut", [this] {
        if (auto *editor = current())
            gtk_text_buffer_cut_clipboard(editor->buffer(), gtk_widget_get_clipboard(editor->view()), TRUE);
    });
    action("copy", [this] {
        if (auto *form = currentForm()) {
            if (auto control = form->copySelection()) componentClipboard_ = std::move(control);
            updateActions();
        } else if (auto *editor = current())
            gtk_text_buffer_copy_clipboard(editor->buffer(), gtk_widget_get_clipboard(editor->view()));
    });
    action("paste", [this] {
        if (auto *form = currentForm()) {
            if (componentClipboard_) form->paste(*componentClipboard_);
        } else if (auto *editor = current())
            gtk_text_buffer_paste_clipboard(editor->buffer(), gtk_widget_get_clipboard(editor->view()), nullptr, TRUE);
    });
    action("select-all", [this] {
        if (auto *editor = current()) {
            GtkTextIter start, end;
            gtk_text_buffer_get_bounds(editor->buffer(), &start, &end);
            gtk_text_buffer_select_range(editor->buffer(), &end, &start);
        }
    });
    action("find", [this] { showProjectSearch(); }, {"<Control>f"});
    action("find-next", [this] { find(false); }, {"F3"});
    action("find-previous", [this] { find(true); }, {"<Shift>F3"});
    action("code-completion", [this] {
        auto *editor = current();
        if (!editor || !isCpp(editor->path)) return;
        if (!completion_.available()) {
            notice("Install clangd and make it available on PATH to enable C++ code completion.");
            return;
        }
        gtk_widget_grab_focus(editor->view());
        editor->complete();
    }, {"<Control>space"});
    action("format-code", [this] { formatCode(); }, {"<Control><Shift>i"});
    action("format-settings", [this] { formattingSettings(); });
    action("appearance", [this] { appearanceSettings(); });
    action("goto", [this] { goToLine(); }, {"<Control>l"});
    action("build", [this] { build(Launch::None); }, {"F7"});
    action("cancel-build", [this] { builder_.cancel(); });
    action("run", [this] { build(Launch::Run); }, {"<Control>F5"});
    action("debug", [this] { build(Launch::Debug); }, {"F5"});
    action("listen-xdebug", [this] {
        if (!saveAll()) return;
        showPanel(PanelId::Output, true);
        gtk_notebook_set_current_page(GTK_NOTEBOOK(outputTabs_), 0);
        showPanel(PanelId::Debugger, true);
        updateBreakpoints();
        debugger_.listenForXdebug();
    });
    action("continue", [this] { debugger_.resume(); });
    action("pause", [this] { debugger_.interrupt(); }, {"F6"});
    action("step-over", [this] { debugger_.stepOver(); }, {"F10"});
    action("step-into", [this] { debugger_.stepInto(); }, {"F11"});
    action("step-out", [this] { debugger_.stepOut(); }, {"<Shift>F11"});
    action("stop", [this] { debugger_.stop(); }, {"<Shift>F5"});
    action("stop-program", [this] { program_.stop(); updateActions(); });
    action("breakpoint", [this] { if (auto *editor = current()) editor->toggleBreakpoint(editor->line()); }, {"F9"});
    action("watch", [this] { addWatch(); });
    action("insert-open-window", [this] { insertOpenWindow(); });
    action("project-settings", [this] { projectSettings(); });
    action("project-panel", [this] { showPanel(PanelId::Project, !panels_[0].visible); }, {"<Alt>1"});
    action("debug-panel", [this] { showPanel(PanelId::Debugger, !panels_[1].visible); }, {"<Alt>2"});
    action("output-panel", [this] { showPanel(PanelId::Output, !panels_[2].visible); }, {"<Alt>3"});
    action("git-panel", [this] { showGitPanel(); });
    action("refresh", [this] { refreshProject(); refreshGit(); });
    action("restart-terminal", [this] {
        shell_.launchShell(project_);
        showPanel(PanelId::Output, true);
        gtk_notebook_set_current_page(GTK_NOTEBOOK(outputTabs_), 1);
    });
    action("highlight", [this] {
        lineHighlighting_ = !lineHighlighting_;
        setProjectValue("editor/highlighting", lineHighlighting_);
        for (auto &editor : editors_) editor->setHighlighting(lineHighlighting_);
    });
    action("about", [this] {
        notice("Visual CPP2 " VISUAL_CPP2_VERSION "\n\nC++ and PHP workbench with GTK 4, GDB, Xdebug and a project terminal.");
    });
}

GtkWidget *Window::icon(const QString &role, int size) const {
    return icons::image(role, iconPack_, size);
}

GtkWidget *Window::iconButton(const QString &role) const {
    auto *button = gtk_button_new();
    gtk_button_set_child(GTK_BUTTON(button), icon(role, 16));
    return button;
}

GtkWidget *Window::tool(const char *actionName, const char *text, const char *hint, const char *iconName, bool showLabel) {
    auto *widget = gtk_button_new();
    auto *content = box(GTK_ORIENTATION_HORIZONTAL, 5);
    if (iconName) append(content, icon(QString::fromLatin1(iconName)));
    if (showLabel) append(content, label(text));
    gtk_button_set_child(GTK_BUTTON(widget), content);
    gtk_widget_set_tooltip_text(widget, hint);
    gtk_accessible_update_property(GTK_ACCESSIBLE(widget), GTK_ACCESSIBLE_PROPERTY_LABEL, text, -1);
    gtk_actionable_set_action_name(GTK_ACTIONABLE(widget), (QByteArray("win.") + actionName).constData());
    return widget;
}

void Window::updateMenuIcons() {
    populateRecent(recentFiles_, "recent/files");
    populateRecent(recentProjects_, "recent/projects");
    auto *menus = g_menu_new();
    auto bindMenu = [&](const char *title, std::initializer_list<std::pair<const char *, const char *>> items) {
        auto *menu = g_menu_new();
        for (const auto &[text, id] : items) gMenuItem(menu, text, id, iconPack_);
        g_menu_append_submenu(menus, title, G_MENU_MODEL(menu));
        g_object_unref(menu);
    };
    auto *file = g_menu_new();
    gMenuItem(file, "New C++ File…", "new-file", iconPack_);
    gMenuItem(file, "New Project…", "new-project", iconPack_);
    gMenuItem(file, "New Form…", "new-form", iconPack_);
    gMenuItem(file, "Open File…", "open-file", iconPack_);
    gMenuItem(file, "Open Project Folder…", "open-project", iconPack_);
    gMenuSubmenu(file, "Recent Files", recentFiles_, "document-open-recent-symbolic", iconPack_);
    gMenuSubmenu(file, "Recent Projects", recentProjects_, "folder-open-symbolic", iconPack_);
    gMenuItem(file, "Save", "save", iconPack_);
    gMenuItem(file, "Save As…", "save-as", iconPack_);
    gMenuItem(file, "Save All", "save-all", iconPack_);
    gMenuItem(file, "Close Tab", "close-file", iconPack_);
    gMenuItem(file, "Exit", "quit", iconPack_);
    g_menu_append_submenu(menus, "_File", G_MENU_MODEL(file));
    g_object_unref(file);
    bindMenu("_Edit", {{"Undo", "undo"}, {"Redo", "redo"}, {"Cut", "cut"}, {"Copy", "copy"}, {"Paste", "paste"},
        {"Select All", "select-all"}, {"Search Project…", "find"}, {"Find Next", "find-next"},
        {"Find Previous", "find-previous"}, {"Go to Line…", "goto"}, {"Code Completion", "code-completion"}, {"Format Code", "format-code"}, {"Toggle Breakpoint", "breakpoint"}});
    bindMenu("_View", {{"Project Explorer", "project-panel"}, {"Debugger", "debug-panel"},
        {"Output", "output-panel"}, {"Refresh Project Tree", "refresh"}});
    bindMenu("_Build", {{"Build", "build"}, {"Run", "run"}, {"Cancel Build", "cancel-build"}, {"Stop Program", "stop-program"}});
    bindMenu("_Debug", {{"Start Debugging", "debug"}, {"Listen for Xdebug", "listen-xdebug"},
        {"Continue", "continue"}, {"Pause", "pause"},
        {"Step Over", "step-over"}, {"Step Into", "step-into"}, {"Step Out", "step-out"},
        {"Stop Debugging", "stop"}, {"Add Watch…", "watch"}});
    bindMenu("_Settings", {{"Project Settings…", "project-settings"}, {"Code Formatting…", "format-settings"}, {"Appearance…", "appearance"}, {"Toggle Syntax Highlighting", "highlight"},
        {"Restart Project Terminal", "restart-terminal"}});
    bindMenu("_Help", {{"About Visual CPP2", "about"}});
    gtk_popover_menu_bar_set_menu_model(GTK_POPOVER_MENU_BAR(menuBar_), G_MENU_MODEL(menus));
    g_object_unref(menus);
    showMenuIcons(menuBar_);
}

void Window::makeLayout() {
    auto *root = box(GTK_ORIENTATION_VERTICAL, 0);
    gtk_window_set_child(GTK_WINDOW(window_), root);
    recentFiles_ = g_menu_new();
    recentProjects_ = g_menu_new();
    menuBar_ = gtk_popover_menu_bar_new_from_model(nullptr);
    auto *menuBar = menuBar_;
    updateMenuIcons();
    for (auto *recent : {recentFiles_, recentProjects_}) {
        g_signal_connect_object(recent, "items-changed", G_CALLBACK(+[](GMenuModel *, int, int, int, GtkWidget *bar) {
            showMenuIcons(bar);
        }), menuBar, G_CONNECT_AFTER);
    }
    // Keep the menu surface opaque at its edges on displays that render popup transparency as black.
    gtk_widget_add_css_class(menuBar, "opaque-menu-popups");
    auto *menuStyle = gtk_css_provider_new();
    gtk_css_provider_load_from_string(menuStyle, R"(
        menubar.opaque-menu-popups > item {
            padding-left: 26px;
            background-position: 6px center;
            background-repeat: no-repeat;
            background-size: 15px 15px;
        }
        menubar.opaque-menu-popups > item:nth-child(1) { background-image: -gtk-icontheme("folder-symbolic"); }
        menubar.opaque-menu-popups > item:nth-child(2) { background-image: -gtk-icontheme("document-edit-symbolic"); }
        menubar.opaque-menu-popups > item:nth-child(3) { background-image: -gtk-icontheme("view-list-symbolic"); }
        menubar.opaque-menu-popups > item:nth-child(4) { background-image: -gtk-icontheme("applications-engineering-symbolic"); }
        menubar.opaque-menu-popups > item:nth-child(5) { background-image: -gtk-icontheme("system-search-symbolic"); }
        menubar.opaque-menu-popups > item:nth-child(6) { background-image: -gtk-icontheme("preferences-system-symbolic"); }
        menubar.opaque-menu-popups > item:nth-child(7) { background-image: -gtk-icontheme("help-browser-symbolic"); }
        menubar.opaque-menu-popups popover, popover.workbench-completion, textview.code-editor popover, dropdown popover { margin: 0; }
        menubar.opaque-menu-popups popover > contents, popover.workbench-completion > contents, textview.code-editor popover > contents, dropdown popover > contents {
            margin: 0;
            box-shadow: none;
            border-radius: 0;
        }
    )");
    gtk_style_context_add_provider_for_display(gtk_widget_get_display(menuBar), GTK_STYLE_PROVIDER(menuStyle),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(menuStyle);
    append(root, menuBar);

    auto *toolbar = box(GTK_ORIENTATION_HORIZONTAL, 4);
    mainToolbar_ = toolbar;
    gtk_widget_add_css_class(toolbar, "workbench-toolbar");
    gtk_widget_add_css_class(toolbar, "main-toolbar");
    append(toolbar, tool("new-file", "New", "New C++ file (Ctrl+N)", "new", false));
    append(toolbar, tool("open-project", "Open Project", "Open project folder (Ctrl+Shift+O)", "open", false));
    append(toolbar, tool("save", "Save", "Save current file (Ctrl+S)", "save", false));
    append(toolbar, gtk_separator_new(GTK_ORIENTATION_VERTICAL));
    append(toolbar, tool("cut", "Cut", "Cut selection", "cut", false));
    append(toolbar, tool("copy", "Copy", "Copy selection", "copy", false));
    append(toolbar, tool("paste", "Paste", "Paste from clipboard", "paste", false));
    append(toolbar, tool("find", "Find", "Search project (Ctrl+F)", "find", false));
    append(toolbar, gtk_separator_new(GTK_ORIENTATION_VERTICAL));
    auto *formatButton = tool("format-code", "Format Code", "Format Code (Ctrl+Shift+I)", "format", true);
    gtk_widget_set_focus_on_click(formatButton, FALSE);
    append(toolbar, formatButton);
    append(toolbar, gtk_separator_new(GTK_ORIENTATION_VERTICAL));
    auto *buildButton = tool("build", "Build", "Build project (F7)", "build", true);
    append(toolbar, buildButton);
    auto *runButton = tool("run", "Run", "Build and run (Ctrl+F5)", "run", true);
    append(toolbar, runButton);
    append(toolbar, tool("debug", "Debug", "Start debugging or continue (F5)", "debug", true));
    auto *spring = box(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_hexpand(spring, TRUE);
    append(toolbar, spring);
    auto *configuration = label("Debug   •   Native", "dim-label");
    gtk_widget_add_css_class(configuration, "build-configuration");
    append(toolbar, tool("git-panel", "Git", "Git branch and changes", "git-branch", false));
    append(toolbar, configuration);
    append(root, toolbar);
    auto *toolbarDivider = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(toolbarDivider, "main-toolbar-divider");
    append(root, toolbarDivider);

    auto *vertical = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    gtk_widget_set_vexpand(vertical, TRUE);
    gtk_paned_set_wide_handle(GTK_PANED(vertical), TRUE);
    gtk_paned_set_resize_end_child(GTK_PANED(vertical), FALSE);
    gtk_paned_set_shrink_start_child(GTK_PANED(vertical), FALSE);
    append(root, vertical);
    auto *left = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    auto *right = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_paned_set_wide_handle(GTK_PANED(left), TRUE);
    gtk_paned_set_wide_handle(GTK_PANED(right), TRUE);
    gtk_paned_set_resize_start_child(GTK_PANED(left), FALSE);
    gtk_paned_set_resize_end_child(GTK_PANED(right), FALSE);
    gtk_paned_set_shrink_start_child(GTK_PANED(right), FALSE);
    gtk_paned_set_start_child(GTK_PANED(vertical), left);
    gtk_paned_set_end_child(GTK_PANED(left), right);

    auto *projectBody = box(GTK_ORIENTATION_VERTICAL);
    projectName_ = label("Workspace");
    gtk_label_set_ellipsize(GTK_LABEL(projectName_), PANGO_ELLIPSIZE_MIDDLE);
    auto *projectHeading = box(GTK_ORIENTATION_HORIZONTAL, 7);
    gtk_widget_add_css_class(projectHeading, "classic-panel-header");
    gtk_widget_add_css_class(projectHeading, "sidebar-section-header");
    gtk_widget_add_css_class(projectName_, "heading");
    append(projectHeading, icon("folder-open", 22));
    gtk_widget_set_hexpand(projectName_, TRUE);
    append(projectHeading, projectName_);
    projectCollapse_ = iconButton("up");
    click(projectCollapse_, [this] { setSidebarSectionCollapsed(false, !treeCollapsed_); });
    append(projectHeading, projectCollapse_);
    append(projectBody, projectHeading);
    files_ = box(GTK_ORIENTATION_VERTICAL, 1);
    gtk_widget_add_css_class(files_, "project-tree");
    projectScroll_ = scroll(files_);
    setupProjectTree(projectHeading);
    projectContents_ = box(GTK_ORIENTATION_VERTICAL);
    gtk_widget_set_vexpand(projectContents_, TRUE);
    append(projectContents_, projectScroll_);
    auto *refresh = tool("refresh", "Refresh Files", "Refresh project tree", "refresh", true);
    append(projectContents_, refresh);
    append(projectBody, projectContents_);
    paletteSplit_ = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    gtk_paned_set_start_child(GTK_PANED(paletteSplit_), projectBody);
    gtk_paned_set_end_child(GTK_PANED(paletteSplit_), makePalette());
    gtk_paned_set_resize_start_child(GTK_PANED(paletteSplit_), TRUE);
    gtk_paned_set_resize_end_child(GTK_PANED(paletteSplit_), TRUE);
    gtk_paned_set_shrink_start_child(GTK_PANED(paletteSplit_), FALSE);
    gtk_paned_set_shrink_end_child(GTK_PANED(paletteSplit_), FALSE);
    makePanel(PanelId::Project, "Project Explorer", makeProjectSidebar(paletteSplit_), left, true);
    gtk_widget_set_size_request(panels_[0].root, 188, -1);
    gtk_paned_set_position(GTK_PANED(left), 218);

    editorArea_ = gtk_stack_new();
    gtk_widget_set_hexpand(editorArea_, TRUE);
    gtk_widget_set_vexpand(editorArea_, TRUE);
    gtk_paned_set_start_child(GTK_PANED(right), editorArea_);
    notebook_ = gtk_notebook_new();
    gtk_notebook_set_scrollable(GTK_NOTEBOOK(notebook_), TRUE);
    gtk_stack_add_named(GTK_STACK(editorArea_), notebook_, "editors");
    g_signal_connect_after(notebook_, "switch-page", reinterpret_cast<GCallback>(+[](GtkNotebook *, GtkWidget *page, guint, gpointer data) {
        auto &self = *static_cast<Window *>(data);
        self.updateStatus();
        self.updateActions();
        if (auto *form = static_cast<FormDesigner *>(g_object_get_data(G_OBJECT(page), "form-designer")))
            form->focusCanvas();
    }), this);

    welcome_ = box(GTK_ORIENTATION_VERTICAL, 0);
    auto *welcomeScroll = scroll(welcome_);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(welcomeScroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_stack_add_named(GTK_STACK(editorArea_), welcomeScroll, "welcome");
    auto *cardBody = box(GTK_ORIENTATION_VERTICAL, 14);
    margins(cardBody, 24);
    append(welcome_, cardBody);
    auto *appIcon = gtk_image_new_from_icon_name("org.classiccpp.Workbench");
    gtk_image_set_pixel_size(GTK_IMAGE(appIcon), 64);
    gtk_widget_set_halign(appIcon, GTK_ALIGN_START);
    append(cardBody, appIcon);
    append(cardBody, label("Start a workspace", "title-1"));
    auto *description = label("Open a project folder, or start a C++ or web project from a template.");
    gtk_label_set_wrap(GTK_LABEL(description), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(description), 57);
    append(cardBody, description);
    auto *choices = box(GTK_ORIENTATION_HORIZONTAL, 7);
    append(choices, tool("open-project", "Open Project…", "Open project folder", "open", true));
    append(choices, tool("new-project", "New Project…", "Choose a project template", "new", true));
    append(choices, tool("new-form", "New Form…", "Create a GTK window visually", "float", true));
    append(cardBody, choices);
    auto *keyLine = label("F7  Build     F5  Debug     F9  Breakpoint", "dim-label");
    append(cardBody, keyLine);
    gtk_stack_set_visible_child_name(GTK_STACK(editorArea_), "welcome");

    auto *debugBody = box(GTK_ORIENTATION_VERTICAL);
    auto *localsHeader = section("Locals & Arguments");
    gtk_widget_add_css_class(localsHeader, "classic-panel-header");
    append(debugBody, localsHeader);
    auto *head = box(GTK_ORIENTATION_HORIZONTAL);
    auto *name = label("Name");
    auto *value = label("Value");
    gtk_widget_set_size_request(name, 112, -1);
    gtk_widget_set_hexpand(value, TRUE);
    append(head, name);
    append(head, value);
    append(debugBody, head);
    variables_ = list();
    append(debugBody, scroll(variables_));
    auto *stackHeader = section("Call Stack");
    gtk_widget_add_css_class(stackHeader, "classic-panel-header");
    append(debugBody, stackHeader);
    stack_ = list();
    auto *stackScroll = scroll(stack_);
    gtk_widget_set_size_request(stackScroll, -1, 73);
    append(debugBody, stackScroll);
    g_signal_connect(stack_, "row-activated", reinterpret_cast<GCallback>(+[](GtkListBox *, GtkListBoxRow *row, gpointer data) {
        auto &self = *static_cast<Window *>(data);
        const int level = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "frame-level"));
        if (level > 0) self.debugger_.selectFrame(level - 1);
    }), this);
    auto *watchHeader = box(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(watchHeader, "classic-panel-header");
    auto *watchLabel = section("Watch");
    gtk_widget_set_hexpand(watchLabel, TRUE);
    append(watchHeader, watchLabel);
    append(watchHeader, tool("watch", "Add Watch", "Add a GDB expression", "add", false));
    auto *removeWatch = iconButton("remove");
    click(removeWatch, [this] {
        auto *row = gtk_list_box_get_selected_row(GTK_LIST_BOX(watchList_));
        if (!row || watches_.isEmpty()) return;
        watches_.removeAt(gtk_list_box_row_get_index(row));
        setProjectValue("project/watches", watches_);
        refreshWatches();
    });
    gtk_widget_set_tooltip_text(removeWatch, "Remove selected watch");
    append(watchHeader, removeWatch);
    append(debugBody, watchHeader);
    watchList_ = list();
    auto *watchScroll = scroll(watchList_);
    gtk_widget_set_size_request(watchScroll, -1, 65);
    append(debugBody, watchScroll);
    makePanel(PanelId::Debugger, "Debugger", debugBody, right, false);
    gtk_widget_set_size_request(panels_[1].root, 242, -1);

    auto *output = box(GTK_ORIENTATION_VERTICAL);
    auto *controls = box(GTK_ORIENTATION_HORIZONTAL, 3);
    gtk_widget_add_css_class(controls, "workbench-toolbar");
    gtk_widget_add_css_class(controls, "debug-toolbar");
    append(controls, tool("continue", "Continue", "Continue execution (F5)", "run", false));
    append(controls, tool("pause", "Pause", "Pause execution (F6)", "pause", false));
    auto *stop = tool("stop", "Stop Debugging", "Stop debugger (Shift+F5)", "stop", false);
    append(controls, stop);
    append(controls, gtk_separator_new(GTK_ORIENTATION_VERTICAL));
    append(controls, tool("step-over", "Step Over", "Step over (F10)", "next", false));
    append(controls, tool("step-into", "Step Into", "Step into (F11)", "down", false));
    append(controls, tool("step-out", "Step Out", "Step out (Shift+F11)", "up", false));
    append(controls, gtk_separator_new(GTK_ORIENTATION_VERTICAL));
    append(controls, tool("cancel-build", "Cancel Build", "Cancel current build", "cancel", false));
    append(output, controls);
    outputTabs_ = gtk_notebook_new();
    gtk_widget_set_vexpand(outputTabs_, TRUE);
    log_ = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(log_), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(log_), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(log_), TRUE);
    gtk_widget_add_css_class(log_, "workbench-build-log");
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(log_), 7);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(log_), 5);
    auto *logClick = gtk_gesture_click_new();
    g_signal_connect(logClick, "pressed", reinterpret_cast<GCallback>(+[](GtkGestureClick *, int count, double x, double y, gpointer data) {
        if (count != 2) return;
        auto &self = *static_cast<Window *>(data);
        int bx, by;
        auto *view = GTK_TEXT_VIEW(self.log_);
        gtk_text_view_window_to_buffer_coords(view, GTK_TEXT_WINDOW_WIDGET, x, y, &bx, &by);
        GtkTextIter position;
        gtk_text_view_get_iter_at_location(view, &position, bx, by);
        self.jumpToDiagnostic(gtk_text_iter_get_line(&position));
    }), this);
    gtk_widget_add_controller(log_, GTK_EVENT_CONTROLLER(logClick));
    auto outputLabel = [this](const char *text, const char *role) {
        auto *tab = box(GTK_ORIENTATION_HORIZONTAL, 5);
        append(tab, icon(role, 16));
        append(tab, label(text));
        return tab;
    };
    gtk_notebook_append_page(GTK_NOTEBOOK(outputTabs_), scroll(log_), outputLabel("Build Info", "document"));
    gtk_notebook_append_page(GTK_NOTEBOOK(outputTabs_), shell_.widget(), outputLabel("Terminal", "terminal"));
    gtk_notebook_append_page(GTK_NOTEBOOK(outputTabs_), program_.widget(), outputLabel("Program I/O", "run"));
    append(output, outputTabs_);
    makePanel(PanelId::Output, "Output", output, vertical, false);
    gtk_widget_set_size_request(panels_[2].root, -1, 175);

    auto *status = box(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_add_css_class(status, "workbench-status");
    state_ = label("Ready");
    statusPosition_ = label("Ln —   Col —");
    statusFile_ = label("");
    gtk_widget_set_hexpand(statusFile_, TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(statusFile_), PANGO_ELLIPSIZE_MIDDLE);
    append(status, state_);
    append(status, statusFile_);
    append(status, statusPosition_);
    append(status, label("UTF-8"));
    append(root, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    append(root, status);
    lineHighlighting_ = settings_.value("editor/highlighting", true).toBool();
    showVariables({});
    showStack({});
    refreshWatches();
}

GtkWidget *Window::makePanel(PanelId id, const char *name, GtkWidget *body, GtkWidget *dock, bool start) {
    auto &panel = panels_[static_cast<size_t>(id)];
    panel.root = box(GTK_ORIENTATION_VERTICAL);
    g_object_ref_sink(panel.root);
    g_object_set_data_full(G_OBJECT(panel.root), "panel-name", g_strdup(name), g_free);
    panel.body = body;
    panel.dock = dock;
    panel.start = start;
    auto *bar = box(GTK_ORIENTATION_HORIZONTAL, 3);
    gtk_widget_add_css_class(bar, "classic-panel-header");
    auto *title = label(name);
    gtk_widget_set_hexpand(title, TRUE);
    append(bar, title);
    auto *floating = iconButton("float");
    click(floating, [this, id] { floatPanel(id); });
    gtk_widget_set_tooltip_text(floating, "Detach or dock panel");
    append(bar, floating);
    auto *hide = iconButton("close");
    click(hide, [this, id] { showPanel(id, false); });
    gtk_widget_set_tooltip_text(hide, "Hide panel");
    append(bar, hide);
    append(panel.root, bar);
    append(panel.root, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    gtk_widget_set_vexpand(body, TRUE);
    append(panel.root, body);
    attach(panel);
    return panel.root;
}

void Window::attach(Panel &panel) { setPanelChild(panel.dock, panel.start, panel.root); }

void Window::showPanel(PanelId id, bool visible) {
    auto &panel = panels_[static_cast<size_t>(id)];
    if (!restoringLayout_ && panel.visible != visible && !visible) {
        rememberDockSize(panel);
        saveFloatingGeometry(id);
    }
    const bool becomingVisible = visible && !panel.visible;
    panel.visible = visible;
    if (panel.floating) {
        if (visible && gtk_widget_get_mapped(window_)) {
            gtk_window_present(GTK_WINDOW(panel.floating));
            setApplicationIcon(panel.floating, application_);
        } else gtk_widget_set_visible(panel.floating, FALSE);
    } else {
        gtk_widget_set_visible(panel.root, visible);
        if (becomingVisible && !restoringLayout_) { panel.restoreThickness = true; scheduleDockLayout(); }
    }
}

void Window::floatPanel(PanelId id) {
    auto &panel = panels_[static_cast<size_t>(id)];
    if (panel.floating) {
        if (!restoringLayout_) saveFloatingGeometry(id);
        auto *floating = panel.floating;
        panel.floating = nullptr;
        gtk_window_set_child(GTK_WINDOW(floating), nullptr);
        attach(panel);
        gtk_window_destroy(GTK_WINDOW(floating));
        gtk_widget_set_visible(panel.root, panel.visible);
        if (panel.visible && !restoringLayout_) { panel.restoreThickness = true; scheduleDockLayout(); }
        return;
    }
    if (!restoringLayout_) rememberDockSize(panel);
    setPanelChild(panel.dock, panel.start, nullptr);
    panel.floating = gtk_window_new();
    gtk_window_set_transient_for(GTK_WINDOW(panel.floating), GTK_WINDOW(window_));
    gtk_widget_insert_action_group(panel.floating, "win", G_ACTION_GROUP(window_));
    gtk_window_set_title(GTK_WINDOW(panel.floating), static_cast<const char *>(g_object_get_data(G_OBJECT(panel.root), "panel-name")));
    gtk_window_set_child(GTK_WINDOW(panel.floating), panel.root);
    g_signal_connect(panel.floating, "close-request", reinterpret_cast<GCallback>(+[](GtkWindow *window, gpointer data) -> gboolean {
        auto &self = *static_cast<Window *>(data);
        for (size_t i = 0; i < self.panels_.size(); ++i) {
            if (self.panels_[i].floating == GTK_WIDGET(window)) {
                self.floatPanel(static_cast<PanelId>(i));
                return TRUE;
            }
        }
        return FALSE;
    }), this);
    restoreFloatingGeometry(id);
    if (!restoringLayout_) showPanel(id, true);
}

void Window::updateStatus() {
    if (!state_) return;
    QString state = "Ready";
    if (builder_.busy()) state = "Building";
    else {
        switch (debugger_.state()) {
        case Debugger::State::Starting: state = debugger_.phpActive() ? "Waiting for Xdebug" : "Starting GDB"; break;
        case Debugger::State::Running: state = "Debugging"; break;
        case Debugger::State::Paused: state = "Paused"; break;
        case Debugger::State::Stopping: state = "Stopping"; break;
        case Debugger::State::Idle: if (program_.running()) state = "Running"; break;
        }
    }
    setText(state_, state);
    auto *editor = current();
    markProjectFile();
    setText(statusPosition_, editor ? QString("Ln %1   Col %2").arg(editor->line()).arg(editor->column()) : "Ln —   Col —");
    auto *form = currentForm();
    setText(statusFile_, editor ? editor->path : form ? form->path() : project_);
}

void Window::updateActions() {
    auto *editor = current();
    for (auto *name : {"save", "save-as", "close-file", "cut", "select-all",
                       "find-next", "find-previous", "goto", "breakpoint", "undo", "redo"})
        enable(name, editor != nullptr);
    auto *designer = currentForm();
    const bool form = designer != nullptr;
    enable("copy", editor || (designer && designer->hasSelection()));
    enable("paste", editor || (designer && designer->canPaste() && componentClipboard_));
    for (const auto *name : {"save", "close-file", "undo", "redo"}) enable(name, form || editor);
    enable("close-file", form || editor || (gitDiff_ &&
        gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook_)) == gtk_notebook_page_num(GTK_NOTEBOOK(notebook_), gitDiff_)));
    if (paletteItems_) gtk_widget_set_sensitive(paletteItems_, form);
    enable("save-all", !editors_.empty() || !forms_.empty());
    enable("code-completion", editor && isCpp(editor->path));
    enable("insert-open-window", editor && isCpp(editor->path));
    enable("format-code", editor && isCpp(editor->path) && !formatProcess_);
    const auto state = debugger_.state();
    const bool paused = state == Debugger::State::Paused;
    const bool idle = state == Debugger::State::Idle;
    const bool stopped = idle && !builder_.busy() && !program_.running();
    const bool canBuild = !options_.command.isEmpty() || QFileInfo::exists(QDir(project_).filePath("CMakeLists.txt")) ||
                          (editor && (isTranslationUnit(editor->path) || languageForPath(editor->path) == Language::Php));
    enable("build", stopped && canBuild);
    enable("run", stopped && (canBuild || !projectValue("project/startupForm").toString().isEmpty()));
    enable("debug", (stopped && canBuild) || paused);
    enable("listen-xdebug", stopped);
    enable("stop-program", idle && program_.running());
    enable("cancel-build", builder_.busy());
    enable("continue", paused);
    enable("step-over", paused);
    enable("step-into", paused);
    enable("step-out", paused);
    enable("pause", state == Debugger::State::Running && !debugger_.phpActive());
    enable("stop", !idle && state != Debugger::State::Stopping);
}

