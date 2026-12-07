#include "xdebug.h"
#include "debugger.h"
#include "language.h"

#include <QHostAddress>
#include <QTcpSocket>
#include <QUrl>
#include <utility>

namespace {
constexpr qsizetype maxPacket = 4 * 1024 * 1024;
constexpr quint16 browserPort = 9003;

QString propertyValue(const QDomElement &property) {
    const auto type = property.attribute("type");
    if (type == "null" || type == "uninitialized") return type;
    if (type == "array") return QString("array (%1)").arg(property.attribute("numchildren"));
    if (type == "object") return property.attribute("classname", "object");
    const auto text = property.text();
    return property.attribute("encoding") == "base64"
        ? QString::fromUtf8(QByteArray::fromBase64(text.toLatin1())) : text;
}

QVariantMap stackFrame(const QDomElement &element) {
    const QUrl location(element.attribute("filename"));
    return {{"level", element.attribute("level").toInt()}, {"func", element.attribute("where")},
            {"fullname", location.isLocalFile() ? location.toLocalFile() : QString{}},
            {"line", element.attribute("lineno").toInt()}};
}
}

XdebugSession::XdebugSession(Debugger &debugger) : debugger_(debugger) {
    connect(&server_, &QTcpServer::newConnection, this, &XdebugSession::acceptConnection);
    process_.setProcessChannelMode(QProcess::MergedChannels);
    connect(&process_, &QProcess::started, this, [this] { process_.closeWriteChannel(); });
    connect(&process_, &QProcess::readyReadStandardOutput, this, [this] {
        Q_EMIT debugger_.output(QString::fromUtf8(process_.readAllStandardOutput()));
    });
    connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        Q_EMIT debugger_.output("Cannot start PHP: " + process_.errorString() + '\n');
        finish();
    });
    connect(&process_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus) {
        if (debugger_.state() != Debugger::State::Stopping) {
            if (!connected_) Q_EMIT debugger_.output("PHP did not connect. Enable Xdebug 3 in the PHP CLI configuration.\n");
            Q_EMIT debugger_.output(QString("PHP exited with code %1.\n").arg(code));
        }
        finish();
    });
    attachTimer_.setSingleShot(true);
    connect(&attachTimer_, &QTimer::timeout, this, [this] {
        Q_EMIT debugger_.output("Timed out waiting for PHP to connect to Xdebug.\n");
        stop();
    });
}

XdebugSession::~XdebugSession() {
    process_.disconnect(this);
    if (process_.state() != QProcess::NotRunning) {
        process_.kill();
        process_.waitForFinished(1000);
    }
}

bool XdebugSession::openListener(quint16 port) {
    // DBGp has no authentication. Accept connections only from this machine.
    if (!server_.listen(QHostAddress::LocalHost, port)) {
        Q_EMIT debugger_.output("Cannot listen for Xdebug: " + server_.errorString() + '\n');
        return false;
    }
    active_ = true;
    connected_ = false;
    debugger_.setState(Debugger::State::Starting);
    return true;
}

void XdebugSession::start(const QString &php, const QString &script, const QString &directory,
                         const QStringList &arguments) {
    browser_ = false;
    if (!openListener(0)) return;
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert("XDEBUG_MODE", "debug");
    environment.remove("XDEBUG_CONFIG");
    process_.setProcessEnvironment(environment);
    process_.setWorkingDirectory(directory);
    attachTimer_.start(10000);
    QStringList options{"-d", "xdebug.start_with_request=yes", "-d", "xdebug.discover_client_host=0",
                        "-d", "xdebug.client_host=127.0.0.1",
                        "-d", "xdebug.client_port=" + QString::number(server_.serverPort()),
                        "-f", script, "--"};
    options += arguments;
    process_.start(php, options);
}

void XdebugSession::listen() {
    browser_ = true;
    if (openListener(browserPort))
        Q_EMIT debugger_.output("Listening for local Xdebug browser requests on 127.0.0.1:9003.\n");
}

