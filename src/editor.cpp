#include "editor.h"
#include "language.h"

#include <QFile>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <gtksourceview/gtksource.h>
#include <algorithm>
#include <array>

namespace {
GtkSourceStyleScheme *workshopStyleScheme() {
    static auto *manager = []() -> GtkSourceStyleSchemeManager * {
        static QTemporaryDir directory;
        if (!directory.isValid()) return nullptr;
        auto *resource = g_resources_lookup_data("/org/classiccpp/styles/workshop-98.xml", G_RESOURCE_LOOKUP_FLAGS_NONE, nullptr);
        if (!resource) return nullptr;
        gsize size = 0;
        const auto *data = static_cast<const char *>(g_bytes_get_data(resource, &size));
        QFile file(directory.filePath("workshop-98.xml"));
        const bool written = file.open(QIODevice::WriteOnly) && file.write(data, qint64(size)) == qint64(size) && file.flush();
        g_bytes_unref(resource);
        if (!written) return nullptr;
        file.close();
        auto *manager = gtk_source_style_scheme_manager_get_default();
        gtk_source_style_scheme_manager_append_search_path(manager, directory.path().toUtf8().constData());
        return manager;
    }();
    return manager ? gtk_source_style_scheme_manager_get_scheme(manager, "visual-cpp2-workshop-98") : nullptr;
}

const char *sourceLanguage(Language language) {
    switch (language) {
    case Language::Php: return "php";
    case Language::JavaScript: return "js";
    case Language::Html: return "html";
    default: return nullptr;
    }
}

void apply(GtkTextBuffer *buffer, const char *tag, int line, int first, int last) {
    GtkTextIter from, to;
    gtk_text_buffer_get_iter_at_line_offset(buffer, &from, line, first);
    gtk_text_buffer_get_iter_at_line_offset(buffer, &to, line, last);
    gtk_text_buffer_apply_tag_by_name(buffer, tag, &from, &to);
}

int characterCount(const QString &line, int utf16) {
    const auto prefix = line.left(utf16);
    return utf16 - std::count_if(prefix.begin(), prefix.end(), [](QChar c) { return c.isLowSurrogate(); });
}
}

