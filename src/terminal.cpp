#include "terminal.h"
#include "project_wsl.h"

#include <QByteArray>
#ifndef Q_OS_WIN
#include <glib-unix.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <pty.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
#ifdef CLASSIC_VTE4
#include <vte/vte.h>
#endif
#endif

namespace {
#ifdef Q_OS_WIN
constexpr char backspace = '\b';
#else
constexpr char backspace = '\x7f';
#endif
}

Terminal::Terminal() {
#ifdef CLASSIC_VTE4
    root_ = vte_terminal_new();
    view_ = root_;
    vte_terminal_set_cursor_blink_mode(VTE_TERMINAL(view_), VTE_CURSOR_BLINK_ON);
    vte_terminal_set_scrollback_lines(VTE_TERMINAL(view_), 4000);
    g_signal_connect(view_, "commit", reinterpret_cast<GCallback>(+[](VteTerminal *, gchar *bytes, guint size, gpointer data) {
        static_cast<Terminal *>(data)->write(QByteArray(bytes, size));
    }), this);
#else
    root_ = gtk_scrolled_window_new();
    view_ = gtk_text_view_new();
    buffer_ = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view_));
    gtk_text_view_set_editable(GTK_TEXT_VIEW(view_), FALSE);
    GtkTextIter start;
    gtk_text_buffer_get_start_iter(buffer_, &start);
    outputCursor_ = gtk_text_buffer_create_mark(buffer_, nullptr, &start, TRUE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(view_), FALSE);
    gtk_widget_add_css_class(view_, "workbench-terminal");
    caret_ = gtk_drawing_area_new();
    gtk_widget_set_can_target(caret_, FALSE);
    gtk_widget_set_visible(caret_, FALSE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(caret_),
        +[](GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer) {
            GdkRGBA color;
            gtk_widget_get_color(GTK_WIDGET(area), &color);
            gdk_cairo_set_source_rgba(cr, &color);
            cairo_rectangle(cr, 0, 0, width, height);
            cairo_fill(cr);
        }, nullptr, nullptr);
    gtk_text_view_add_overlay(GTK_TEXT_VIEW(view_), caret_, 0, 0);
    g_signal_connect(view_, "notify::has-focus", reinterpret_cast<GCallback>(+[](GtkWidget *, GParamSpec *, gpointer data) {
        static_cast<Terminal *>(data)->restartCursorBlink();
    }), this);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(view_), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view_), GTK_WRAP_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(view_), 7);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(view_), 4);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(root_), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(root_), view_);
    auto *vertical = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(root_));
    g_signal_connect(vertical, "changed", reinterpret_cast<GCallback>(+[](GtkAdjustment *adjustment, gpointer) {
        const double bottom = gtk_adjustment_get_upper(adjustment) - gtk_adjustment_get_page_size(adjustment);
        gtk_adjustment_set_value(adjustment, bottom);
    }), nullptr);
    auto *controller = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(controller, GTK_PHASE_CAPTURE);
    g_signal_connect(controller, "key-pressed", reinterpret_cast<GCallback>(+[](GtkEventControllerKey *, guint key, guint, GdkModifierType modifiers, gpointer data) -> gboolean {
        auto &self = *static_cast<Terminal *>(data);
        if (!self.connected()) return FALSE;
        QByteArray bytes;
        const auto charValue = gdk_keyval_to_unicode(key);
        if ((modifiers & (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) == (GDK_CONTROL_MASK | GDK_SHIFT_MASK) &&
            (key == GDK_KEY_C || key == GDK_KEY_V || key == GDK_KEY_c || key == GDK_KEY_v)) {
            auto *clipboard = gtk_widget_get_clipboard(self.view_);
            if (key == GDK_KEY_C || key == GDK_KEY_c) gtk_text_buffer_copy_clipboard(self.buffer_, clipboard);
            else {
                // Hold the widget while the clipboard request is outstanding.
                auto *widget = self.view_;
                gdk_clipboard_read_text_async(clipboard, nullptr, +[](GObject *source, GAsyncResult *result, gpointer data) {
                    auto *widget = GTK_WIDGET(data);
                    auto *terminal = static_cast<Terminal *>(g_object_get_data(G_OBJECT(widget), "terminal-owner"));
                    auto *text = gdk_clipboard_read_text_finish(GDK_CLIPBOARD(source), result, nullptr);
                    if (text && terminal) terminal->write(text);
                    g_free(text);
                    g_object_unref(widget);
                }, g_object_ref(widget));
            }
            return TRUE;
        }
        if (modifiers & GDK_CONTROL_MASK) {
            const auto lower = g_unichar_tolower(charValue);
            if (lower >= 'a' && lower <= 'z') bytes += char(lower - 'a' + 1);
        } else {
            switch (key) {
            case GDK_KEY_Return: case GDK_KEY_KP_Enter: bytes = "\r"; break;
            case GDK_KEY_BackSpace: bytes += backspace; break;
            case GDK_KEY_Tab: bytes = "\t"; break;
            case GDK_KEY_Escape: bytes = "\x1b"; break;
            case GDK_KEY_Up: bytes = "\x1b[A"; break;
            case GDK_KEY_Down: bytes = "\x1b[B"; break;
            case GDK_KEY_Right: bytes = "\x1b[C"; break;
            case GDK_KEY_Left: bytes = "\x1b[D"; break;
            case GDK_KEY_Home: bytes = "\x1b[H"; break;
            case GDK_KEY_End: bytes = "\x1b[F"; break;
            case GDK_KEY_Delete: bytes = "\x1b[3~"; break;
            default:
                if (charValue && charValue >= 32) {
                    char encoded[6];
                    const auto length = g_unichar_to_utf8(charValue, encoded);
                    bytes = QByteArray(encoded, length);
                }
            }
        }
        if (bytes.isEmpty()) return FALSE;
        self.write(bytes);
        return TRUE;
    }), this);
    gtk_widget_add_controller(view_, controller);
    g_object_set_data(G_OBJECT(view_), "terminal-owner", this);
#endif
    g_object_ref_sink(root_);
    gtk_widget_set_hexpand(root_, TRUE);
    gtk_widget_set_vexpand(root_, TRUE);
}

