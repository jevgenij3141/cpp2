#pragma once

#include "completion.h"
#include <gtk/gtk.h>
#include <QString>
#include <vector>
#include <functional>
#include <memory>

class Editor final {
public:
    explicit Editor(QString path, const QString &text);
    ~Editor();
    Editor(const Editor &) = delete;
    Editor &operator=(const Editor &) = delete;
    QString path;
    GtkWidget *widget() const { return root_; }
    GtkWidget *view() const { return view_; }
    GtkTextBuffer *buffer() const { return buffer_; }
    QString text() const;
    bool modified() const;
    int line() const;
    int column() const;
    void goTo(int line, int column = 1);
    void toggleBreakpoint(int line);
    void setExecutionLine(int line);
    QList<int> breakpoints() const;
    void setHighlighting(bool enabled);
    void setCompletion(Completion *completion);
    void complete();
    struct Replacement {
        int start;
        int end;
        QString text;
    };
    void applyFormatting(const QList<Replacement> &edits);
    void setLineNumbers(bool show);
    void setMinimapVisible(bool show);
    void setTheme(const QString &theme);
    static int firstMergeConflictLine(const QString &text);
    void setMergeConflictMode(bool enabled);
    std::function<void()> onChange;

private:
    void createCompletionPopup();
    void scheduleCompletion();
    void requestCompletion(bool manual);
    void dismissCompletion();
    void showCompletion(QList<CompletionItem> items);
    bool completionKey(guint key, GdkModifierType modifiers);
    void applyCompletion(int index);
    void highlight();
    void updatePalette();
    QString theme_;
    void lineHighlights();
    void draw(cairo_t *context, int height);
    void queueMergeConflictRefresh();
    void rebuildMergeConflictActions();
    void queueMergeConflictLayout();
    void positionMergeConflictActions();
    void acceptMergeConflict(int firstLine, bool incoming);
    struct MergeConflictActions {
        GtkWidget *row;
        GdkRectangle *position;
        int line;
    };
    std::vector<MergeConflictActions> mergeConflictActions_;
    bool mergeConflictMode_ = false;
    guint mergeRefreshSource_ = 0, mergeLayoutSource_ = 0;
    GtkWidget *mergeOverlay_ = nullptr;
    GtkWidget *root_;
    GtkWidget *view_;
    GtkWidget *minimap_;
    GtkWidget *gutter_;
    GtkSettings *settings_;
    GtkTextBuffer *buffer_;
    std::vector<GtkTextMark *> points_;
    GtkTextMark *execution_ = nullptr;
    guint highlightSource_ = 0;
    bool highlighting_ = true;
    bool formatting_ = false;
    bool lineNumbers_ = true;
    Completion *completion_ = nullptr;
    GtkWidget *completionPopup_ = nullptr;
    GtkWidget *completionList_ = nullptr;
    GtkWidget *completionScroll_ = nullptr;
    QList<CompletionItem> suggestions_;
    std::shared_ptr<int> completionLifetime_ = std::make_shared<int>(0);
    guint completionSource_ = 0;
    unsigned completionRevision_ = 0;
    int completionPosition_ = -1;
    bool applyingCompletion_ = false;
};
