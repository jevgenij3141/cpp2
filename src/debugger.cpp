#include "debugger.h"
#include "xdebug.h"

#include <QRegularExpression>
#include <QTimer>

namespace {
QString quote(const QString &text) {
    QString escaped = text;
    escaped.replace("\\", "\\\\").replace("\"", "\\\"").replace("\n", "\\n").replace("\r", "\\r").replace("\t", "\\t");
    return '"' + escaped + '"';
}

class MiReader {
public:
    explicit MiReader(QStringView text) : text_(text) {}

    QVariantMap fields(QChar end = {}) {
        QVariantMap result;
        while (!atEnd() && peek() != end) {
            const auto name = word();
            if (take() != '=') break;
            result.insert(name, value());
            if (peek() != ',') break;
            take();
        }
        return result;
    }

    QString string() {
        if (take() != '"') return {};
        QByteArray bytes;
        while (!atEnd()) {
            auto c = take();
            if (c == '"') break;
            if (c != '\\') {
                QString literal(c);
                if (c.isHighSurrogate() && peek().isLowSurrogate()) literal += take();
                bytes += literal.toUtf8();
                continue;
            }
            c = take();
            switch (c.unicode()) {
            case 'n': bytes += '\n'; break;
            case 'r': bytes += '\r'; break;
            case 't': bytes += '\t'; break;
            case 'a': bytes += '\a'; break;
            case 'b': bytes += '\b'; break;
            case 'f': bytes += '\f'; break;
            case 'v': bytes += '\v'; break;
            default:
                if (c >= '0' && c <= '7') {
                    int number = c.digitValue();
                    for (int i = 0; i < 2 && peek() >= '0' && peek() <= '7'; ++i)
                        number = number * 8 + take().digitValue();
                    bytes += static_cast<char>(number);
                } else {
                    bytes += QString(c).toUtf8();
                }
            }
        }
        return QString::fromUtf8(bytes);
    }

private:
    bool atEnd() const { return position_ >= text_.size(); }
    QChar peek() const { return atEnd() ? QChar{} : text_[position_]; }
    QChar take() { return atEnd() ? QChar{} : text_[position_++]; }

    QString word() {
        const auto start = position_;
        while (peek().isLetterOrNumber() || peek() == '-' || peek() == '_') take();
        return text_.mid(start, position_ - start).toString();
    }

    QVariant value() {
        if (peek() == '"') return string();
        if (peek() == '{') {
            take();
            const auto result = fields('}');
            take();
            return result;
        }
        if (peek() == '[') {
            take();
            QVariantList list;
            while (!atEnd() && peek() != ']') {
                if (peek().isLetter()) {
                    word();
                    if (take() != '=') break;
                }
                const auto previous = position_;
                list.append(value());
                if (position_ == previous || peek() != ',') break;
                take();
            }
            if (peek() == ']') take();
            return list;
        }
        return word();
    }

    QStringView text_;
    qsizetype position_ = 0;
};
}

Debugger::Debugger(QObject *parent) : QObject(parent), xdebug_(std::make_unique<XdebugSession>(*this)) {
    connect(&process_, &QProcess::started, this, [this] {
        if (state_ == State::Stopping) {
            send("-gdb-exit");
            return;
        }
        send("-gdb-set pagination off");
        send("-gdb-set mi-async on");
        send("-gdb-set debuginfod enabled off", [](bool, const QVariantMap &) {});
#ifdef Q_OS_WIN
        const QString configureConsole = "-gdb-set new-console on";
#else
        const QString configureConsole = "-inferior-tty-set " + quote(tty_);
#endif
        send(configureConsole, [this](bool success, const QVariantMap &) {
            if (state_ != State::Starting) return;
            if (success) execute("-exec-run");
            else stop();
        });
    });
    connect(&process_, &QProcess::readyReadStandardOutput, this, &Debugger::read);
    connect(&process_, &QProcess::readyReadStandardError, this, [this] {
        Q_EMIT output(QString::fromLocal8Bit(process_.readAllStandardError()));
    });
    connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            Q_EMIT output("Cannot start GDB: " + process_.errorString() + '\n');
            reset();
        }
    });
    connect(&process_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        if (status == QProcess::CrashExit && state_ != State::Stopping)
            Q_EMIT output("GDB terminated unexpectedly.\n");
        else if (code && state_ != State::Stopping)
            Q_EMIT output(QString("GDB exited with code %1.\n").arg(code));
        reset();
    });
}

