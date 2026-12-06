#include "widgets.h"

namespace widgets {
GtkWidget *label(const QString &text, const char *style) {
    auto *widget = gtk_label_new(text.toUtf8().constData());
    gtk_label_set_xalign(GTK_LABEL(widget), 0);
    if (style) gtk_widget_add_css_class(widget, style);
    return widget;
}

void setText(GtkWidget *widget, const QString &text) {
    gtk_label_set_text(GTK_LABEL(widget), text.toUtf8().constData());
}

GtkWidget *box(GtkOrientation orientation, int spacing) {
    return gtk_box_new(orientation, spacing);
}

void append(GtkWidget *parent, GtkWidget *child) { gtk_box_append(GTK_BOX(parent), child); }

GtkWidget *scroll(GtkWidget *child) {
    auto *frame = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(frame, TRUE);
    gtk_widget_set_hexpand(frame, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(frame), child);
    return frame;
}

void margins(GtkWidget *widget, int amount) {
    gtk_widget_set_margin_top(widget, amount);
    gtk_widget_set_margin_bottom(widget, amount);
    gtk_widget_set_margin_start(widget, amount);
    gtk_widget_set_margin_end(widget, amount);
}

void click(GtkWidget *button, std::function<void()> callback) {
    g_signal_connect_data(button, "clicked", reinterpret_cast<GCallback>(+[](GtkButton *, gpointer data) {
        auto function = *static_cast<std::function<void()> *>(data);
        function();
    }), new std::function<void()>(std::move(callback)),
    +[](gpointer data, GClosure *) { delete static_cast<std::function<void()> *>(data); }, G_CONNECT_DEFAULT);
}

GtkWidget *button(const char *text, std::function<void()> callback) {
    auto *widget = gtk_button_new_with_label(text);
    click(widget, std::move(callback));
    return widget;
}

void modal(GtkWindow *parent, const char *title, GtkWidget *content,
           std::initializer_list<std::pair<const char *, int>> actions,
           std::function<void(int)> respond, int width) {
    auto *dialog = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(dialog, title);
    gtk_window_set_transient_for(dialog, parent);
    gtk_window_set_modal(dialog, TRUE);
    gtk_window_set_destroy_with_parent(dialog, TRUE);
    gtk_window_set_resizable(dialog, FALSE);
    if (width > 0) gtk_window_set_default_size(dialog, width, -1);
    auto *root = box(GTK_ORIENTATION_VERTICAL, 12);
    margins(root, 12);
    append(root, content);
    gtk_window_set_child(dialog, root);
    auto *buttons = box(GTK_ORIENTATION_HORIZONTAL, 5);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    append(root, buttons);
    for (const auto &[caption, response] : actions) {
        auto *item = gtk_button_new_with_mnemonic(caption);
        click(item, [dialog, response, respond] {
            g_object_ref(dialog);
            gtk_widget_set_visible(GTK_WIDGET(dialog), FALSE);
            respond(response);
            gtk_window_destroy(dialog);
            g_object_unref(dialog);
        });
        append(buttons, item);
        if (response == GTK_RESPONSE_ACCEPT) gtk_window_set_default_widget(dialog, item);
    }
    gtk_window_present(dialog);
}

void promptEntry(GtkWindow *parent, const char *title, const char *caption, const QString &initial,
                 std::function<void(QString)> callback) {
    auto *form = box(GTK_ORIENTATION_VERTICAL, 7);
    append(form, label(caption));
    auto *entry = gtk_entry_new();
    gtk_widget_set_size_request(entry, 290, -1);
    gtk_editable_set_text(GTK_EDITABLE(entry), initial.toUtf8().constData());
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    append(form, entry);
    modal(parent, title, form, {{"_Cancel", GTK_RESPONSE_CANCEL}, {"_OK", GTK_RESPONSE_ACCEPT}},
        [entry, callback = std::move(callback)](int response) {
            if (response != GTK_RESPONSE_ACCEPT) return;
            const auto text = QString::fromUtf8(gtk_editable_get_text(GTK_EDITABLE(entry)));
            if (!text.isEmpty()) callback(text);
        });
    gtk_widget_grab_focus(entry);
}

}
