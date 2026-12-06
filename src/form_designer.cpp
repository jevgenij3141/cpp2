#include "form_designer.h"
#include "widgets.h"

#include <QRegularExpression>
#include <algorithm>
#include <cmath>

using namespace widgets;

namespace {
GtkWidget *spin(int min, int max) {
    return gtk_spin_button_new_with_range(min, max, 1);
}
int value(GtkWidget *spin) {
    gtk_spin_button_update(GTK_SPIN_BUTTON(spin));
    return gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(spin));
}
void setSpin(GtkWidget *spin, int value) { gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), value); }
QString readEntry(GtkWidget *entry) { return QString::fromUtf8(gtk_editable_get_text(GTK_EDITABLE(entry))); }
void writeEntry(GtkWidget *entry, const QString &text) {
    gtk_editable_set_text(GTK_EDITABLE(entry), text.toUtf8().constData());
}
void field(GtkWidget *container, const char *name, GtkWidget *value) {
    append(container, label(name, "dim-label"));
    append(container, value);
}
GtkWidget *pair(const char *first, GtkWidget *one, const char *second, GtkWidget *two) {
    auto *row = box(GTK_ORIENTATION_HORIZONTAL, 6);
    auto *a = box(GTK_ORIENTATION_VERTICAL, 3);
    auto *b = box(GTK_ORIENTATION_VERTICAL, 3);
    gtk_widget_set_hexpand(a, TRUE);
    gtk_widget_set_hexpand(b, TRUE);
    field(a, first, one);
    field(b, second, two);
    append(row, a);
    append(row, b);
    return row;
}
}