Terminal::~Terminal() {
    g_signal_handlers_disconnect_by_data(view_, this);
    g_object_set_data(G_OBJECT(view_), "terminal-owner", nullptr);
    stop();
    g_object_unref(root_);
}

void Terminal::restartCursorBlink() {
    if (!caret_) return;
    if (blinkSource_) g_source_remove(blinkSource_);
    blinkSource_ = 0;
    blinkVisible_ = gtk_widget_has_focus(view_) && connected();
    updateCursor();
    if (!blinkVisible_) return;
    blinkSource_ = g_timeout_add(500, +[](gpointer data) -> gboolean {
        auto &terminal = *static_cast<Terminal *>(data);
        terminal.blinkVisible_ = !terminal.blinkVisible_;
        terminal.updateCursor();
        return G_SOURCE_CONTINUE;
    }, this);
}

void Terminal::updateCursor() {
    if (!caret_) return;
    if (blinkVisible_) {
        GtkTextIter iter;
        gtk_text_buffer_get_iter_at_mark(buffer_, &iter, outputCursor_);
        GdkRectangle location;
        gtk_text_view_get_cursor_locations(GTK_TEXT_VIEW(view_), &iter, &location, nullptr);
        gtk_widget_set_size_request(caret_, 2, qMax(1, location.height));
        gtk_text_view_move_overlay(GTK_TEXT_VIEW(view_), caret_, location.x, location.y);
    }
    gtk_widget_set_visible(caret_, blinkVisible_);
}

void Terminal::resetDisplay() {
    stop();
#ifdef CLASSIC_VTE4
    vte_terminal_reset(VTE_TERMINAL(view_), TRUE, TRUE);
#else
    gtk_text_buffer_set_text(buffer_, "", 0);
#endif
}