Editor::Editor(QString file, const QString &contents)
    : path(std::move(file)), root_(gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0)),
      view_(gtk_source_view_new()), minimap_(gtk_source_map_new()), gutter_(gtk_drawing_area_new()),
      buffer_(gtk_text_view_get_buffer(GTK_TEXT_VIEW(view_))) {
    g_object_ref_sink(root_);
    gtk_widget_set_hexpand(view_, TRUE);
    gtk_widget_set_vexpand(view_, TRUE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(view_), TRUE);
    gtk_source_buffer_set_highlight_matching_brackets(GTK_SOURCE_BUFFER(buffer_), FALSE);
    gtk_widget_add_css_class(view_, "code-editor");
    gtk_widget_add_css_class(gutter_, "code-gutter");
    auto *extraMenu = g_menu_new();
    auto *formatSection = g_menu_new();
    g_menu_append(formatSection, "Format Code", "win.format-code");
    g_menu_append_section(extraMenu, nullptr, G_MENU_MODEL(formatSection));
    auto *insertMenu = g_menu_new();
    g_menu_append(insertMenu, "Open Window…", "win.insert-open-window");
    g_menu_append_submenu(formatSection, "Insert", G_MENU_MODEL(insertMenu));
    g_object_unref(insertMenu);
    gtk_text_view_set_extra_menu(GTK_TEXT_VIEW(view_), G_MENU_MODEL(extraMenu));
    g_object_unref(formatSection);
    g_object_unref(extraMenu);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(view_), 5);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(view_), 7);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(view_), 7);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view_), GTK_WRAP_NONE);
    gtk_text_buffer_set_enable_undo(buffer_, FALSE);
    gtk_text_buffer_set_text(buffer_, contents.toUtf8().constData(), -1);
    gtk_text_buffer_set_enable_undo(buffer_, TRUE);
    gtk_text_buffer_set_modified(buffer_, FALSE);
    for (const auto *name : {"current", "execution", "comment", "string", "preprocessor",
                             "keyword", "number", "function"})
        gtk_text_buffer_create_tag(buffer_, name, nullptr);
    g_signal_connect(view_, "map", reinterpret_cast<GCallback>(+[](GtkWidget *, gpointer data) {
        auto &editor = *static_cast<Editor *>(data);
        editor.updatePalette();
        editor.queueMergeConflictLayout();
    }), this);
    settings_ = gtk_widget_get_settings(view_);
    for (const auto *signal : {"notify::gtk-theme-name", "notify::gtk-application-prefer-dark-theme"}) {
        g_signal_connect(settings_, signal, reinterpret_cast<GCallback>(+[](GtkSettings *, GParamSpec *, gpointer data) {
            static_cast<Editor *>(data)->updatePalette();
        }), this);
    }
    gtk_widget_set_size_request(gutter_, 48, -1);
    gtk_widget_set_tooltip_text(gutter_, "Click to toggle a breakpoint");
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(gutter_), +[](GtkDrawingArea *, cairo_t *cr, int, int height, gpointer data) {
        static_cast<Editor *>(data)->draw(cr, height);
    }, this, nullptr);
    auto *click = gtk_gesture_click_new();
    g_signal_connect(click, "pressed", reinterpret_cast<GCallback>(+[](GtkGestureClick *, int, double, double y, gpointer data) {
        auto &self = *static_cast<Editor *>(data);
        int bufferY;
        gtk_text_view_window_to_buffer_coords(GTK_TEXT_VIEW(self.view_), GTK_TEXT_WINDOW_WIDGET, 0, y, nullptr, &bufferY);
        GtkTextIter iter;
        int top, height;
        gtk_text_view_get_line_at_y(GTK_TEXT_VIEW(self.view_), &iter, bufferY, &top);
        gtk_text_view_get_line_yrange(GTK_TEXT_VIEW(self.view_), &iter, nullptr, &height);
        if (bufferY >= top && bufferY < top + height) self.toggleBreakpoint(gtk_text_iter_get_line(&iter) + 1);
    }), this);
    gtk_widget_add_controller(gutter_, GTK_EVENT_CONTROLLER(click));
    auto *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), view_);
    mergeOverlay_ = gtk_overlay_new();
    gtk_widget_add_css_class(mergeOverlay_, "workbench-editor-frame");
    gtk_widget_set_hexpand(mergeOverlay_, TRUE);
    gtk_widget_set_vexpand(mergeOverlay_, TRUE);
    gtk_overlay_set_child(GTK_OVERLAY(mergeOverlay_), scroll);
    g_signal_connect(mergeOverlay_, "get-child-position", G_CALLBACK(+[](GtkOverlay *, GtkWidget *child,
        GdkRectangle *allocation, gpointer) -> gboolean {
        const auto *position = static_cast<const GdkRectangle *>(g_object_get_data(G_OBJECT(child), "merge-position"));
        if (!position) return FALSE;
        *allocation = *position;
        return TRUE;
    }), nullptr);
    gtk_box_append(GTK_BOX(root_), gutter_);
    gtk_box_append(GTK_BOX(root_), mergeOverlay_);
    gtk_source_map_set_view(GTK_SOURCE_MAP(minimap_), GTK_SOURCE_VIEW(view_));
    gtk_widget_add_css_class(minimap_, "code-minimap");
    gtk_widget_set_tooltip_text(minimap_, "Click or drag to scroll the editor");
    gtk_accessible_update_property(GTK_ACCESSIBLE(minimap_), GTK_ACCESSIBLE_PROPERTY_LABEL, "Code minimap", -1);
    gtk_box_append(GTK_BOX(root_), minimap_);
    auto *vertical = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
    auto *horizontal = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(scroll));
    g_signal_connect_swapped(vertical, "value-changed",
                             G_CALLBACK(gtk_widget_queue_draw), gutter_);
    for (auto *adjustment : {vertical, horizontal})
        for (const auto *signal : {"changed", "value-changed"})
            g_signal_connect(adjustment, signal, G_CALLBACK(+[](GtkAdjustment *, gpointer data) {
                static_cast<Editor *>(data)->queueMergeConflictLayout();
            }), this);
    g_signal_connect(buffer_, "changed", reinterpret_cast<GCallback>(+[](GtkTextBuffer *, gpointer data) {
        auto &self = *static_cast<Editor *>(data);
        if (self.formatting_) return;
        self.queueMergeConflictRefresh();
        if (languageForPath(self.path) == Language::Cpp) {
            if (self.highlightSource_) g_source_remove(self.highlightSource_);
            self.highlightSource_ = g_timeout_add(65, +[](gpointer editor) -> gboolean {
                auto &self = *static_cast<Editor *>(editor);
                self.highlightSource_ = 0;
                self.highlight();
                return G_SOURCE_REMOVE;
            }, data);
        }
        self.lineHighlights();
        self.scheduleCompletion();
        if (self.onChange) self.onChange();
    }), this);
    g_signal_connect(buffer_, "mark-set", reinterpret_cast<GCallback>(+[](GtkTextBuffer *buffer, GtkTextIter *position, GtkTextMark *mark, gpointer data) {
        auto &self = *static_cast<Editor *>(data);
        if (self.formatting_ || mark != gtk_text_buffer_get_insert(buffer)) return;
        if (!self.suggestions_.isEmpty() && gtk_text_iter_get_offset(position) != self.completionPosition_)
            self.dismissCompletion();
        self.lineHighlights();
        if (self.onChange) self.onChange();
    }), this);
    g_signal_connect(buffer_, "modified-changed", reinterpret_cast<GCallback>(+[](GtkTextBuffer *, gpointer data) {
        auto &self = *static_cast<Editor *>(data);
        if (!self.formatting_ && self.onChange) self.onChange();
    }), this);
    g_signal_connect(view_, "notify::has-focus", reinterpret_cast<GCallback>(+[](GtkWidget *view, GParamSpec *, gpointer data) {
        auto &editor = *static_cast<Editor *>(data);
        if (gtk_widget_has_focus(view)) return;
        if (editor.completion_ && editor.completionSource_)
            editor.completion_->update(editor.path, editor.text());
        editor.dismissCompletion();
    }), this);
    auto *keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed", reinterpret_cast<GCallback>(+[](GtkEventControllerKey *, guint key, guint, GdkModifierType modifiers, gpointer data) -> gboolean {
        auto &self = *static_cast<Editor *>(data);
        if (self.completionKey(key, modifiers)) return TRUE;
        if (modifiers & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SHIFT_MASK)) return FALSE;
        QString insertion;
        if (key == GDK_KEY_Tab) {
            insertion = QString(4 - (self.column() - 1) % 4, ' ');
        } else if (key == GDK_KEY_Return || key == GDK_KEY_KP_Enter) {
            GtkTextIter cursor;
            gtk_text_buffer_get_iter_at_mark(self.buffer_, &cursor, gtk_text_buffer_get_insert(self.buffer_));
            auto start = cursor;
            gtk_text_iter_set_line_offset(&start, 0);
            auto *prefix = gtk_text_buffer_get_text(self.buffer_, &start, &cursor, FALSE);
            const auto before = QString::fromUtf8(prefix);
            g_free(prefix);
            static const QRegularExpression spaces("^\\s*");
            insertion = '\n' + spaces.match(before).captured();
            if (before.trimmed().endsWith('{')) insertion += "    ";
        } else {
            return FALSE;
        }
        gtk_text_buffer_begin_user_action(self.buffer_);
        gtk_text_buffer_delete_selection(self.buffer_, TRUE, TRUE);
        gtk_text_buffer_insert_at_cursor(self.buffer_, insertion.toUtf8().constData(), -1);
        gtk_text_buffer_end_user_action(self.buffer_);
        return TRUE;
    }), this);
    gtk_widget_add_controller(view_, keys);
    goTo(1);
    highlight();
}