void XdebugSession::acceptConnection() {
    while (server_.hasPendingConnections()) {
        auto *client = server_.nextPendingConnection();
        if (socket_ || !active_) {
            client->abort();
            client->deleteLater();
            continue;
        }
        socket_ = client;
        client->setReadBufferSize(maxPacket + 32);
        connect(client, &QTcpSocket::readyRead, this, &XdebugSession::read);
        connect(client, &QTcpSocket::disconnected, this, [this] {
            closeEngine();
            if (browser_ && active_) {
                debugger_.setState(Debugger::State::Starting);
                Q_EMIT debugger_.output("Waiting for the next Xdebug request.\n");
            } else if (active_) {
                debugger_.setState(Debugger::State::Stopping);
            }
        });
        if (client->bytesAvailable()) read();
    }
}

void XdebugSession::read() {
    incoming_ += socket_->readAll();
    while (socket_) {
        const auto separator = incoming_.indexOf('\0');
        if (separator < 0 && incoming_.size() <= 8) return;
        bool valid = false;
        const auto size = incoming_.first(qMax<qsizetype>(0, separator)).toInt(&valid);
        if (separator < 1 || separator > 8 || !valid || size < 1 || size > maxPacket) break;
        const auto end = separator + 1 + size;
        if (incoming_.size() <= end) return;
        QDomDocument document;
        // DBGp messages need no DTD. Reject it before parsing external input.
        const auto xml = incoming_.sliced(separator + 1, size);
        if (incoming_.at(end) != '\0' || xml.contains("<!DOCTYPE") ||
            !document.setContent(xml)) break;
        incoming_.remove(0, end + 1);
        handle(document.documentElement());
    }
    if (socket_) {
        Q_EMIT debugger_.output("Invalid packet received from Xdebug.\n");
        socket_->abort();
    }
}

void XdebugSession::handle(const QDomElement &packet) {
    if (packet.tagName() == "init" && !initialized_ && packet.attribute("language") == "PHP") {
        initialized_ = connected_ = true;
        attachTimer_.stop();
        if (!browser_) server_.close();
        Q_EMIT debugger_.output("Connected to Xdebug.\n");
        send("feature_set", "-n max_children -v 64");
        send("feature_set", "-n max_data -v 512");
        send("feature_set", "-n max_depth -v 1");
        bool hasPhpBreakpoint = false;
        for (const auto &location : debugger_.requested_) {
            if (languageForPath(location.left(location.lastIndexOf(':'))) == Language::Php) {
                hasPhpBreakpoint = true;
                break;
            }
        }
        execute(hasPhpBreakpoint ? QByteArray("run") : QByteArray("step_into"));
        return;
    }
    if (!initialized_ || packet.tagName() != "response") return;
    const auto error = packet.firstChildElement("error").firstChildElement("message");
    if (!error.isNull() && packet.attribute("command") != "eval" && packet.attribute("command") != "property_get")
        Q_EMIT debugger_.output("Xdebug: " + error.text() + '\n');
    auto reply = replies_.take(packet.attribute("transaction_id").toInt());
    if (reply) reply(packet);
}

void XdebugSession::send(const QByteArray &command, const QByteArray &options, Reply reply) {
    if (!socket_) return;
    const auto id = ++transaction_;
    if (reply) replies_.insert(id, std::move(reply));
    auto message = command + " -i " + QByteArray::number(id);
    if (!options.isEmpty()) message += ' ' + options;
    message += '\0';
    socket_->write(message);
}

void XdebugSession::syncBreakpoints() {
    for (const auto &key : breakpoints_.keys()) {
        if (!debugger_.requested_.contains(key)) send("breakpoint_remove", "-d " + breakpoints_.take(key));
    }
    for (const auto &location : debugger_.requested_) {
        if (breakpoints_.contains(location)) continue;
        const auto separator = location.lastIndexOf(':');
        const auto path = location.left(separator);
        if (separator < 0 || languageForPath(path) != Language::Php) continue;
        const auto url = QUrl::fromLocalFile(path).toEncoded();
        send("breakpoint_set", "-t line -f " + url + " -n " + location.mid(separator + 1).toLatin1(),
             [this, location](const QDomElement &reply) {
            const auto id = reply.attribute("id").toLatin1();
            if (!id.isEmpty()) breakpoints_.insert(location, id);
        });
    }
}

