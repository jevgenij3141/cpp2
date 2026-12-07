#include "window.h"
#include "widgets.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <algorithm>

using namespace widgets;

namespace {
constexpr int maxHits = 2000;
constexpr qint64 maxFileSize = 8 * 1024 * 1024;

void clearResults(GtkWidget *list) {
    while (auto *child = gtk_widget_get_first_child(list)) gtk_box_remove(GTK_BOX(list), child);
}

qsizetype characterCount(QStringView text) {
    return text.size() - std::count_if(text.begin(), text.end(), [](QChar c) { return c.isLowSurrogate(); });
}

QString snippet(QStringView line, qsizetype start, qsizetype end) {
    auto left = qMax<qsizetype>(0, start - 24);
    auto right = qMin(line.size(), end + 48);
    if (left > 0 && line[left].isLowSurrogate()) --left;
    if (right < line.size() && line[right].isLowSurrogate()) ++right;
    const auto escape = [&](qsizetype from, qsizetype to) {
        return line.mid(from, to - from).toString().replace('\t', "    ").toHtmlEscaped();
    };
    return (left ? QStringLiteral("…") : QString{}) + escape(left, start) +
           "<span background=\"#ffdf55\" foreground=\"#161616\">" + escape(start, end) +
           "</span>" + escape(end, right) + (right < line.size() ? QStringLiteral("…") : QString{});
}

bool searchableDirectory(const QString &name) {
    return name != ".git" && name != ".hg" && name != ".svn" && name != ".classic-build" &&
           name != "CMakeFiles";
}
}

struct Window::SearchHit {
    QString path, match, preview;
    int line, column, length;
};

GtkWidget *Window::makeProjectSidebar(GtkWidget *project) {
    auto *body = box(GTK_ORIENTATION_HORIZONTAL);
    auto *rail = box(GTK_ORIENTATION_VERTICAL, 4);
    margins(rail, 3);
    gtk_widget_add_css_class(rail, "project-rail");
    const auto mode = [&](const char *role, const char *description) {
        auto *toggle = gtk_toggle_button_new();
        gtk_button_set_child(GTK_BUTTON(toggle), icon(role, 18));
        gtk_widget_set_tooltip_text(toggle, description);
        gtk_accessible_update_property(GTK_ACCESSIBLE(toggle), GTK_ACCESSIBLE_PROPERTY_LABEL, description, -1);
        append(rail, toggle);
        return toggle;
    };
    searchMode_ = mode("find", "Project Search");
    projectMode_ = mode("folder", "Project Explorer");
    gtk_toggle_button_set_group(GTK_TOGGLE_BUTTON(projectMode_), GTK_TOGGLE_BUTTON(searchMode_));
    gitMode_ = mode("git-branch", "Git Changes");
    gtk_toggle_button_set_group(GTK_TOGGLE_BUTTON(gitMode_), GTK_TOGGLE_BUTTON(searchMode_));
    click(gitMode_, [this] { showGitPanel(); });
    append(body, rail);
    append(body, gtk_separator_new(GTK_ORIENTATION_VERTICAL));

    sidebarStack_ = gtk_stack_new();
    gtk_stack_set_hhomogeneous(GTK_STACK(sidebarStack_), FALSE);
    gtk_stack_set_vhomogeneous(GTK_STACK(sidebarStack_), FALSE);
    gtk_widget_set_hexpand(sidebarStack_, TRUE);
    gtk_stack_add_named(GTK_STACK(sidebarStack_), project, "project");

    auto *search = box(GTK_ORIENTATION_VERTICAL, 5);
    auto *heading = box(GTK_ORIENTATION_VERTICAL, 4);
    margins(heading, 5);
    auto *searchTitle = label("Project Search", "heading");
    gtk_widget_add_css_class(searchTitle, "classic-panel-header");
    append(search, searchTitle);
    auto *queryRow = box(GTK_ORIENTATION_HORIZONTAL, 4);
    searchEntry_ = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(searchEntry_), "Find in project");
    gtk_entry_set_max_length(GTK_ENTRY(searchEntry_), 512);
    gtk_editable_set_width_chars(GTK_EDITABLE(searchEntry_), 8);
    gtk_widget_set_hexpand(searchEntry_, TRUE);
    append(queryRow, searchEntry_);
    auto *submit = iconButton("find");
    gtk_widget_set_tooltip_text(submit, "Search");
    click(submit, [this] { startProjectSearch(); });
    append(queryRow, submit);
    append(heading, queryRow);
    searchScopeRow_ = box(GTK_ORIENTATION_HORIZONTAL, 4);
    searchScopeLabel_ = label({}, "dim-label");
    gtk_label_set_ellipsize(GTK_LABEL(searchScopeLabel_), PANGO_ELLIPSIZE_MIDDLE);
    gtk_widget_set_hexpand(searchScopeLabel_, TRUE);
    append(searchScopeRow_, searchScopeLabel_);
    auto *clearScope = iconButton("close");
    gtk_widget_set_tooltip_text(clearScope, "Search Entire Project");
    gtk_accessible_update_property(GTK_ACCESSIBLE(clearScope), GTK_ACCESSIBLE_PROPERTY_LABEL, "Search Entire Project", -1);
    click(clearScope, [this] { searchInDirectory(project_); });
    append(searchScopeRow_, clearScope);
    gtk_widget_set_visible(searchScopeRow_, FALSE);
    append(heading, searchScopeRow_);
    searchPartial_ = gtk_check_button_new_with_label("Match part of word");
    append(heading, searchPartial_);
    searchStatus_ = label({}, "dim-label");
    gtk_label_set_wrap(GTK_LABEL(searchStatus_), TRUE);
    append(heading, searchStatus_);
    append(search, heading);
    searchList_ = box(GTK_ORIENTATION_VERTICAL, 4);
    auto *results = scroll(searchList_);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(results), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    append(search, results);
    gtk_stack_add_named(GTK_STACK(sidebarStack_), search, "search");
    gtk_stack_add_named(GTK_STACK(sidebarStack_), makeGitPanel(), "git");
    append(body, sidebarStack_);

    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(projectMode_), TRUE);
    click(projectMode_, [this] {
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(projectMode_), TRUE);
        gtk_stack_set_visible_child_name(GTK_STACK(sidebarStack_), "project");
        scheduleDockLayout();
    });
    click(searchMode_, [this] { openProjectSearchPanel(); });
    g_signal_connect(searchEntry_, "activate", reinterpret_cast<GCallback>(+[](GtkEntry *, gpointer data) {
        static_cast<Window *>(data)->startProjectSearch();
    }), this);
    return body;
}