Editor::~Editor() {
    auto *scrollable = GTK_SCROLLABLE(view_);
    g_signal_handlers_disconnect_by_data(gtk_scrollable_get_vadjustment(scrollable), this);
    g_signal_handlers_disconnect_by_data(gtk_scrollable_get_hadjustment(scrollable), this);
    if (mergeRefreshSource_) g_source_remove(mergeRefreshSource_);
    if (mergeLayoutSource_) g_source_remove(mergeLayoutSource_);
    g_signal_handlers_disconnect_by_data(view_, this);
    g_signal_handlers_disconnect_by_data(buffer_, this);
    dismissCompletion();
    if (completionPopup_) gtk_widget_unparent(completionPopup_);
    g_signal_handlers_disconnect_by_data(settings_, this);
    if (highlightSource_) g_source_remove(highlightSource_);
    g_object_unref(root_);
}

QString Editor::text() const {
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(buffer_, &start, &end);
    auto *raw = gtk_text_buffer_get_text(buffer_, &start, &end, TRUE);
    auto result = QString::fromUtf8(raw);
    g_free(raw);
    return result;
}

bool Editor::modified() const { return gtk_text_buffer_get_modified(buffer_); }

int Editor::line() const {
    GtkTextIter iter;
    gtk_text_buffer_get_iter_at_mark(buffer_, &iter, gtk_text_buffer_get_insert(buffer_));
    return gtk_text_iter_get_line(&iter) + 1;
}

