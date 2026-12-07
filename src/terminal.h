#pragma once

#include <gtk/gtk.h>
#include <QStringList>
#include <QStringDecoder>
#include <functional>
#include <memory>

class Terminal final {
public:
    Terminal();
    ~Terminal();
    Terminal(const Terminal &) = delete;
    Terminal &operator=(const Terminal &) = delete;
    GtkWidget *widget() const { return root_; }
    bool running() const;
    std::function<void()> onExit;
    bool launch(const QString &directory, const QString &program, const QStringList &arguments = {});
    bool launchShell(const QString &directory);
#ifndef Q_OS_WIN
    QString openDebuggerConsole();
#endif
    void stop();
    void write(const QByteArray &data);

private:
    void resetDisplay();
    void resetState();
    void processExited(const QByteArray &status);
    bool connected() const;
    void restartCursorBlink();
    void updateCursor();
    void resize();
    void append(const QByteArray &bytes);
    GtkWidget *root_;
    GtkWidget *view_;
    GtkTextBuffer *buffer_ = nullptr;
#ifdef Q_OS_WIN
    struct Console;
    struct CloseConsole { void operator()(Console *console) const; };
    std::unique_ptr<Console, CloseConsole> console_;
    bool serviceConsole();
    guint consoleSource_ = 0;
#else
    bool attach();
    bool flushInput();
    int master_ = -1;
    int slave_ = -1;
    int child_ = -1;
    guint ioSource_ = 0;
    guint writeSource_ = 0;
    guint childSource_ = 0;
    guint resizeSource_ = 0;
#endif
    int rows_ = 0;
    int columns_ = 0;
    QByteArray pendingInput_;
    QByteArray pendingEscape_;
    GtkTextMark *outputCursor_ = nullptr;
    GtkWidget *caret_ = nullptr;
    guint blinkSource_ = 0;
    bool blinkVisible_ = false;
    bool atLineStart_ = true;
    QStringDecoder utf8_{QStringDecoder::Utf8};
};