FormDesigner::FormDesigner(QString path, forms::Document form, std::function<void(const QString &)> report)
    : notify(std::move(report)), path_(std::move(path)), form_(std::move(form)) {
    root_ = box(GTK_ORIENTATION_VERTICAL, 0);
    g_object_ref_sink(root_);
    gtk_widget_add_css_class(root_, "form-designer");
    auto *toolbar = box(GTK_ORIENTATION_HORIZONTAL, 4);
    margins(toolbar, 5);
    append(toolbar, button("Save Form", [this] { if (onSave) onSave(); }));
    append(toolbar, button("Preview", [this] { showPreview(); }));
    append(toolbar, button("Run Form", [this] { if (onRun) onRun(); }));
    append(toolbar, button("Export…", [this] { if (onExport) onExport(); }));
    append(toolbar, gtk_separator_new(GTK_ORIENTATION_VERTICAL));
    undoButton_ = button("Undo", [this] { undo(); });
    redoButton_ = button("Redo", [this] { redo(); });
    append(toolbar, undoButton_);
    append(toolbar, redoButton_);
    snap_ = gtk_check_button_new_with_label("Snap 8");
    append(toolbar, snap_);
    append(root_, toolbar);
    append(root_, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));

    auto *split = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_paned_set_resize_end_child(GTK_PANED(split), FALSE);
    gtk_paned_set_shrink_end_child(GTK_PANED(split), FALSE);
    gtk_widget_set_vexpand(split, TRUE);
    append(root_, split);

    canvas_ = gtk_overlay_new();
    margins(canvas_, 14);
    gtk_widget_set_halign(canvas_, GTK_ALIGN_START);
    gtk_widget_set_valign(canvas_, GTK_ALIGN_START);
    gtk_widget_add_css_class(canvas_, "form-canvas");
    auto *grid = gtk_drawing_area_new();
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(grid), +[](GtkDrawingArea *widget, cairo_t *cr, int w, int h, gpointer) {
        GdkRGBA foreground;
        gtk_widget_get_color(GTK_WIDGET(widget), &foreground);
        cairo_set_source_rgba(cr, foreground.red, foreground.green, foreground.blue, 0.21);
        for (int y = 8; y < h; y += 16) {
            for (int x = 8; x < w; x += 16) cairo_rectangle(cr, x, y, 1, 1);
        }
        cairo_fill(cr);
    }, nullptr, nullptr);
    gtk_overlay_set_child(GTK_OVERLAY(canvas_), grid);
    fixed_ = gtk_fixed_new();
    gtk_widget_set_halign(fixed_, GTK_ALIGN_FILL);
    gtk_widget_set_valign(fixed_, GTK_ALIGN_FILL);
    gtk_overlay_add_overlay(GTK_OVERLAY(canvas_), fixed_);

    gtk_widget_set_focusable(fixed_, TRUE);
    auto *shortcuts = GTK_SHORTCUT_CONTROLLER(gtk_shortcut_controller_new());
    for (const auto &[key, action] : {std::pair{GDK_KEY_c, "win.copy"}, std::pair{GDK_KEY_v, "win.paste"}}) {
        gtk_shortcut_controller_add_shortcut(shortcuts,
            gtk_shortcut_new(gtk_keyval_trigger_new(static_cast<guint>(key), GDK_CONTROL_MASK),
                             gtk_named_action_new(action)));
    }
    gtk_widget_add_controller(fixed_, GTK_EVENT_CONTROLLER(shortcuts));
    auto *emptyClick = gtk_gesture_click_new();
    g_signal_connect(emptyClick, "pressed", reinterpret_cast<GCallback>(+[](GtkGestureClick *, int, double x, double y, gpointer data) {
        auto &self = *static_cast<FormDesigner *>(data);
        self.focusCanvas();
        auto *picked = gtk_widget_pick(self.fixed_, x, y, GTK_PICK_DEFAULT);
        if (!picked || picked == self.fixed_) self.select({});
    }), this);
    gtk_widget_add_controller(fixed_, GTK_EVENT_CONTROLLER(emptyClick));

    auto *drag = gtk_gesture_drag_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(drag), 0);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(drag), GTK_PHASE_CAPTURE);
    g_signal_connect(drag, "drag-begin", reinterpret_cast<GCallback>(+[](GtkGestureDrag *gesture, double x, double y, gpointer data) {
        auto &self = *static_cast<FormDesigner *>(data);
        self.drag_ = {};
        const auto button = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture));
        if (button != GDK_BUTTON_PRIMARY && button != GDK_BUTTON_SECONDARY) return;
        auto *hit = gtk_widget_pick(self.fixed_, x, y, GTK_PICK_DEFAULT);
        while (hit && hit != self.fixed_) {
            if (const auto *id = static_cast<const char *>(g_object_get_data(G_OBJECT(hit), "form-id"))) {
                self.focusCanvas();
                self.select(QString::fromUtf8(id));
                if (const auto *item = self.selected()) {
                    self.drag_ = {item->id, item->x, item->y, item->width, item->height,
                        x >= item->x + gtk_widget_get_width(hit) - 13 &&
                        y >= item->y + gtk_widget_get_height(hit) - 13, false};
                }
                break;
            }
            hit = gtk_widget_get_parent(hit);
        }
    }), this);
    g_signal_connect(drag, "drag-update", reinterpret_cast<GCallback>(+[](GtkGestureDrag *gesture, double dx, double dy, gpointer data) {
        auto &self = *static_cast<FormDesigner *>(data);
        auto &drag = self.drag_;
        auto *item = self.selected();
        if (!item || drag.id != item->id) return;
        if (!drag.started) {
            if (std::abs(dx) < 3 && std::abs(dy) < 3) return;
            self.checkpoint();
            drag.started = true;
            gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
        }
        const auto snap = [&self](double n) {
            const int step = gtk_check_button_get_active(GTK_CHECK_BUTTON(self.snap_)) ? 8 : 1;
            return int(std::round(n / step)) * step;
        };
        auto *wrapper = self.wrappers_.value(item->id);
        if (drag.resize) {
            item->width = qBound(24, snap(drag.width + dx), self.form_.width - item->x);
            item->height = qBound(12, snap(drag.height + dy), self.form_.height - item->y);
            gtk_widget_set_size_request(wrapper, item->width, item->height);
        } else {
            item->x = qBound(0, snap(drag.originalX + dx), qMax(0, self.form_.width - item->width));
            item->y = qBound(0, snap(drag.originalY + dy), qMax(0, self.form_.height - item->height));
            gtk_fixed_move(GTK_FIXED(self.fixed_), wrapper, item->x, item->y);
        }
    }), this);
    g_signal_connect(drag, "drag-end", reinterpret_cast<GCallback>(+[](GtkGestureDrag *, double, double, gpointer data) {
        auto &self = *static_cast<FormDesigner *>(data);
        const bool changed = self.drag_.started;
        self.drag_ = {};
        if (changed) {
            self.updateInspector();
            self.refresh();
        }
    }), this);
    gtk_widget_add_controller(fixed_, GTK_EVENT_CONTROLLER(drag));

    auto *drop = gtk_drop_target_new(G_TYPE_STRING, GDK_ACTION_COPY);
    g_signal_connect(drop, "drop", reinterpret_cast<GCallback>(+[](GtkDropTarget *, const GValue *value, double x, double y, gpointer data) -> gboolean {
        const auto *raw = g_value_get_string(value);
        if (!raw) return FALSE;
        const auto payload = QString::fromUtf8(raw);
        if (!payload.startsWith("workbench-form:") || !forms::component(payload.mid(15))) return FALSE;
        static_cast<FormDesigner *>(data)->add(payload.mid(15), int(x), int(y));
        return TRUE;
    }), this);
    gtk_widget_add_controller(canvas_, GTK_EVENT_CONTROLLER(drop));
    auto *view = scroll(canvas_);
    gtk_widget_set_size_request(view, 145, -1);
    gtk_paned_set_start_child(GTK_PANED(split), view);

    inspector_ = box(GTK_ORIENTATION_VERTICAL, 6);
    margins(inspector_, 9);
    gtk_widget_set_size_request(inspector_, 170, -1);
    selectedHeading_ = label("Window", "heading");
    gtk_widget_add_css_class(selectedHeading_, "classic-panel-header");
    gtk_label_set_ellipsize(GTK_LABEL(selectedHeading_), PANGO_ELLIPSIZE_END);
    append(inspector_, selectedHeading_);
    formFields_ = box(GTK_ORIENTATION_VERTICAL, 4);
    title_ = gtk_entry_new();
    gtk_entry_set_max_length(GTK_ENTRY(title_), 150);
    gtk_editable_set_width_chars(GTK_EDITABLE(title_), 15);
    field(formFields_, "Window title", title_);
    append(inspector_, formFields_);
    controlFields_ = box(GTK_ORIENTATION_VERTICAL, 4);
    name_ = gtk_entry_new();
    text_ = gtk_entry_new();
    gtk_entry_set_max_length(GTK_ENTRY(name_), 64);
    gtk_entry_set_max_length(GTK_ENTRY(text_), 4096);
    gtk_editable_set_width_chars(GTK_EDITABLE(name_), 15);
    gtk_editable_set_width_chars(GTK_EDITABLE(text_), 15);
    field(controlFields_, "Object name", name_);
    field(controlFields_, "Text / items (use |)", text_);
    x_ = spin(0, 4095); y_ = spin(0, 4095);
    append(controlFields_, pair("X", x_, "Y", y_));
    enabled_ = gtk_check_button_new_with_label("Enabled");
    visible_ = gtk_check_button_new_with_label("Visible");
    append(inspector_, controlFields_);
    width_ = spin(24, 4096); height_ = spin(12, 4096);
    append(inspector_, pair("Width", width_, "Height", height_));
    append(controlFields_, enabled_);
    append(controlFields_, visible_);

    tooltip_ = gtk_entry_new();
    gtk_editable_set_width_chars(GTK_EDITABLE(tooltip_), 15);
    gtk_entry_set_max_length(GTK_ENTRY(tooltip_), 300);
    field(controlFields_, "Tooltip", tooltip_);
    foregroundEnabled_ = gtk_check_button_new_with_label("Custom text color");
    foreground_ = gtk_color_dialog_button_new(gtk_color_dialog_new());
    backgroundEnabled_ = gtk_check_button_new_with_label("Custom background");
    background_ = gtk_color_dialog_button_new(gtk_color_dialog_new());
    append(controlFields_, foregroundEnabled_);
    append(controlFields_, foreground_);
    append(controlFields_, backgroundEnabled_);
    append(controlFields_, background_);
    for (const auto &[check, picker] : {std::pair{foregroundEnabled_, foreground_}, std::pair{backgroundEnabled_, background_}}) {
        g_signal_connect(check, "toggled", reinterpret_cast<GCallback>(+[](GtkCheckButton *check, gpointer data) {
            gtk_widget_set_sensitive(GTK_WIDGET(data), gtk_check_button_get_active(check));
        }), picker);
    }
    fontSize_ = spin(0, 48);
    field(controlFields_, "Font size (0 = theme)", fontSize_);
    valueFields_ = box(GTK_ORIENTATION_VERTICAL, 4);
    value_ = spin(0, 100);
    field(valueFields_, "Initial value / item index", value_);
    append(controlFields_, valueFields_);
    active_ = gtk_check_button_new_with_label("Initially active");
    append(controlFields_, active_);
    append(inspector_, button("Apply", [this] { applyProperties(); }));
    auto *controls = box(GTK_ORIENTATION_HORIZONTAL, 4);
    duplicateButton_ = button("Duplicate", [this] { duplicate(); });
    removeButton_ = button("Delete", [this] { remove(); });
    append(controls, duplicateButton_);
    append(controls, removeButton_);
    append(inspector_, controls);
    eventButton_ = button("Open Event", [this] { openEvent(); });
    append(inspector_, eventButton_);
    eventLabel_ = label("", "dim-label");
    gtk_label_set_wrap(GTK_LABEL(eventLabel_), TRUE);
    append(inspector_, eventLabel_);
    auto *properties = scroll(inspector_);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(properties), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(properties, 190, -1);
    gtk_paned_set_end_child(GTK_PANED(split), properties);

    for (auto *entry : {title_, name_, text_, tooltip_}) {
        g_signal_connect(entry, "activate", reinterpret_cast<GCallback>(+[](GtkEntry *, gpointer data) {
            static_cast<FormDesigner *>(data)->applyProperties();
        }), this);
    }
    rebuild();
}