int Editor::column() const {
    GtkTextIter iter;
    gtk_text_buffer_get_iter_at_mark(buffer_, &iter, gtk_text_buffer_get_insert(buffer_));
    return gtk_text_iter_get_line_offset(&iter) + 1;
}

void Editor::goTo(int line, int column) {
    dismissCompletion();
    GtkTextIter iter;
    if (!gtk_text_buffer_get_iter_at_line(buffer_, &iter, line - 1)) return;
    while (--column > 0 && !gtk_text_iter_ends_line(&iter) && gtk_text_iter_forward_char(&iter)) {}
    gtk_text_buffer_place_cursor(buffer_, &iter);
    gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(view_), gtk_text_buffer_get_insert(buffer_), 0.15, FALSE, 0, 0);
}

void Editor::toggleBreakpoint(int line) {
    GtkTextIter iter;
    if (line < 1 || !gtk_text_buffer_get_iter_at_line(buffer_, &iter, line - 1)) return;
    const auto before = points_.size();
    std::erase_if(points_, [&](GtkTextMark *mark) {
        GtkTextIter location;
        gtk_text_buffer_get_iter_at_mark(buffer_, &location, mark);
        if (gtk_text_iter_get_line(&location) != line - 1) return false;
        gtk_text_buffer_delete_mark(buffer_, mark);
        return true;
    });
    if (before == points_.size()) points_.push_back(gtk_text_buffer_create_mark(buffer_, nullptr, &iter, FALSE));
    gtk_widget_queue_draw(gutter_);
    if (onChange) onChange();
}

QList<int> Editor::breakpoints() const {
    QList<int> result;
    for (auto *mark : points_) {
        GtkTextIter iter;
        gtk_text_buffer_get_iter_at_mark(buffer_, &iter, mark);
        const int number = gtk_text_iter_get_line(&iter) + 1;
        if (!result.contains(number)) result.append(number);
    }
    return result;
}