Debugger::~Debugger() {
    if (process_.state() != QProcess::NotRunning) {
        process_.disconnect(this);
        if (state_ != State::Stopping && process_.state() == QProcess::Running) send("-gdb-exit");
        if (!process_.waitForFinished(750)) {
            process_.kill();
            process_.waitForFinished(750);
        }
    }
}

void Debugger::setState(State state) {
    state_ = state;
    Q_EMIT stateChanged();
}

void Debugger::start(const QString &program, const QString &directory,
                     const QStringList &arguments, const QString &tty) {
    if (state_ != State::Idle) return;
    tty_ = tty;
    process_.setWorkingDirectory(directory);
    setState(State::Starting);
    QStringList options{"--nx", "--quiet", "--interpreter=mi2", "--args", program};
    options += arguments;
    process_.start("gdb", options);
}

void Debugger::startPhp(const QString &php, const QString &script, const QString &directory,
                        const QStringList &arguments) {
    if (state_ == State::Idle) xdebug_->start(php, script, directory, arguments);
}

void Debugger::listenForXdebug() {
    if (state_ == State::Idle) xdebug_->listen();
}

bool Debugger::phpActive() const { return xdebug_->active(); }

void Debugger::send(const QString &command, Reply reply) {
    const int token = ++token_;
    if (reply) replies_.insert(token, std::move(reply));
    process_.write((QString::number(token) + command + '\n').toUtf8());
}

void Debugger::read() {
    buffer_ += process_.readAllStandardOutput();
    qsizetype end;
    while ((end = buffer_.indexOf('\n')) >= 0) {
        const QString line = QString::fromUtf8(buffer_.first(end)).trimmed();
        buffer_.remove(0, end + 1);
        handle(line);
    }
}

void Debugger::handle(const QString &line) {
    if (line.isEmpty() || line == "(gdb)") return;
    if (line.startsWith('~') || line.startsWith('&') || line.startsWith('@')) {
        Q_EMIT output(MiReader(QStringView(line).mid(1)).string());
        return;
    }
    static const QRegularExpression record(R"(^(\d*)([\^*=+])([\w-]+)(?:,(.*))?$)");
    const auto match = record.match(line);
    if (!match.hasMatch()) {
        Q_EMIT output(line + '\n');
        return;
    }
    const auto type = match.captured(2);
    const auto name = match.captured(3);
    const auto fields = MiReader(match.capturedView(4)).fields();
    if (type == "^") {
        const bool success = name != "error";
        if (!success) Q_EMIT output("GDB: " + fields.value("msg").toString() + '\n');
        auto reply = replies_.take(match.captured(1).toInt());
        if (reply) reply(success, fields);
        return;
    }
    if (type != "*" || state_ == State::Stopping) return;
    if (name == "running") {
        ++frameRevision_;
        Q_EMIT locationChanged({}, 0);
        setState(State::Running);
        return;
    }
    if (name != "stopped") return;
    commandPending_ = false;
    const auto reason = fields.value("reason").toString();
    if (reason.startsWith("exited")) {
        Q_EMIT output("Program finished (" + reason + ").\n");
        stop();
        return;
    }
    setState(State::Paused);
    refreshFrame(fields.value("frame").toMap());
    send("-stack-list-frames 0 49", [this](bool success, const QVariantMap &result) {
        if (success && state_ == State::Paused) Q_EMIT stackChanged(result.value("stack").toList());
    });
}

void Debugger::setBreakpoints(const QSet<QString> &locations) {
    requested_ = locations;
}