void Terminal::resetState() {
    pendingInput_.clear();
    rows_ = columns_ = 0;
    pendingEscape_.clear();
    atLineStart_ = true;
    utf8_.resetState();
    restartCursorBlink();
}

void Terminal::processExited(const QByteArray &status) {
    const QByteArray separator = atLineStart_ ? QByteArray{} : QByteArray("\r\n");
    append(separator + "[Process exited: " + status + "]\r\n");
    if (onExit) onExit();
}

bool Terminal::launchShell(const QString &directory) {
#ifdef Q_OS_WIN
    const auto distribution = projectWsl::distribution(directory);
    if (!distribution.isEmpty()) return launch({}, "wsl.exe", projectWsl::arguments(distribution, directory));
    return launch(directory, qEnvironmentVariable("ComSpec", "cmd.exe"), {"/d"});
#else
    return launch(directory, qEnvironmentVariable("SHELL", "/bin/sh"), {"-i"});
#endif
}

#ifndef Q_OS_WIN
bool Terminal::running() const { return child_ > 0; }
bool Terminal::connected() const { return master_ >= 0; }

void Terminal::stop() {
    if (resizeSource_) g_source_remove(resizeSource_);
    resizeSource_ = 0;
    if (ioSource_) g_source_remove(ioSource_);
    ioSource_ = 0;
    if (writeSource_) g_source_remove(writeSource_);
    writeSource_ = 0;
    if (master_ >= 0) close(master_);
    if (slave_ >= 0) close(slave_);
    master_ = slave_ = -1;
    if (child_ > 0) {
        if (childSource_) g_source_remove(childSource_);
        kill(-child_, SIGHUP);
        kill(child_, SIGHUP);
        if (waitpid(child_, nullptr, WNOHANG) == 0) {
            kill(-child_, SIGKILL);
            kill(child_, SIGKILL);
            while (waitpid(child_, nullptr, 0) < 0 && errno == EINTR) {}
        }
    }
    child_ = -1;
    childSource_ = 0;
    resetState();
}

bool Terminal::launch(const QString &directory, const QString &program, const QStringList &arguments) {
    resetDisplay();
    const auto working = directory.toLocal8Bit();
    std::vector<QByteArray> storage{program.toLocal8Bit()};
    for (const auto &argument : arguments) storage.push_back(argument.toLocal8Bit());
    std::vector<char *> argv;
    for (auto &item : storage) argv.push_back(item.data());
    argv.push_back(nullptr);
    const char *workingPath = working.constData();
    const char *executable = argv.front();
    auto environment = g_get_environ();
#ifdef CLASSIC_VTE4
    environment = g_environ_setenv(environment, "TERM", "xterm-256color", TRUE);
#else
    environment = g_environ_setenv(environment, "TERM", "dumb", TRUE);
#endif
    const auto pid = forkpty(&master_, nullptr, nullptr, nullptr);
    if (pid == 0) {
        if (chdir(workingPath) == 0) execvpe(executable, argv.data(), environment);
        constexpr char error[] = "Unable to start program or open its working directory.\r\n";
        ::write(STDERR_FILENO, error, sizeof(error) - 1);
        _exit(127);
    }
    g_strfreev(environment);
    if (pid < 0) {
        append(QByteArray("Cannot open terminal: ") + std::strerror(errno) + '\n');
        return false;
    }
    child_ = pid;
    childSource_ = g_child_watch_add(pid, +[](GPid, int status, gpointer data) {
        auto &self = *static_cast<Terminal *>(data);
        self.child_ = -1;
        self.childSource_ = 0;
        if (self.master_ >= 0) {
            char bytes[4096];
            ssize_t n;
            while ((n = read(self.master_, bytes, sizeof(bytes))) > 0)
                self.append(QByteArray(bytes, n));
        }
        const auto message = WIFEXITED(status) ? QByteArray::number(WEXITSTATUS(status)) :
                             QByteArray("signal ") + QByteArray::number(WTERMSIG(status));
        self.processExited(message);
    }, this);
    return attach();
}

