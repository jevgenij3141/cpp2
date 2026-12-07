#include "editor.h"
#include "widgets.h"

#include <QRegularExpression>

namespace {
struct Conflict {
    int first, currentEnd, separator, last;
};

QList<Conflict> conflictsIn(const QString &text) {
    static const QRegularExpression markers(R"((?m)^(<{3,}|\|{3,}|={3,}|>{3,})(?:[ \t][^\n]*)?$)");
    QList<Conflict> conflicts;
    Conflict pending{-1, -1, -1, -1};
    qsizetype width = 0, previous = 0;
    int line = 0;
    auto matches = markers.globalMatch(text);
    while (matches.hasNext()) {
        const auto match = matches.next();
        const auto offset = match.capturedStart();
        line += int(QStringView(text).mid(previous, offset - previous).count('\n'));
        previous = offset;
        const auto marker = match.capturedView(1);
        const auto type = marker.front();
        if (type == '<') {
            pending = {line, -1, -1, -1};
            width = marker.size();
        } else if (pending.first >= 0 && marker.size() == width) {
            if (type == '|' && pending.currentEnd < 0) pending.currentEnd = line;
            if (type == '=' && pending.separator < 0) {
                if (pending.currentEnd < 0) pending.currentEnd = line;
                pending.separator = line;
            }
            if (type == '>' && pending.separator >= 0) {
                pending.last = line;
                conflicts.append(pending);
                pending.first = -1;
            }
        }
    }
    return conflicts;
}

GtkTextIter atLine(GtkTextBuffer *buffer, int line) {
    GtkTextIter iter;
    gtk_text_buffer_get_iter_at_line(buffer, &iter, line);
    return iter;
}
}

int Editor::firstMergeConflictLine(const QString &text) {
    const auto conflicts = conflictsIn(text);
    return conflicts.isEmpty() ? 0 : conflicts.front().first + 1;
}

void Editor::setMergeConflictMode(bool enabled) {
    if (mergeConflictMode_ == enabled) return;
    mergeConflictMode_ = enabled;
    rebuildMergeConflictActions();
}

void Editor::queueMergeConflictRefresh() {
    if (!mergeConflictMode_ || mergeRefreshSource_) return;
    mergeRefreshSource_ = g_idle_add(+[](gpointer data) -> gboolean {
        auto &editor = *static_cast<Editor *>(data);
        editor.mergeRefreshSource_ = 0;
        editor.rebuildMergeConflictActions();
        return G_SOURCE_REMOVE;
    }, this);
}

void Editor::rebuildMergeConflictActions() {
    if (mergeRefreshSource_) {
        g_source_remove(mergeRefreshSource_);
        mergeRefreshSource_ = 0;
    }
    auto *overlay = GTK_OVERLAY(mergeOverlay_);
    for (const auto &actions : mergeConflictActions_) gtk_overlay_remove_overlay(overlay, actions.row);
    mergeConflictActions_.clear();
    auto *tags = gtk_text_buffer_get_tag_table(buffer_);
    auto *spacing = gtk_text_tag_table_lookup(tags, "merge-conflict-actions");
    auto *current = gtk_text_tag_table_lookup(tags, "merge-conflict-current");
    auto *incoming = gtk_text_tag_table_lookup(tags, "merge-conflict-incoming");
    if (spacing) {
        GtkTextIter first, last;
        gtk_text_buffer_get_bounds(buffer_, &first, &last);
        for (auto *tag : {spacing, current, incoming}) gtk_text_buffer_remove_tag(buffer_, tag, &first, &last);
    }
    if (!mergeConflictMode_) return;
    const auto conflicts = conflictsIn(text());
    if (conflicts.isEmpty()) return;
    if (!spacing) {
        spacing = gtk_text_buffer_create_tag(buffer_, "merge-conflict-actions", nullptr);
        const GdkRGBA green{0.20f, 0.60f, 0.37f, 0.18f}, red{0.84f, 0.22f, 0.30f, 0.15f};
        current = gtk_text_buffer_create_tag(buffer_, "merge-conflict-current", "paragraph-background-rgba", &green, nullptr);
        incoming = gtk_text_buffer_create_tag(buffer_, "merge-conflict-incoming", "paragraph-background-rgba", &red, nullptr);
    }
    for (const auto &conflict : conflicts) {
        auto *row = widgets::box(GTK_ORIENTATION_HORIZONTAL, 4);
        const auto addChoice = [&](const char *label, const char *style, bool takeIncoming) {
            auto *choice = widgets::button(label, [this, line = conflict.first, takeIncoming] {
                acceptMergeConflict(line, takeIncoming);
            });
            gtk_widget_add_css_class(choice, "merge-choice");
            gtk_widget_add_css_class(choice, style);
            widgets::append(row, choice);
        };
        addChoice("Keep Current", "merge-current", false);
        addChoice("Accept Incoming", "merge-incoming", true);
        auto *position = new GdkRectangle{};
        g_object_set_data_full(G_OBJECT(row), "merge-position", position,
                               +[](gpointer data) { delete static_cast<GdkRectangle *>(data); });
        gtk_overlay_add_overlay(overlay, row);
        gtk_overlay_set_clip_overlay(overlay, row, TRUE);
        gtk_widget_measure(row, GTK_ORIENTATION_HORIZONTAL, -1, nullptr, &position->width, nullptr, nullptr);
        gtk_widget_measure(row, GTK_ORIENTATION_VERTICAL, position->width, nullptr, &position->height, nullptr, nullptr);
        mergeConflictActions_.push_back({row, position, conflict.first});

        const auto first = atLine(buffer_, conflict.first);
        const auto next = atLine(buffer_, conflict.first + 1);
        const auto currentEnd = atLine(buffer_, conflict.currentEnd);
        const auto incomingStart = atLine(buffer_, conflict.separator + 1);
        auto end = atLine(buffer_, conflict.last);
        gtk_text_iter_forward_line(&end);
        g_object_set(spacing, "pixels-above-lines", position->height + 4, nullptr);
        gtk_text_buffer_apply_tag(buffer_, spacing, &first, &next);
        gtk_text_buffer_apply_tag(buffer_, current, &first, &currentEnd);
        gtk_text_buffer_apply_tag(buffer_, incoming, &incomingStart, &end);
    }
    queueMergeConflictLayout();
}