void Editor::setExecutionLine(int line) {
    if (execution_) gtk_text_buffer_delete_mark(buffer_, execution_);
    execution_ = nullptr;
    GtkTextIter iter;
    if (line > 0 && gtk_text_buffer_get_iter_at_line(buffer_, &iter, line - 1))
        execution_ = gtk_text_buffer_create_mark(buffer_, nullptr, &iter, FALSE);
    lineHighlights();
}

void Editor::lineHighlights() {
    GtkTextIter from, to;
    gtk_text_buffer_get_bounds(buffer_, &from, &to);
    gtk_text_buffer_remove_tag_by_name(buffer_, "current", &from, &to);
    gtk_text_buffer_remove_tag_by_name(buffer_, "execution", &from, &to);
    auto markLine = [&](GtkTextMark *mark, const char *tag) {
        GtkTextIter first;
        gtk_text_buffer_get_iter_at_mark(buffer_, &first, mark);
        gtk_text_iter_set_line_offset(&first, 0);
        auto last = first;
        gtk_text_iter_forward_line(&last);
        gtk_text_buffer_apply_tag_by_name(buffer_, tag, &first, &last);
    };
    markLine(gtk_text_buffer_get_insert(buffer_), "current");
    if (execution_) markLine(execution_, "execution");
    gtk_widget_queue_draw(gutter_);
}

void Editor::setTheme(const QString &theme) {
    theme_ = theme;
    const bool compact = theme == "Workshop 98";
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(view_), compact ? 2 : 5);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(view_), compact ? 4 : 7);
    setLineNumbers(lineNumbers_);
    updatePalette();
}

void Editor::updatePalette() {
    GdkRGBA foreground;
    gtk_widget_get_color(gutter_, &foreground);
    const bool pascalPalette = theme_ == "Pascal";
    const bool workshopPalette = theme_ == "Workshop 98";
    if (pascalPalette) gdk_rgba_parse(&foreground, "#d0f0ff");
    if (workshopPalette) gdk_rgba_parse(&foreground, "#000000");
    const bool dark = 0.2126 * foreground.red + 0.7152 * foreground.green + 0.0722 * foreground.blue > 0.55;
    if (sourceLanguage(languageForPath(path))) {
        auto *manager = gtk_source_style_scheme_manager_get_default();
        auto *scheme = workshopPalette ? workshopStyleScheme() : nullptr;
        if (!scheme) scheme = gtk_source_style_scheme_manager_get_scheme(manager, dark ? "Adwaita-dark" : "Adwaita");
        gtk_source_buffer_set_style_scheme(GTK_SOURCE_BUFFER(buffer_), scheme);
    }
    const auto table = gtk_text_buffer_get_tag_table(buffer_);
    const std::array colors{
        std::array{"comment", "#24643a", "#92cc9a", "#8de6bd", "#008000"},
        std::array{"string", "#a32e35", "#ffadab", "#ffd987", "#a31515"},
        std::array{"preprocessor", "#783681", "#dfa9ec", "#ffb8ef", "#0000ff"},
        std::array{"keyword", "#233ca3", "#a7baff", "#fff272", "#0000ff"},
        std::array{"number", "#7c510d", "#eec987", "#ffbf95", "#000000"},
        std::array{"function", "#136172", "#81cfdf", "#8efaff", "#000000"},
    };
    for (const auto &[name, light, darkColor, pascal, workshop] : colors) {
        const auto *value = workshopPalette ? workshop : pascalPalette ? pascal : dark ? darkColor : light;
        g_object_set(gtk_text_tag_table_lookup(table, name), "foreground", value, nullptr);
    }
    g_object_set(gtk_text_tag_table_lookup(table, "keyword"), "weight",
                 workshopPalette ? PANGO_WEIGHT_NORMAL : PANGO_WEIGHT_BOLD, nullptr);
    foreground.alpha = workshopPalette ? 0.04 : 0.08;
    g_object_set(gtk_text_tag_table_lookup(table, "current"), "paragraph-background-rgba", &foreground, nullptr);
    GdkRGBA execution{0.95f, 0.64f, 0.15f, 0.25f};
    g_object_set(gtk_text_tag_table_lookup(table, "execution"), "paragraph-background-rgba", &execution, nullptr);
    gtk_widget_queue_draw(gutter_);
}

