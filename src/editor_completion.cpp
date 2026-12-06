#include "editor.h"
#include "widgets.h"

namespace {
QString between(GtkTextBuffer *buffer, const GtkTextIter &start, const GtkTextIter &end) {
    auto *value = gtk_text_buffer_get_text(buffer, &start, &end, TRUE);
    const auto result = QString::fromUtf8(value);
    g_free(value);
    return result;
}

GtkTextIter caret(GtkTextBuffer *buffer) {
    GtkTextIter iter;
    gtk_text_buffer_get_iter_at_mark(buffer, &iter, gtk_text_buffer_get_insert(buffer));
    return iter;
}

bool atUtf16(GtkTextBuffer *buffer, int line, int position, GtkTextIter &iter) {
    if (position < 0 || !gtk_text_buffer_get_iter_at_line(buffer, &iter, line)) return false;
    for (int i = 0; i < position;) {
        if (gtk_text_iter_ends_line(&iter)) return false;
        i += gtk_text_iter_get_char(&iter) > 0xffff ? 2 : 1;
        if (i > position) return false;
        gtk_text_iter_forward_char(&iter);
    }
    return true;
}

bool identifier(gunichar character) { return character == '_' || g_unichar_isalnum(character); }
}

void Editor::setCompletion(Completion *completion) {
    if (completion_ == completion) return;
    dismissCompletion();
    completion_ = completion;
}

void Editor::complete() { requestCompletion(true); }

void Editor::createCompletionPopup() {
    completionPopup_ = gtk_popover_new();
    gtk_popover_set_autohide(GTK_POPOVER(completionPopup_), FALSE);
    gtk_popover_set_has_arrow(GTK_POPOVER(completionPopup_), FALSE);
    gtk_popover_set_position(GTK_POPOVER(completionPopup_), GTK_POS_BOTTOM);
    gtk_widget_add_css_class(completionPopup_, "workbench-completion");
    gtk_widget_set_parent(completionPopup_, view_);

    completionList_ = gtk_list_box_new();
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(completionList_), TRUE);
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(completionList_), GTK_SELECTION_SINGLE);
    completionScroll_ = widgets::scroll(completionList_);
    auto *scroll = GTK_SCROLLED_WINDOW(completionScroll_);
    gtk_scrolled_window_set_policy(scroll, GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(completionScroll_, 350, -1);
    gtk_scrolled_window_set_propagate_natural_width(scroll, TRUE);
    gtk_scrolled_window_set_max_content_width(scroll, 580);
    gtk_scrolled_window_set_max_content_height(scroll, 227);
    gtk_scrolled_window_set_propagate_natural_height(scroll, TRUE);
    gtk_popover_set_child(GTK_POPOVER(completionPopup_), completionScroll_);
    g_signal_connect(completionList_, "row-activated", reinterpret_cast<GCallback>(+[](GtkListBox *, GtkListBoxRow *row, gpointer data) {
        static_cast<Editor *>(data)->applyCompletion(gtk_list_box_row_get_index(row));
    }), this);
}

void Editor::dismissCompletion() {
    ++completionRevision_;
    if (completionSource_) {
        g_source_remove(completionSource_);
        completionSource_ = 0;
    }
    if (completionPopup_) gtk_popover_popdown(GTK_POPOVER(completionPopup_));
    suggestions_.clear();
}

void Editor::scheduleCompletion() {
    dismissCompletion();
    if (!completion_ || applyingCompletion_ || !gtk_widget_has_focus(view_)) return;
    completionSource_ = g_timeout_add(170, +[](gpointer data) -> gboolean {
        auto &editor = *static_cast<Editor *>(data);
        editor.completionSource_ = 0;
        editor.requestCompletion(false);
        return G_SOURCE_REMOVE;
    }, this);
}

void Editor::requestCompletion(bool manual) {
    dismissCompletion();
    if (!completion_ || !gtk_widget_has_focus(view_) || gtk_text_buffer_get_has_selection(buffer_)) return;
    completion_->update(path, text());
    const auto end = caret(buffer_);
    auto start = end;
    gtk_text_iter_set_line_offset(&start, 0);
    const auto prefix = between(buffer_, start, end);
    if (!manual) {
        qsizetype word = prefix.size();
        while (word > 0 && (prefix.at(word - 1).isLetterOrNumber() || prefix.at(word - 1) == '_')) --word;
        const auto before = QStringView(prefix).first(word);
        const bool member = before.endsWith('.') || before.endsWith(u"->") || before.endsWith(u"::");
        if (!member && (prefix.size() - word < 2 || prefix.at(word).isDigit())) return;
    }
    const int position = gtk_text_iter_get_offset(&end);
    const auto revision = completionRevision_;
    const std::weak_ptr<int> lifetime = completionLifetime_;
    completion_->request(path, gtk_text_iter_get_line(&end), prefix.size(),
        [this, lifetime, revision, position](QList<CompletionItem> items) {
            if (lifetime.expired() || revision != completionRevision_ || !gtk_widget_has_focus(view_)) return;
            const auto iter = caret(buffer_);
            if (gtk_text_iter_get_offset(&iter) != position || gtk_text_buffer_get_has_selection(buffer_)) return;
            if (!items.isEmpty()) showCompletion(std::move(items));
        });
}

