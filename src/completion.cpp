#include "completion.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QUrl>
#include <utility>

namespace {
QString uri(const QString &path) { return QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded); }

QList<CompletionItem> parseItems(const QJsonValue &result) {
    const auto entries = result.isArray() ? result.toArray() : result.toObject()["items"].toArray();
    QList<CompletionItem> items;
    for (const auto &entry : entries) {
        const auto item = entry.toObject();
        if (item["insertTextFormat"].toInt() == 2) continue;
        const auto label = item["label"].toString();
        const auto edit = item["textEdit"].toObject();
        const auto range = edit["range"].toObject();
        const auto first = range["start"].toObject();
        const auto last = range["end"].toObject();
        CompletionItem completion{label.trimmed(), item["detail"].toString(),
            edit["newText"].toString(item["insertText"].toString(label.trimmed()))};
        if (first["line"].isDouble() && first["line"] == last["line"]) {
            completion.line = first["line"].toInt();
            completion.start = first["character"].toInt(-1);
            completion.end = last["character"].toInt(-1);
        }
        if (completion.label.isEmpty() || completion.insertion.isEmpty()) continue;
        items.append(std::move(completion));
        if (items.size() == 60) break;
    }
    return items;
}
}

Completion::Completion() {
    QObject::connect(&process_, &QProcess::started, &process_, [this] { initialize(); });
    QObject::connect(&process_, &QProcess::readyReadStandardOutput, &process_, [this] { read(); });
    QObject::connect(&process_, &QProcess::readyReadStandardError, &process_, [this] {
        process_.readAllStandardError();
    });
    QObject::connect(&process_, &QProcess::stateChanged, &process_, [this](QProcess::ProcessState state) {
        if (state != QProcess::NotRunning) return;
        ready_ = false;
        initializationId_ = 0;
        input_.clear();
        inFlight_.clear();
        queued_.reset();
        for (auto &document : documents_) document.opened = false;
    });
}

Completion::~Completion() { stop(); }

bool Completion::available() const { return !QStandardPaths::findExecutable("clangd").isEmpty(); }

void Completion::configure(const QString &root, const QString &standard) {
    QString database;
    for (const auto &directory : {root, QDir(root).filePath(".classic-build/cmake"), QDir(root).filePath("build")}) {
        if (!QFileInfo(QDir(directory).filePath("compile_commands.json")).isFile()) continue;
        database = directory;
        break;
    }
    if (root_ == root && standard_ == standard && database_ == database) return;
    stop();
    if (root_ != root) documents_.clear();
    root_ = root;
    standard_ = standard;
    database_ = database;
    if (!documents_.isEmpty() && available()) start();
}

void Completion::update(const QString &path, const QString &text) {
    if (auto it = documents_.find(path); it != documents_.end()) {
        if (it->text == text) return;
        it->text = text;
        ++it->version;
        it->changed = true;
    } else {
        documents_.insert(path, Document{text});
        if (process_.state() == QProcess::NotRunning && !root_.isEmpty() && available()) start();
    }
}

void Completion::close(const QString &path) {
    auto it = documents_.find(path);
    if (it == documents_.end()) return;
    if (ready_ && it->opened) notify("textDocument/didClose", {{"textDocument", QJsonObject{{"uri", uri(path)}}}});
    documents_.erase(it);
    if (queued_ && queued_->path == path) queued_.reset();
}

void Completion::request(const QString &path, int line, int column, Reply reply) {
    if (!documents_.contains(path) || root_.isEmpty()) return;
    if (process_.state() == QProcess::NotRunning && !available()) return;
    queued_ = Request{path, line, column, std::move(reply)};
    if (process_.state() == QProcess::NotRunning) start();
    else dispatch();
}

void Completion::start() {
    process_.setWorkingDirectory(root_);
    QStringList arguments{"--background-index", "--header-insertion=never", "--log=error"};
    if (!database_.isEmpty()) arguments.append("--compile-commands-dir=" + database_);
    process_.start("clangd", arguments);
}