FormDesigner::~FormDesigner() { g_object_unref(root_); }
bool FormDesigner::modified() const { return revision_ != savedRevision_; }

bool FormDesigner::save(QString &error) {
    if (!forms::save(path_, form_, error)) return false;
    savedRevision_ = revision_;
    refresh();
    return true;
}

forms::Control *FormDesigner::selected() {
    for (auto &item : form_.controls) if (item.id == selection_) return &item;
    return nullptr;
}

void FormDesigner::checkpoint() {
    if (undo_.size() == 80) {
        undo_.erase(undo_.begin());
        undoRevisions_.erase(undoRevisions_.begin());
    }
    undo_.push_back(form_);
    undoRevisions_.push_back(revision_);
    redo_.clear();
    redoRevisions_.clear();
    revision_ = ++nextRevision_;
}

void FormDesigner::undo() {
    if (undo_.empty()) return;
    const int nextId = form_.nextId;
    redo_.push_back(std::move(form_));
    redoRevisions_.push_back(revision_);
    form_ = std::move(undo_.back());
    form_.nextId = qMax(form_.nextId, nextId);
    revision_ = undoRevisions_.back();
    undo_.pop_back();
    undoRevisions_.pop_back();
    rebuild();
}

void FormDesigner::redo() {
    if (redo_.empty()) return;
    const int nextId = form_.nextId;
    undo_.push_back(std::move(form_));
    undoRevisions_.push_back(revision_);
    form_ = std::move(redo_.back());
    form_.nextId = qMax(form_.nextId, nextId);
    revision_ = redoRevisions_.back();
    redo_.pop_back();
    redoRevisions_.pop_back();
    rebuild();
}