void Editor::draw(cairo_t *cr, int height) {
    const int width = gtk_widget_get_width(gutter_);
    GdkRGBA foreground;
    gtk_widget_get_color(gutter_, &foreground);
    cairo_set_source_rgba(cr, foreground.red, foreground.green, foreground.blue, 0.18);
    cairo_rectangle(cr, width - 1, 0, 1, height);
    cairo_fill(cr);
    cairo_select_font_face(cr, "monospace", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    auto *view = GTK_TEXT_VIEW(view_);
    int baseY;
    gtk_text_view_window_to_buffer_coords(view, GTK_TEXT_WINDOW_WIDGET, 0, 0, nullptr, &baseY);
    GtkTextIter iter;
    gtk_text_view_get_line_at_y(view, &iter, baseY, nullptr);
    const auto stops = breakpoints();
    int executionLine = 0;
    if (execution_) {
        GtkTextIter position;
        gtk_text_buffer_get_iter_at_mark(buffer_, &position, execution_);
        executionLine = gtk_text_iter_get_line(&position) + 1;
    }
    do {
        int y, rowHeight;
        gtk_text_view_get_line_yrange(view, &iter, &y, &rowHeight);
        if (y - baseY >= height) break;
        if (mergeConflictMode_) {
            GdkRectangle text;
            gtk_text_view_get_iter_location(view, &iter, &text);
            y = text.y;
            rowHeight = text.height;
        }
        y -= baseY;
        const int n = gtk_text_iter_get_line(&iter) + 1;
        if (lineNumbers_) {
            cairo_set_font_size(cr, std::clamp(rowHeight * 0.63, 9.0, 22.0));
            const auto label = QByteArray::number(n);
            cairo_text_extents_t size;
            cairo_text_extents(cr, label.constData(), &size);
            cairo_set_source_rgba(cr, foreground.red, foreground.green, foreground.blue, 0.75);
            cairo_move_to(cr, width - 7 - size.x_advance, y + rowHeight / 2.0 + 4);
            cairo_show_text(cr, label.constData());
        }
        const double cy = y + rowHeight / 2.0;
        if (stops.contains(n)) {
            cairo_set_source_rgb(cr, .70, .17, .20);
            cairo_arc(cr, 9, cy, 4.5, 0, 6.28319);
            cairo_fill(cr);
        }
        if (executionLine == n) {
            cairo_set_source_rgb(cr, .94, .63, .12);
            cairo_move_to(cr, 4, cy - 4);
            cairo_line_to(cr, 14, cy);
            cairo_line_to(cr, 4, cy + 4);
            cairo_close_path(cr);
            cairo_fill(cr);
        }
        if (gtk_text_iter_is_end(&iter)) break;
        gtk_text_iter_forward_line(&iter);
    } while (gtk_text_iter_starts_line(&iter));
}

void Editor::setLineNumbers(bool show) {
    lineNumbers_ = show;
    gtk_widget_set_size_request(gutter_, show ? (theme_ == "Workshop 98" ? 36 : 48) : 20, -1);
    gtk_widget_queue_draw(gutter_);
}

void Editor::setMinimapVisible(bool show) {
    gtk_widget_set_visible(minimap_, show);
}

void Editor::applyFormatting(const QList<Replacement> &edits) {
    if (edits.isEmpty()) return;
    dismissCompletion();
    formatting_ = true;
    gtk_text_buffer_begin_user_action(buffer_);
    for (auto edit = edits.crbegin(); edit != edits.crend(); ++edit) {
        GtkTextIter first, last;
        gtk_text_buffer_get_iter_at_offset(buffer_, &first, edit->start);
        gtk_text_buffer_get_iter_at_offset(buffer_, &last, edit->end);
        gtk_text_buffer_delete(buffer_, &first, &last);
        const auto bytes = edit->text.toUtf8();
        gtk_text_buffer_insert(buffer_, &first, bytes.constData(), bytes.size());
    }
    gtk_text_buffer_end_user_action(buffer_);
    formatting_ = false;
    queueMergeConflictRefresh();
    lineHighlights();
    if (highlightSource_) {
        g_source_remove(highlightSource_);
        highlightSource_ = 0;
    }
    highlight();
    if (completion_) completion_->update(path, text());
    if (onChange) onChange();
}

void Editor::setHighlighting(bool enabled) {
    highlighting_ = enabled;
    highlight();
    updatePalette();
}

void Editor::highlight() {
    const char *tags[] = {"comment", "string", "preprocessor", "keyword", "number", "function"};
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(buffer_, &start, &end);
    for (auto tag : tags) gtk_text_buffer_remove_tag_by_name(buffer_, tag, &start, &end);
    const auto language = languageForPath(path);
    const auto *id = sourceLanguage(language);
    auto *source = GTK_SOURCE_BUFFER(buffer_);
    auto *definition = id ? gtk_source_language_manager_get_language(gtk_source_language_manager_get_default(), id) : nullptr;
    gtk_source_buffer_set_language(source, definition);
    gtk_source_buffer_set_highlight_syntax(source, highlighting_ && definition);
    if (!definition) gtk_source_buffer_set_style_scheme(source, nullptr);
    if (!highlighting_ || language != Language::Cpp) return;

    static const QRegularExpression tokens(QStringLiteral(
        R"cpp((//.*|/\*)|(R"([^\s()\\]{0,16})\(|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*')|(^\s*#\s*\w+)|\b(alignas|alignof|auto|bool|break|case|catch|char|char8_t|char16_t|char32_t|class|concept|const|consteval|constexpr|constinit|const_cast|continue|co_await|co_return|co_yield|decltype|default|delete|do|double|dynamic_cast|else|enum|explicit|export|extern|false|float|for|friend|goto|if|inline|int|long|mutable|namespace|new|noexcept|nullptr|operator|private|protected|public|register|reinterpret_cast|requires|return|short|signed|sizeof|static|static_assert|static_cast|struct|switch|template|this|thread_local|throw|true|try|typedef|typeid|typename|union|unsigned|using|virtual|void|volatile|wchar_t|while)\b|\b(0[xX][\da-fA-F']+|0[bB][01']+|\d[\d']*(?:\.\d[\d']*)?(?:[eE][+-]?\d+)?)[uUlLfF]*\b|\b([A-Za-z_]\w*)(?=\s*\())cpp"));
    const int groups[] = {1, 2, 4, 5, 6, 7};
    const auto lines = text().split('\n');
    QString ending;
    for (int lineNumber = 0; lineNumber < lines.size(); ++lineNumber) {
        const auto &line = lines[lineNumber];
        const auto color = [&](const char *tag, int from, int to) {
            apply(buffer_, tag, lineNumber, characterCount(line, from), characterCount(line, to));
        };
        int offset = 0;
        while (offset < line.size()) {
            if (!ending.isEmpty()) {
                const int endAt = line.indexOf(ending, offset);
                const int until = endAt < 0 ? line.size() : endAt + ending.size();
                color(ending == "*/" ? "comment" : "string", offset, until);
                offset = until;
                if (endAt < 0) break;
                ending.clear();
            }
            const auto match = tokens.match(line, offset);
            if (!match.hasMatch()) break;
            for (int i = 0; i < 6; ++i) {
                if (match.capturedStart(groups[i]) >= 0) {
                    color(tags[i], match.capturedStart(), match.capturedEnd());
                    break;
                }
            }
            const auto token = match.captured();
            if (token == "/*") ending = "*/";
            if (token.startsWith("R\"")) ending = ")" + match.captured(3) + "\"";
            offset = match.capturedEnd();
        }
    }
}
