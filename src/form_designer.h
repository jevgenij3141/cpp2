#pragma once

#include "form_model.h"

#include <QMap>
#include <functional>
#include <vector>

class FormDesigner final {
public:
    using Task = std::function<void()>;
    FormDesigner(QString path, forms::Document form, std::function<void(const QString &)> report);
    ~FormDesigner();
    FormDesigner(const FormDesigner &) = delete;
    FormDesigner &operator=(const FormDesigner &) = delete;

    GtkWidget *widget() const { return root_; }
    const QString &path() const { return path_; }
    void setPath(const QString &path) { path_ = path; }
    const forms::Document &document() const { return form_; }
    bool modified() const;
    bool save(QString &error);
    void add(const QString &type, int x = -1, int y = -1);
    bool hasSelection() const { return !selection_.isEmpty(); }
    bool canPaste() const { return form_.controls.size() < 300; }
    std::optional<forms::Control> copySelection();
    void paste(const forms::Control &control);
    void focusCanvas();
    void undo();
    void redo();
    std::function<void(const QString &)> notify;
    std::function<bool(const forms::Control &)> onEvent;
    Task onChange;
    Task onSelectionChange;
    Task onSave;
    Task onExport;
    Task onRun;

private:
    forms::Control *selected();
    void checkpoint();
    void assignIdentity(forms::Control &control);
    void select(const QString &id);
    void rebuild();
    void updateInspector();
    void applyProperties();
    void remove();
    void duplicate();
    void openEvent();
    void showPreview();
    void refresh();

    struct Drag {
        QString id;
        int originalX = 0, originalY = 0, width = 0, height = 0;
        bool resize = false, started = false;
    };

    QString path_, selection_;
    forms::Document form_;
    std::vector<forms::Document> undo_, redo_;
    int revision_ = 0, savedRevision_ = 0, nextRevision_ = 0;
    std::vector<int> undoRevisions_, redoRevisions_;
    QMap<QString, GtkWidget *> wrappers_;
    GtkWidget *selectedHeading_, *eventLabel_, *canvas_, *fixed_, *inspector_, *formFields_,
              *controlFields_, *root_, *title_, *name_, *text_, *x_, *y_, *width_, *height_,
              *visible_, *enabled_, *tooltip_, *foreground_, *background_, *foregroundEnabled_, *backgroundEnabled_,
              *fontSize_, *valueFields_, *value_, *active_, *snap_, *undoButton_, *redoButton_, *removeButton_, *duplicateButton_, *eventButton_;
    Drag drag_;
};