void FormDesigner::select(const QString &id) {
    if (selection_ == id) return;
    if (auto *old = wrappers_.value(selection_)) gtk_widget_remove_css_class(old, "chosen");
    selection_ = id;
    if (auto *current = wrappers_.value(selection_)) gtk_widget_add_css_class(current, "chosen");
    updateInspector();
    if (onSelectionChange) onSelectionChange();
}

void FormDesigner::add(const QString &type, int x, int y) {
    const auto *spec = forms::component(type);
    if (!spec || form_.controls.size() >= 300) return;
    checkpoint();
    forms::Control control;
    control.type = type;
    assignIdentity(control);
    if (type == "dropdown") control.value = 0;
    control.text = type == "dropdown" || type == "list" || type == "tabs" ? "First|Second|Third" : spec->label;
    if (type == "image" || type == "progress") control.text.clear();
    control.width = qMin(form_.width, spec->width); control.height = qMin(form_.height, spec->height);
    const int offset = 20 + (form_.controls.size() % 9) * 16;
    if (gtk_check_button_get_active(GTK_CHECK_BUTTON(snap_))) {
        if (x >= 0) x = 8 * ((x + 4) / 8);
        if (y >= 0) y = 8 * ((y + 4) / 8);
    }
    control.x = qBound(0, x < 0 ? offset : x, form_.width - control.width);
    control.y = qBound(0, y < 0 ? offset : y, form_.height - control.height);
    form_.controls.append(control);
    selection_ = control.id;
    rebuild();
    focusCanvas();
}