QString Terminal::openDebuggerConsole() {
    resetDisplay();
    if (openpty(&master_, &slave_, nullptr, nullptr, nullptr) != 0) return {};
    char name[256];
    if (ttyname_r(slave_, name, sizeof(name)) != 0) {
        stop();
        return {};
    }
    if (!attach()) return {};
    return QString::fromLocal8Bit(name);
}

bool Terminal::attach() {
    fcntl(master_, F_SETFD, FD_CLOEXEC);
    if (slave_ >= 0) fcntl(slave_, F_SETFD, FD_CLOEXEC);
    const auto flags = fcntl(master_, F_GETFL);
    if (flags < 0 || fcntl(master_, F_SETFL, flags | O_NONBLOCK) < 0) {
        stop();
        return false;
    }
    ioSource_ = g_unix_fd_add(master_, static_cast<GIOCondition>(G_IO_IN | G_IO_HUP | G_IO_ERR),
        +[](int fd, GIOCondition condition, gpointer data) -> gboolean {
            auto &self = *static_cast<Terminal *>(data);
            char bytes[4096];
            ssize_t size;
            for (int i = 0; i < 32; ++i) {
                size = read(fd, bytes, sizeof(bytes));
                if (size <= 0) break;
                self.append(QByteArray(bytes, size));
            }
            if (!(condition & (G_IO_HUP | G_IO_ERR))) return G_SOURCE_CONTINUE;
            self.ioSource_ = 0;
            return G_SOURCE_REMOVE;
        }, this);
    resize();
    restartCursorBlink();
    resizeSource_ = g_timeout_add(200, +[](gpointer data) -> gboolean {
        static_cast<Terminal *>(data)->resize();
        return G_SOURCE_CONTINUE;
    }, this);
    return true;
}

void Terminal::resize() {
    if (master_ < 0) return;
#ifdef CLASSIC_VTE4
    const int rows = vte_terminal_get_row_count(VTE_TERMINAL(view_));
    const int columns = vte_terminal_get_column_count(VTE_TERMINAL(view_));
#else
    const int rows = qMax(2, gtk_widget_get_height(root_) / 17);
    const int columns = qMax(10, gtk_widget_get_width(root_) / 8);
#endif
    if (rows == rows_ && columns == columns_) return;
    winsize size{static_cast<unsigned short>(rows), static_cast<unsigned short>(columns), 0, 0};
    ioctl(master_, TIOCSWINSZ, &size);
    rows_ = rows;
    columns_ = columns;
}

void Terminal::write(const QByteArray &data) {
    if (master_ < 0 || data.isEmpty()) return;
    restartCursorBlink();
    pendingInput_ += data;
    if (writeSource_ || flushInput()) return;
    writeSource_ = g_unix_fd_add(master_, static_cast<GIOCondition>(G_IO_OUT | G_IO_HUP | G_IO_ERR),
        +[](int, GIOCondition condition, gpointer data) -> gboolean {
            auto &self = *static_cast<Terminal *>(data);
            if (!(condition & (G_IO_HUP | G_IO_ERR)) && !self.flushInput()) return G_SOURCE_CONTINUE;
            self.pendingInput_.clear();
            self.writeSource_ = 0;
            return G_SOURCE_REMOVE;
        }, this);
}

bool Terminal::flushInput() {
    qsizetype written = 0;
    while (written < pendingInput_.size()) {
        const auto size = ::write(master_, pendingInput_.constData() + written, pendingInput_.size() - written);
        if (size < 0 && errno == EINTR) continue;
        if (size < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            pendingInput_.remove(0, written);
            return false;
        }
        if (size <= 0) break;
        written += size;
    }
    pendingInput_.clear();
    return true;
}
#endif