void Window::setSidebarSectionCollapsed(bool components, bool collapsed) {
    if (!treeCollapsed_ && !paletteCollapsed_ && paletteSplitPending_ == -2)
        paletteSplitPending_ = gtk_paned_get_position(GTK_PANED(paletteSplit_));
    if (!components && collapsed && gtk_widget_get_mapped(projectScroll_))
        restoreTreeScroll_ = gtk_adjustment_get_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(projectScroll_)));
    (components ? paletteCollapsed_ : treeCollapsed_) = collapsed;
    setProjectValue(components ? "layout/componentsCollapsed" : "layout/treeCollapsed", collapsed);
    updateSidebarSections();
    scheduleDockLayout();
}

void Window::updateSidebarSections() {
    const auto update = [this](GtkWidget *button, GtkWidget *content, bool collapsed, const char *name) {
        gtk_widget_set_visible(content, !collapsed);
        gtk_button_set_child(GTK_BUTTON(button), icon(collapsed ? "down" : "up", 16));
        const auto description = (QString(collapsed ? "Expand " : "Collapse ") + name).toUtf8();
        gtk_widget_set_tooltip_text(button, description.constData());
        gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, description.constData(), -1);
        gtk_accessible_update_state(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_STATE_EXPANDED, !collapsed, -1);
    };
    update(projectCollapse_, projectContents_, treeCollapsed_, "project tree");
    update(paletteCollapse_, paletteContents_, paletteCollapsed_, "Components");
    gtk_paned_set_resize_start_child(GTK_PANED(paletteSplit_), !treeCollapsed_);
    gtk_paned_set_resize_end_child(GTK_PANED(paletteSplit_), !paletteCollapsed_ || treeCollapsed_);
}

void Window::resetProjectSearch() {
    setProjectSearchDirectory({});
    searchWorker_.request_stop();
    ++searchGeneration_;
    clearResults(searchList_);
    setText(searchStatus_, {});
    gtk_editable_set_text(GTK_EDITABLE(searchEntry_), searchText_.toUtf8().constData());
    gtk_check_button_set_active(GTK_CHECK_BUTTON(searchPartial_), projectValue("project/searchPartial", false).toBool());
}

void Window::openProjectSearchPanel() {
    showPanel(PanelId::Project, true);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(searchMode_), TRUE);
    gtk_stack_set_visible_child_name(GTK_STACK(sidebarStack_), "search");
    gtk_widget_grab_focus(searchEntry_);
}

void Window::searchInDirectory(const QString &directory) {
    setProjectSearchDirectory(directory == project_ ? QString{} : directory);
    openProjectSearchPanel();
    gtk_editable_select_region(GTK_EDITABLE(searchEntry_), 0, -1);
}