void FormDesigner::remove() {
    if (!selected()) return;
    checkpoint();
    form_.controls.removeIf([this](const auto &item) { return item.id == selection_; });
    selection_.clear();
    rebuild();
}

void FormDesigner::assignIdentity(forms::Control &control) {
    const auto idUsed = [this](const QString &id, const QString &name) {
        return std::any_of(form_.controls.cbegin(), form_.controls.cend(), [&](const auto &existing) {
            return existing.id == id || existing.name == name;
        });
    };
    do {
        const auto n = QString::number(form_.nextId++);
        control.id = "w" + n;
        control.name = control.type + n;
    } while (idUsed(control.id, control.name));
}

void FormDesigner::focusCanvas() {
    gtk_widget_grab_focus(fixed_);
}

std::optional<forms::Control> FormDesigner::copySelection() {
    if (const auto *item = selected()) return *item;
    return std::nullopt;
}

void FormDesigner::paste(const forms::Control &original) {
    if (!canPaste()) return;
    checkpoint();
    auto control = original;
    assignIdentity(control);
    control.handler.clear();
    control.width = qMin(control.width, form_.width);
    control.height = qMin(control.height, form_.height);
    control.x = qBound(0, original.x + 16, form_.width - control.width);
    control.y = qBound(0, original.y + 16, form_.height - control.height);
    form_.controls.append(control);
    selection_ = control.id;
    rebuild();
    focusCanvas();
}

void FormDesigner::duplicate() {
    if (const auto control = copySelection()) paste(*control);
}