void Debugger::synchronizeBreakpoints(const std::function<void()> &done) {
    if (state_ == State::Stopping || state_ == State::Idle) return;
    for (const auto &location : installed_.keys()) {
        if (!requested_.contains(location)) {
            send("-break-delete " + installed_.value(location), [this, location](bool ok, const QVariantMap &) {
                if (ok) installed_.remove(location);
            });
        }
    }
    for (const auto &location : requested_) {
        if (installed_.contains(location)) continue;
        send("-break-insert -f " + quote(location), [this, location](bool ok, const QVariantMap &result) {
            if (ok) installed_.insert(location, result.value("bkpt").toMap().value("number").toString());
        });
    }
    // GDB processes commands in order, so this reply is a barrier after breakpoint edits.
    send("-break-list", [this, done](bool, const QVariantMap &) {
        if (state_ == State::Starting || state_ == State::Paused) done();
    });
}

void Debugger::execute(const QString &command) {
    if (commandPending_) return;
    commandPending_ = true;
    synchronizeBreakpoints([this, command] {
        send(command, [this](bool success, const QVariantMap &) {
            if (success) return;
            commandPending_ = false;
            if (state_ == State::Starting) stop();
            else Q_EMIT stateChanged();
        });
    });
}

void Debugger::resume() {
    if (state_ != State::Paused) return;
    if (phpActive()) xdebug_->execute("run");
    else execute("-exec-continue");
}

void Debugger::stepOver() {
    if (state_ != State::Paused) return;
    if (phpActive()) xdebug_->execute("step_over");
    else execute("-exec-next");
}

void Debugger::stepInto() {
    if (state_ != State::Paused) return;
    if (phpActive()) xdebug_->execute("step_into");
    else execute("-exec-step");
}

void Debugger::stepOut() {
    if (state_ != State::Paused) return;
    if (phpActive()) xdebug_->execute("step_out");
    else execute("-exec-finish");
}

void Debugger::interrupt() {
    if (state_ == State::Running && !phpActive()) send("-exec-interrupt");
}

void Debugger::stop() {
    if (phpActive()) {
        xdebug_->stop();
        return;
    }
    if (state_ == State::Idle || state_ == State::Stopping) return;
    setState(State::Stopping);
    if (process_.state() == QProcess::Running) send("-gdb-exit");
    QTimer::singleShot(1500, this, [this] {
        if (state_ == State::Stopping) process_.kill();
    });
}

void Debugger::refreshFrame(const QVariantMap &frame) {
    const int revision = ++frameRevision_;
    Q_EMIT locationChanged(frame.value("fullname", frame.value("file")).toString(), frame.value("line").toInt());
    send("-stack-list-variables --all-values", [this, revision](bool success, const QVariantMap &result) {
        if (state_ == State::Paused && revision == frameRevision_)
            Q_EMIT variablesChanged(success ? result.value("variables").toList() : QVariantList{});
    });
}

void Debugger::selectFrame(int level) {
    if (phpActive()) {
        xdebug_->selectFrame(level);
        return;
    }
    if (state_ != State::Paused || commandPending_) return;
    send("-stack-select-frame " + QString::number(level), [this](bool ok, const QVariantMap &) {
        if (!ok || state_ != State::Paused) return;
        send("-stack-info-frame", [this](bool success, const QVariantMap &result) {
            if (success && state_ == State::Paused) refreshFrame(result.value("frame").toMap());
        });
    });
}

void Debugger::evaluate(const QString &expression, std::function<void(QString)> callback) {
    if (phpActive()) {
        xdebug_->evaluate(expression, std::move(callback));
        return;
    }
    if (state_ != State::Paused || commandPending_) {
        callback({});
        return;
    }
    send("-data-evaluate-expression " + quote(expression), [callback = std::move(callback)](bool ok, const QVariantMap &result) {
        callback(result.value(ok ? "value" : "msg").toString());
    });
}

void Debugger::reset() {
    if (state_ == State::Idle) return;
    buffer_.clear();
    replies_.clear();
    installed_.clear();
    commandPending_ = false;
    ++frameRevision_;
    setState(State::Idle);
    Q_EMIT locationChanged({}, 0);
    Q_EMIT variablesChanged({});
    Q_EMIT stackChanged({});
}