void Terminal::append(const QByteArray &bytes) {
    if (!bytes.isEmpty()) atLineStart_ = bytes.endsWith('\n');
#ifdef CLASSIC_VTE4
    vte_terminal_feed(VTE_TERMINAL(view_), bytes.constData(), bytes.size());
#else
    GtkTextIter cursor;
    gtk_text_buffer_get_iter_at_mark(buffer_, &cursor, outputCursor_);
    QByteArray printable;
    const auto flush = [&] {
        if (printable.isEmpty()) return;
        const QString decoded = utf8_(printable);
        printable.clear();
        if (decoded.isEmpty()) return;
        auto overwrite = cursor;
        for (const auto ch : decoded) {
            if (gtk_text_iter_ends_line(&overwrite)) break;
            if (!ch.isLowSurrogate()) gtk_text_iter_forward_char(&overwrite);
        }
        if (!gtk_text_iter_equal(&cursor, &overwrite))
            gtk_text_buffer_delete(buffer_, &cursor, &overwrite);
        gtk_text_buffer_insert(buffer_, &cursor, decoded.toUtf8().constData(), -1);
    };
    const auto moveWithinLine = [&](int amount, bool forwards) {
        while (amount-- > 0) {
            if (forwards) {
                if (gtk_text_iter_ends_line(&cursor)) break;
                gtk_text_iter_forward_char(&cursor);
            } else {
                if (gtk_text_iter_starts_line(&cursor)) break;
                gtk_text_iter_backward_char(&cursor);
            }
        }
    };
    const auto applySequence = [&](char action, const QByteArray &parameter) {
        bool valid = parameter.isEmpty();
        const int value = parameter.isEmpty() ? 0 : parameter.toInt(&valid);
        if (!valid || value < 0) return;
        flush();
        const int count = qMax(1, value);
        switch (action) {
        case 'C': moveWithinLine(count, true); break;
        case 'D': moveWithinLine(count, false); break;
        case 'G':
            gtk_text_iter_set_line_offset(&cursor, 0);
            moveWithinLine(count - 1, true);
            break;
        case 'K':
            if (value == 0) {
                auto end = cursor;
                gtk_text_iter_forward_to_line_end(&end);
                if (gtk_text_iter_get_line(&end) == gtk_text_iter_get_line(&cursor))
                    gtk_text_buffer_delete(buffer_, &cursor, &end);
            }
            break;
        }
    };

    for (const auto c : bytes) {
        if (!pendingEscape_.isEmpty()) {
            pendingEscape_ += c;
            const int n = pendingEscape_.size();
            const char kind = n >= 2 ? pendingEscape_[1] : '\0';
            if (kind == '[' && n >= 3 && c >= '@' && c <= '~') {
                applySequence(c, pendingEscape_.mid(2, n - 3));
                pendingEscape_.clear();
            } else if ((kind == ']' && (c == '\a' || pendingEscape_.endsWith("\x1b\\"))) ||
                       (n >= 2 && kind != '[' && kind != ']') || n > 1024) {
                pendingEscape_.clear();
            }
            continue;
        }
        switch (c) {
        case '\x1b': pendingEscape_ = "\x1b"; break;
        case '\r':
            flush();
            gtk_text_iter_set_line_offset(&cursor, 0);
            break;
        case '\b':
            flush();
            moveWithinLine(1, false);
            break;
        case '\n':
            flush();
            if (!gtk_text_iter_ends_line(&cursor)) gtk_text_iter_forward_to_line_end(&cursor);
            gtk_text_buffer_insert(buffer_, &cursor, "\n", 1);
            break;
        default:
            if (c == '\t' || static_cast<unsigned char>(c) >= 32) printable += c;
        }
    }
    flush();
    gtk_text_buffer_move_mark(buffer_, outputCursor_, &cursor);
    updateCursor();
    if (gtk_text_buffer_get_line_count(buffer_) > 4000) {
        GtkTextIter start, trim;
        gtk_text_buffer_get_start_iter(buffer_, &start);
        gtk_text_buffer_get_iter_at_line(buffer_, &trim, 500);
        gtk_text_buffer_delete(buffer_, &start, &trim);
    }
    auto *vertical = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(root_));
    gtk_adjustment_set_value(vertical, gtk_adjustment_get_upper(vertical) - gtk_adjustment_get_page_size(vertical));
#endif
}