void XdebugSession::execute(const QByteArray &command) {
    if (!initialized_ || (debugger_.state() != Debugger::State::Paused &&
                         debugger_.state() != Debugger::State::Starting)) return;
    syncBreakpoints();
    ++frameRevision_;
    Q_EMIT debugger_.locationChanged({}, 0);
    debugger_.setState(Debugger::State::Running);
    send(command, {}, [this](const QDomElement &response) {
        if (debugger_.state() == Debugger::State::Stopping) return;
        const auto status = response.attribute("status");
        if (status == "break") {
            level_ = 0;
            debugger_.setState(Debugger::State::Paused);
            refreshStack();
        } else if (status == "stopping") {
            send("stop");
        } else if (status == "stopped") {
            socket_->disconnectFromHost();
        } else {
            stop();
        }
    });
}

void XdebugSession::refreshStack() {
    send("stack_get", {}, [this](const QDomElement &response) {
        if (debugger_.state() != Debugger::State::Paused) return;
        frames_.clear();
        for (auto frame = response.firstChildElement("stack"); !frame.isNull(); frame = frame.nextSiblingElement("stack"))
            frames_.append(stackFrame(frame));
        Q_EMIT debugger_.stackChanged(frames_);
        selectFrame(0);
    });
}

void XdebugSession::selectFrame(int level) {
    if (debugger_.state() != Debugger::State::Paused || level < 0 || level >= frames_.size()) return;
    level_ = level;
    const auto revision = ++frameRevision_;
    const auto frame = frames_.at(level).toMap();
    Q_EMIT debugger_.locationChanged(frame.value("fullname").toString(), frame.value("line").toInt());
    send("context_get", "-c 0 -d " + QByteArray::number(level), [this, revision](const QDomElement &response) {
        if (revision != frameRevision_ || debugger_.state() != Debugger::State::Paused) return;
        QVariantList variables;
        for (auto item = response.firstChildElement("property"); !item.isNull(); item = item.nextSiblingElement("property"))
            variables.append(QVariantMap{{"name", item.attribute("name")}, {"value", propertyValue(item)}});
        Q_EMIT debugger_.variablesChanged(variables);
    });
}

void XdebugSession::evaluate(const QString &expression, std::function<void(QString)> callback) {
    if (debugger_.state() != Debugger::State::Paused) {
        callback({});
        return;
    }
    const auto revision = frameRevision_;
    const auto reply = [this, revision, callback = std::move(callback)](const QDomElement &response) {
        if (revision != frameRevision_ || debugger_.state() != Debugger::State::Paused) return;
        const auto value = response.firstChildElement("property");
        callback(value.isNull() ? response.firstChildElement("error").firstChildElement("message").text()
                                : propertyValue(value));
    };
    if (level_ == 0) {
        send("eval", "-- " + expression.toUtf8().toBase64(), reply);
    } else {
        auto name = expression.toUtf8().replace("\\", "\\\\").replace("\"", "\\\"")
            .replace("\r", "\\r").replace("\n", "\\n").replace('\0', QByteArray{});
        send("property_get", "-d " + QByteArray::number(level_) + " -n \"" + name + '"', reply);
    }
}

void XdebugSession::closeEngine() {
    if (auto *client = std::exchange(socket_, nullptr)) {
        client->disconnect(this);
        client->disconnectFromHost();
        client->deleteLater();
    }
    initialized_ = false;
    incoming_.clear();
    replies_.clear();
    breakpoints_.clear();
    frames_.clear();
    transaction_ = level_ = 0;
    ++frameRevision_;
    Q_EMIT debugger_.locationChanged({}, 0);
    Q_EMIT debugger_.variablesChanged({});
    Q_EMIT debugger_.stackChanged({});
}

void XdebugSession::stop() {
    if (!active_) return;
    if (browser_ && initialized_ && debugger_.state() == Debugger::State::Paused) send("detach");
    if (process_.state() != QProcess::NotRunning) {
        attachTimer_.stop();
        server_.close();
        debugger_.setState(Debugger::State::Stopping);
        closeEngine();
        process_.kill();
    } else {
        finish();
    }
}

void XdebugSession::finish() {
    attachTimer_.stop();
    server_.close();
    closeEngine();
    active_ = false;
    debugger_.setState(Debugger::State::Idle);
}