void FormDesigner::applyProperties() {
    if (auto *item = selected()) {
        const auto name = readEntry(name_).trimmed();
        static const QRegularExpression allowed("^[A-Za-z_][A-Za-z0-9_]{0,63}$");
        const auto duplicate = std::any_of(form_.controls.cbegin(), form_.controls.cend(), [&](const auto &other) {
            return other.id != item->id && other.name == name;
        });
        if (!allowed.match(name).hasMatch() || duplicate) {
            if (notify) notify("Object name must be a unique identifier such as submitButton.");
            return;
        }
        const int width = qMin(value(width_), form_.width), height = qMin(value(height_), form_.height);
        checkpoint();
        item = selected();
        item->name = name;
        item->text = readEntry(text_);
        item->x = qMin(value(x_), form_.width - width);
        item->y = qMin(value(y_), form_.height - height);
        item->width = width; item->height = height;
        item->visible = gtk_check_button_get_active(GTK_CHECK_BUTTON(visible_));
        item->enabled = gtk_check_button_get_active(GTK_CHECK_BUTTON(enabled_));
        item->tooltip = readEntry(tooltip_);
        const auto readColor = [](GtkWidget *check, GtkWidget *picker) {
            if (!gtk_check_button_get_active(GTK_CHECK_BUTTON(check))) return QString{};
            auto *encoded = gdk_rgba_to_string(gtk_color_dialog_button_get_rgba(GTK_COLOR_DIALOG_BUTTON(picker)));
            const auto result = QString::fromUtf8(encoded);
            g_free(encoded);
            return result;
        };
        item->foreground = readColor(foregroundEnabled_, foreground_);
        item->background = readColor(backgroundEnabled_, background_);
        item->fontSize = value(fontSize_);
        item->value = value(value_);
        item->active = gtk_check_button_get_active(GTK_CHECK_BUTTON(active_));
    } else {
        const int width = qMax(200, value(width_)), height = qMax(150, value(height_));
        checkpoint();
        form_.title = readEntry(title_);
        form_.width = width; form_.height = height;
        for (auto &item : form_.controls) {
            item.width = qMin(item.width, width); item.height = qMin(item.height, height);
            item.x = qMin(item.x, width - item.width); item.y = qMin(item.y, height - item.height);
        }
    }
    rebuild();
}

void FormDesigner::openEvent() {
    auto *item = selected();
    if (!item || !onEvent) return;
    auto control = *item;
    if (control.handler.isEmpty()) control.handler = forms::eventName(control);
    if (!onEvent(control)) return;
    item = selected();
    if (item && item->handler != control.handler) {
        checkpoint();
        selected()->handler = control.handler;
        updateInspector();
        refresh();
        if (onSave) onSave();
    }
}

void FormDesigner::showPreview() {
    QString error;
    auto *window = forms::preview(form_, error);
    if (!window) {
        if (notify) notify(error);
        return;
    }
    auto *parent = gtk_widget_get_root(root_);
    if (GTK_IS_WINDOW(parent)) {
        gtk_window_set_transient_for(window, GTK_WINDOW(parent));
        gtk_window_set_destroy_with_parent(window, TRUE);
    }
    gtk_window_present(window);
}

void FormDesigner::updateInspector() {
    const auto *item = selected();
    gtk_widget_set_visible(formFields_, !item);
    gtk_widget_set_visible(controlFields_, item != nullptr);
    gtk_widget_set_sensitive(eventButton_, item != nullptr);
    gtk_widget_set_sensitive(duplicateButton_, item != nullptr);
    gtk_widget_set_sensitive(removeButton_, item != nullptr);
    if (item) {
        const auto *spec = forms::component(item->type);
        setText(selectedHeading_, spec->label);
        writeEntry(name_, item->name);
        writeEntry(text_, item->text);
        setSpin(x_, item->x); setSpin(y_, item->y);
        setSpin(width_, item->width); setSpin(height_, item->height);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(enabled_), item->enabled);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(visible_), item->visible);
        writeEntry(tooltip_, item->tooltip);
        const auto setColor = [](GtkWidget *check, GtkWidget *picker, const QString &color, const char *fallback) {
            GdkRGBA rgba;
            const bool custom = !color.isEmpty() && gdk_rgba_parse(&rgba, color.toUtf8().constData());
            if (!custom) gdk_rgba_parse(&rgba, fallback);
            gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(picker), &rgba);
            gtk_check_button_set_active(GTK_CHECK_BUTTON(check), custom);
            gtk_widget_set_sensitive(picker, custom);
        };
        setColor(foregroundEnabled_, foreground_, item->foreground, "#223145");
        setColor(backgroundEnabled_, background_, item->background, "#e0e9fa");
        setSpin(fontSize_, item->fontSize);
        setSpin(value_, item->value);
        gtk_widget_set_visible(valueFields_, item->type == "spin" || item->type == "slider" ||
            item->type == "progress" || item->type == "level" || item->type == "dropdown");
        gtk_widget_set_visible(active_, item->type == "switch" || item->type == "toggle" || item->type == "check");
        gtk_check_button_set_active(GTK_CHECK_BUTTON(active_), item->active);
        const auto signal = QString::fromLatin1(spec->signal);
        setText(eventLabel_, (signal.isEmpty() ? QString("pressed") : signal) +
            (item->handler.isEmpty() ? QString{} : "\n" + item->handler));
    } else {
        setText(selectedHeading_, "Window");
        writeEntry(title_, form_.title);
        setSpin(width_, form_.width); setSpin(height_, form_.height);
        setText(eventLabel_, {});
    }
}