void Editor::showCompletion(QList<CompletionItem> items) {
    if (!completionPopup_) createCompletionPopup();
    suggestions_ = std::move(items);
    while (auto *child = gtk_widget_get_first_child(completionList_))
        gtk_list_box_remove(GTK_LIST_BOX(completionList_), child);
    for (const auto &item : suggestions_) {
        auto *row = gtk_list_box_row_new();
        gtk_widget_set_focusable(row, FALSE);
        auto *content = widgets::box(GTK_ORIENTATION_HORIZONTAL, 12);
        widgets::margins(content, 4);
        auto *name = widgets::label(item.label);
        gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
        gtk_widget_set_hexpand(name, TRUE);
        widgets::append(content, name);
        if (!item.detail.isEmpty()) {
            auto *detail = widgets::label(item.detail, "dim-label");
            gtk_label_set_ellipsize(GTK_LABEL(detail), PANGO_ELLIPSIZE_END);
            gtk_label_set_max_width_chars(GTK_LABEL(detail), 32);
            widgets::append(content, detail);
        }
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), content);
        gtk_list_box_append(GTK_LIST_BOX(completionList_), row);
    }
    gtk_list_box_select_row(GTK_LIST_BOX(completionList_), gtk_list_box_get_row_at_index(GTK_LIST_BOX(completionList_), 0));
    auto *view = GTK_TEXT_VIEW(view_);
    const auto iter = caret(buffer_);
    completionPosition_ = gtk_text_iter_get_offset(&iter);
    GdkRectangle location;
    gtk_text_view_get_iter_location(view, &iter, &location);
    gtk_text_view_buffer_to_window_coords(view, GTK_TEXT_WINDOW_WIDGET,
        location.x, location.y, &location.x, &location.y);
    gtk_popover_set_pointing_to(GTK_POPOVER(completionPopup_), &location);
    gtk_popover_popup(GTK_POPOVER(completionPopup_));
}

bool Editor::completionKey(guint key, GdkModifierType modifiers) {
    if (suggestions_.isEmpty()) return false;
    if (modifiers & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SHIFT_MASK)) {
        dismissCompletion();
        return false;
    }
    auto *list = GTK_LIST_BOX(completionList_);
    auto *selected = gtk_list_box_get_selected_row(list);
    const int index = selected ? gtk_list_box_row_get_index(selected) : 0;
    switch (key) {
    case GDK_KEY_Escape: dismissCompletion(); return true;
    case GDK_KEY_Tab:
    case GDK_KEY_Return:
    case GDK_KEY_KP_Enter: applyCompletion(index); return true;
    case GDK_KEY_Up:
    case GDK_KEY_Down: {
        const int next = qBound(0, index + (key == GDK_KEY_Up ? -1 : 1), static_cast<int>(suggestions_.size()) - 1);
        auto *row = gtk_list_box_get_row_at_index(list, next);
        gtk_list_box_select_row(list, row);
        graphene_rect_t bounds;
        if (gtk_widget_compute_bounds(GTK_WIDGET(row), completionList_, &bounds)) {
            auto *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(completionScroll_));
            gtk_adjustment_clamp_page(adjustment, bounds.origin.y, bounds.origin.y + bounds.size.height);
        }
        return true;
    }
    default:
        dismissCompletion();
        return false;
    }
}

void Editor::applyCompletion(int index) {
    if (index < 0 || index >= suggestions_.size()) return;
    const auto item = suggestions_.at(index);
    const auto cursor = caret(buffer_);
    auto from = cursor;
    auto to = cursor;
    if (item.line != gtk_text_iter_get_line(&cursor) ||
        !atUtf16(buffer_, item.line, item.start, from) ||
        !atUtf16(buffer_, item.line, item.end, to) ||
        gtk_text_iter_compare(&from, &cursor) > 0 || gtk_text_iter_compare(&to, &cursor) < 0) {
        from = to = cursor;
        while (!gtk_text_iter_starts_line(&from)) {
            auto previous = from;
            gtk_text_iter_backward_char(&previous);
            if (!identifier(gtk_text_iter_get_char(&previous))) break;
            from = previous;
        }
        while (!gtk_text_iter_ends_line(&to) && identifier(gtk_text_iter_get_char(&to)))
            gtk_text_iter_forward_char(&to);
    }
    dismissCompletion();
    applyingCompletion_ = true;
    gtk_text_buffer_begin_user_action(buffer_);
    gtk_text_buffer_delete(buffer_, &from, &to);
    gtk_text_buffer_insert(buffer_, &from, item.insertion.toUtf8().constData(), -1);
    gtk_text_buffer_place_cursor(buffer_, &from);
    gtk_text_buffer_end_user_action(buffer_);
    applyingCompletion_ = false;
    gtk_widget_grab_focus(view_);
}