void Window::setProjectSearchDirectory(const QString &directory) {
    if (searchDirectory_ == directory) return;
    searchDirectory_ = directory;
    searchWorker_.request_stop();
    ++searchGeneration_;
    clearResults(searchList_);
    setText(searchStatus_, {});
    gtk_widget_set_visible(searchScopeRow_, !directory.isEmpty());
    const auto caption = directory.isEmpty() ? QString{} : QString("In %1").arg(relativeProjectPath(directory));
    setText(searchScopeLabel_, caption);
    gtk_widget_set_tooltip_text(searchScopeLabel_, caption.toUtf8().constData());
    gtk_entry_set_placeholder_text(GTK_ENTRY(searchEntry_), directory.isEmpty() ? "Find in project" : "Find in folder");
}

void Window::showProjectSearch() {
    auto *content = box(GTK_ORIENTATION_VERTICAL, 6);
    auto *query = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(query), "Find in project");
    gtk_entry_set_max_length(GTK_ENTRY(query), 512);
    gtk_entry_set_activates_default(GTK_ENTRY(query), TRUE);
    gtk_editable_set_text(GTK_EDITABLE(query), gtk_editable_get_text(GTK_EDITABLE(searchEntry_)));
    append(content, query);
    auto *partial = gtk_check_button_new_with_label("Match part of word");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(partial), gtk_check_button_get_active(GTK_CHECK_BUTTON(searchPartial_)));
    append(content, partial);
    const auto project = project_;
    modal(GTK_WINDOW(window_), "Advanced Search", content, {{"_Cancel", GTK_RESPONSE_CANCEL},
        {"_Search", GTK_RESPONSE_ACCEPT}}, [this, query, partial, project](int response) {
        if (response != GTK_RESPONSE_ACCEPT || project_ != project) return;
        setProjectSearchDirectory({});
        gtk_editable_set_text(GTK_EDITABLE(searchEntry_), gtk_editable_get_text(GTK_EDITABLE(query)));
        gtk_check_button_set_active(GTK_CHECK_BUTTON(searchPartial_), gtk_check_button_get_active(GTK_CHECK_BUTTON(partial)));
        startProjectSearch();
    }, 420);
}