void FormDesigner::refresh() {
    gtk_widget_set_sensitive(undoButton_, !undo_.empty());
    gtk_widget_set_sensitive(redoButton_, !redo_.empty());
    if (onChange) onChange();
}

void FormDesigner::rebuild() {
    QString error;
    auto *builder = forms::makeBuilder(form_, error);
    if (!builder) {
        if (notify) notify(error);
        return;
    }
    wrappers_.clear();
    while (auto *child = gtk_widget_get_first_child(fixed_)) gtk_fixed_remove(GTK_FIXED(fixed_), child);
    gtk_widget_set_size_request(canvas_, form_.width, form_.height);
    if (!selected()) selection_.clear();
    for (const auto &item : form_.controls) {
        auto *content = GTK_WIDGET(gtk_builder_get_object(builder, item.id.toUtf8().constData()));
        forms::applyStyle(content, item);
        gtk_widget_set_visible(content, TRUE);
        auto *wrapper = gtk_overlay_new();
        gtk_widget_add_css_class(wrapper, "form-control");
        if (item.id == selection_) gtk_widget_add_css_class(wrapper, "chosen");
        if (!item.visible) gtk_widget_set_opacity(content, .42);
        gtk_widget_set_size_request(wrapper, item.width, item.height);
        gtk_widget_set_tooltip_text(wrapper, item.name.toUtf8().constData());
        gtk_overlay_set_child(GTK_OVERLAY(wrapper), content);
        auto *hit = box(GTK_ORIENTATION_VERTICAL);
        gtk_widget_set_halign(hit, GTK_ALIGN_FILL);
        gtk_widget_set_valign(hit, GTK_ALIGN_FILL);
        gtk_overlay_add_overlay(GTK_OVERLAY(wrapper), hit);
        g_object_set_data_full(G_OBJECT(hit), "form-id", g_strdup(item.id.toUtf8().constData()), g_free);
        auto *handle = box(GTK_ORIENTATION_HORIZONTAL);
        gtk_widget_set_size_request(handle, 8, 8);
        gtk_widget_set_halign(handle, GTK_ALIGN_END);
        gtk_widget_set_valign(handle, GTK_ALIGN_END);
        gtk_widget_set_can_target(handle, FALSE);
        gtk_widget_add_css_class(handle, "form-resizer");
        gtk_overlay_add_overlay(GTK_OVERLAY(wrapper), handle);
        auto *click = gtk_gesture_click_new();
        g_signal_connect(click, "pressed", reinterpret_cast<GCallback>(+[](GtkGestureClick *gesture, int count, double, double, gpointer data) {
            auto &self = *static_cast<FormDesigner *>(data);
            auto *hit = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
            self.focusCanvas();
            self.select(QString::fromUtf8(static_cast<const char *>(g_object_get_data(G_OBJECT(hit), "form-id"))));
            if (count == 2) self.openEvent();
        }), this);
        gtk_widget_add_controller(hit, GTK_EVENT_CONTROLLER(click));

        gtk_fixed_put(GTK_FIXED(fixed_), wrapper, item.x, item.y);
        wrappers_.insert(item.id, wrapper);
    }
    g_object_unref(builder);
    updateInspector();
    refresh();
}