void Completion::initialize() {
    initializationId_ = nextId_++;
    QJsonObject params{
        {"rootUri", uri(root_)},
        {"capabilities", QJsonObject{{"general", QJsonObject{{"positionEncodings", QJsonArray{"utf-16"}}}}}},
        {"initializationOptions", QJsonObject{{"fallbackFlags", QJsonArray{"-std=" + standard_}}}}
    };
    write({{"id", initializationId_}, {"method", "initialize"}, {"params", params}});
}

void Completion::synchronize() {
    for (auto it = documents_.begin(); it != documents_.end(); ++it) {
        auto &document = it.value();
        if (!document.opened) {
            const auto language = QFileInfo(it.key()).suffix().compare("c", Qt::CaseInsensitive) == 0 ? "c" : "cpp";
            notify("textDocument/didOpen", {{"textDocument", QJsonObject{
                {"uri", uri(it.key())}, {"languageId", language},
                {"version", document.version}, {"text", document.text}}}});
            document.opened = true;
        } else if (document.changed) {
            notify("textDocument/didChange", {
                {"textDocument", QJsonObject{{"uri", uri(it.key())}, {"version", document.version}}},
                {"contentChanges", QJsonArray{QJsonObject{{"text", document.text}}}}
            });
        }
        document.changed = false;
    }
}

void Completion::dispatch() {
    if (!ready_ || !queued_) return;
    synchronize();
    // The editor only needs the latest request. Cancel previous work before submitting the new cursor position.
    for (const int id : inFlight_.keys()) notify("$/cancelRequest", {{"id", id}});
    inFlight_.clear();
    auto request = std::exchange(queued_, std::nullopt).value();
    const int id = nextId_++;
    write({{"id", id}, {"method", "textDocument/completion"}, {"params", QJsonObject{
        {"textDocument", QJsonObject{{"uri", uri(request.path)}}},
        {"position", QJsonObject{{"line", request.line}, {"character", request.column}}}
    }}});
    inFlight_.insert(id, std::move(request));
}

void Completion::receive(const QJsonObject &message) {
    const auto idValue = message["id"];
    if (idValue.isUndefined()) return;
    if (message.contains("method")) {
        write({{"id", idValue}, {"error", QJsonObject{{"code", -32601}, {"message", "Method not supported"}}}});
        return;
    }
    const int id = idValue.toInt();
    if (initializationId_ && id == initializationId_) {
        if (!message.contains("result")) {
            process_.kill();
            return;
        }
        initializationId_ = 0;
        notify("initialized");
        ready_ = true;
        synchronize();
        dispatch();
    } else if (auto it = inFlight_.find(id); it != inFlight_.end()) {
        auto request = std::move(it.value());
        inFlight_.erase(it);
        request.reply(parseItems(message["result"]));
    }
}

void Completion::read() {
    input_ += process_.readAllStandardOutput();
    while (true) {
        const auto split = input_.indexOf("\r\n\r\n");
        if (split < 0) return;
        qsizetype length = -1;
        for (const auto &line : input_.left(split).split('\n')) {
            const auto colon = line.indexOf(':');
            if (colon >= 0 && line.left(colon).trimmed().toLower() == "content-length")
                length = line.mid(colon + 1).trimmed().toLongLong();
        }
        if (length <= 0 || length > 64 * 1024 * 1024) {
            process_.kill();
            return;
        }
        const auto body = split + 4;
        if (input_.size() - body < length) return;
        const auto message = QJsonDocument::fromJson(input_.mid(body, length)).object();
        input_.remove(0, body + length);
        receive(message);
    }
}

void Completion::write(const QJsonObject &message) {
    auto packet = message;
    packet.insert("jsonrpc", "2.0");
    const auto payload = QJsonDocument(packet).toJson(QJsonDocument::Compact);
    process_.write("Content-Length: " + QByteArray::number(payload.size()) + "\r\n\r\n" + payload);
}

void Completion::notify(const QString &method, const QJsonObject &params) {
    write({{"method", method}, {"params", params}});
}

void Completion::stop() {
    queued_.reset();
    inFlight_.clear();
    if (process_.state() == QProcess::NotRunning) return;
    process_.terminate();
    if (!process_.waitForFinished(250)) {
        process_.kill();
        process_.waitForFinished(250);
    }
}