void Window::startProjectSearch() {
    openProjectSearchPanel();
    searchWorker_.request_stop();
    const auto generation = ++searchGeneration_;
    clearResults(searchList_);
    const auto query = QString::fromUtf8(gtk_editable_get_text(GTK_EDITABLE(searchEntry_)));
    if (query.isEmpty()) {
        setText(searchStatus_, "Enter text to search.");
        return;
    }
    if (!searchDirectory_.isEmpty() && projectDirectory(searchDirectory_) != searchDirectory_) {
        setText(searchStatus_, "This folder is unavailable. Select another folder or search the entire project.");
        return;
    }
    const bool partial = gtk_check_button_get_active(GTK_CHECK_BUTTON(searchPartial_));
    setProjectValue("project/searchPartial", partial);
    searchText_ = query;
    setText(searchStatus_, "Searching…");
    QMap<QString, QString> buffers;
    for (const auto &editor : editors_) {
        const auto relative = relativeProjectPath(editor->path);
        if (!relative.isEmpty()) buffers.insert(relative, editor->text());
    }
    const auto scope = searchDirectory_.isEmpty() ? project_ : searchDirectory_;
    searchWorker_ = std::jthread([this, generation, project = project_, scope, query, partial, buffers = std::move(buffers)](std::stop_token stop) {
        const auto escaped = QRegularExpression::escape(query);
        const QRegularExpression pattern(partial ? escaped : "(?<![\\p{L}\\p{M}\\p{N}_])" + escaped + "(?![\\p{L}\\p{M}\\p{N}_])");
        const QDir root(project);
        QStringList directories{scope};
        QList<SearchHit> hits;
        while (!directories.isEmpty() && !stop.stop_requested() && hits.size() <= maxHits) {
            const auto directory = directories.takeLast();
            const auto entries = QDir(directory).entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot |
                QDir::NoSymLinks | QDir::Hidden, QDir::Name | QDir::DirsLast);
            for (const auto &entry : entries) {
                if (stop.stop_requested() || hits.size() > maxHits) break;
                if (entry.isDir()) {
                    if (!entry.isJunction() && searchableDirectory(entry.fileName()) &&
                        !QDir(entry.absoluteFilePath()).exists("CMakeCache.txt"))
                        directories.append(entry.absoluteFilePath());
                    continue;
                }
                const auto relative = root.relativeFilePath(entry.absoluteFilePath());
                if (relative == ".classiccpp.ini") continue;
                QString text;
                const auto open = buffers.constFind(relative);
                if (open != buffers.cend()) text = open.value();
                else {
                    QFile file(entry.absoluteFilePath());
                    if (entry.size() > maxFileSize || !file.open(QIODevice::ReadOnly)) continue;
                    auto bytes = file.read(maxFileSize + 1);
                    if (bytes.size() > maxFileSize || file.error() != QFileDevice::NoError ||
                        bytes.contains('\0') || !bytes.isValidUtf8()) continue;
                    if (bytes.startsWith("\xef\xbb\xbf")) bytes.remove(0, 3);
                    text = QString::fromUtf8(bytes.replace("\r\n", "\n"));
                }
                qsizetype start = 0;
                for (int lineNumber = 1; start < text.size() && !stop.stop_requested() && hits.size() <= maxHits; ++lineNumber) {
                    const auto newline = text.indexOf('\n', start);
                    const auto end = newline < 0 ? text.size() : newline;
                    const auto line = QStringView(text).mid(start, end - start);
                    auto matches = pattern.globalMatch(line.toString());
                    qsizetype last = 0, column = 1;
                    while (matches.hasNext() && hits.size() <= maxHits && !stop.stop_requested()) {
                        const auto match = matches.next();
                        const auto from = match.capturedStart();
                        const auto to = match.capturedEnd();
                        column += characterCount(line.mid(last, from - last));
                        last = from;
                        hits.append({relative, match.captured(), snippet(line, from, to), lineNumber,
                                     int(column), int(characterCount(line.mid(from, to - from)))});
                    }
                    start = end + 1;
                }
            }
        }
        if (stop.stop_requested()) return;
        const bool capped = hits.size() > maxHits;
        if (capped) hits.removeLast();
        std::stable_sort(hits.begin(), hits.end(), [](const auto &a, const auto &b) { return a.path < b.path; });
        QMetaObject::invokeMethod(this, [this, generation, hits = std::move(hits), capped] {
            if (closing_ || searchGeneration_ != generation) return;
            setText(searchStatus_, hits.isEmpty() ? QString("No matches.") :
                capped ? QString("Showing the first %1 matches.").arg(maxHits) : QString("%1 matches").arg(hits.size()));
            QString previous;
            for (const auto &hit : hits) {
                if (hit.path != previous) {
                    if (!previous.isEmpty()) {
                        auto *separator = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
                        gtk_widget_set_margin_top(separator, 4);
                        append(searchList_, separator);
                    }
                    previous = hit.path;
                    auto *name = label({}, "dim-label");
                    const auto caption = "<small>" + hit.path.toHtmlEscaped() + "</small>";
                    gtk_label_set_markup(GTK_LABEL(name), caption.toUtf8().constData());
                    gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_MIDDLE);
                    gtk_widget_set_tooltip_text(name, hit.path.toUtf8().constData());
                    gtk_widget_add_css_class(name, "project-search-file");
                    append(searchList_, name);
                }
                auto *row = button("", [this, hit] { openSearchHit(hit); });
                gtk_widget_add_css_class(row, "flat");
                auto *preview = label({});
                const auto markup = QString("<small>%1:%2</small>  ").arg(hit.line).arg(hit.column) + hit.preview;
                gtk_label_set_markup(GTK_LABEL(preview), markup.toUtf8().constData());
                gtk_label_set_wrap(GTK_LABEL(preview), TRUE);
                gtk_label_set_wrap_mode(GTK_LABEL(preview), PANGO_WRAP_WORD_CHAR);
                gtk_label_set_max_width_chars(GTK_LABEL(preview), 28);
                gtk_widget_set_tooltip_markup(row, markup.toUtf8().constData());
                gtk_button_set_child(GTK_BUTTON(row), preview);
                append(searchList_, row);
            }
        }, Qt::QueuedConnection);
    });
}

void Window::openSearchHit(const SearchHit &hit) {
    auto *editor = openFile(QDir(project_).filePath(hit.path));
    if (!editor) return;
    editor->goTo(hit.line, hit.column);
    auto *buffer = editor->buffer();
    GtkTextIter start;
    gtk_text_buffer_get_iter_at_mark(buffer, &start, gtk_text_buffer_get_insert(buffer));
    auto end = start;
    gtk_text_iter_forward_chars(&end, hit.length);
    auto *actual = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
    const bool matches = editor->line() == hit.line && editor->column() == hit.column &&
                         QString::fromUtf8(actual) == hit.match;
    g_free(actual);
    if (!matches) {
        setText(searchStatus_, "File changed. Run the search again.");
        return;
    }
    gtk_text_buffer_select_range(buffer, &start, &end);
}