void Editor::queueMergeConflictLayout() {
    if (mergeConflictActions_.empty() || mergeLayoutSource_) return;
    mergeLayoutSource_ = g_idle_add(+[](gpointer data) -> gboolean {
        auto &editor = *static_cast<Editor *>(data);
        editor.mergeLayoutSource_ = 0;
        editor.positionMergeConflictActions();
        return G_SOURCE_REMOVE;
    }, this);
}

void Editor::positionMergeConflictActions() {
    if (mergeRefreshSource_ || !gtk_widget_get_mapped(view_)) return;
    auto *view = GTK_TEXT_VIEW(view_);
    const graphene_point_t topLeft{0, 0};
    graphene_point_t origin;
    if (!gtk_widget_compute_point(view_, mergeOverlay_, &topLeft, &origin)) return;
    bool moved = false;
    for (auto &actions : mergeConflictActions_) {
        const auto iter = atLine(buffer_, actions.line);
        GdkRectangle text;
        gtk_text_view_get_iter_location(view, &iter, &text);
        int x, y;
        gtk_text_view_buffer_to_window_coords(view, GTK_TEXT_WINDOW_WIDGET,
            gtk_text_view_get_left_margin(view), text.y, &x, &y);
        x += int(origin.x);
        y += int(origin.y) - actions.position->height - 2;
        if (actions.position->x == x && actions.position->y == y) continue;
        actions.position->x = x;
        actions.position->y = y;
        moved = true;
    }
    if (moved) gtk_widget_queue_allocate(mergeOverlay_);
}

void Editor::acceptMergeConflict(int firstLine, bool takeIncoming) {
    if (!mergeConflictMode_ || mergeRefreshSource_) return;
    const auto conflicts = conflictsIn(text());
    for (const auto &conflict : conflicts) {
        if (conflict.first != firstLine) continue;
        const auto first = atLine(buffer_, conflict.first);
        auto last = atLine(buffer_, conflict.last);
        gtk_text_iter_forward_line(&last);
        const auto choiceFirst = atLine(buffer_, (takeIncoming ? conflict.separator : conflict.first) + 1);
        const auto choiceLast = atLine(buffer_, takeIncoming ? conflict.last : conflict.currentEnd);
        auto *raw = gtk_text_buffer_get_text(buffer_, &choiceFirst, &choiceLast, FALSE);
        const auto choice = QString::fromUtf8(raw);
        g_free(raw);
        applyFormatting({{gtk_text_iter_get_offset(&first), gtk_text_iter_get_offset(&last), choice}});
        gtk_widget_grab_focus(view_);
        goTo(qMin(firstLine + 1, gtk_text_buffer_get_line_count(buffer_)));
        return;
    }
}
