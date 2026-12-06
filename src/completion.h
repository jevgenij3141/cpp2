#pragma once

#include <QJsonObject>
#include <QMap>
#include <QProcess>
#include <functional>
#include <optional>

struct CompletionItem {
    QString label;
    QString detail;
    QString insertion;
    int line = -1;
    int start = -1;
    int end = -1;
};

class Completion final {
public:
    using Reply = std::function<void(QList<CompletionItem>)>;

    Completion();
    ~Completion();
    bool available() const;
    void configure(const QString &root, const QString &standard);
    void update(const QString &path, const QString &text);
    void close(const QString &path);
    void request(const QString &path, int line, int column, Reply reply);

private:
    struct Document {
        QString text;
        int version = 1;
        bool opened = false;
        bool changed = true;
    };
    struct Request {
        QString path;
        int line;
        int column;
        Reply reply;
    };

    void stop();
    void start();
    void read();
    void receive(const QJsonObject &message);
    void write(const QJsonObject &message);
    void notify(const QString &method, const QJsonObject &params = {});
    void initialize();
    void synchronize();
    void dispatch();

    QProcess process_;
    QByteArray input_;
    QString root_;
    QString standard_;
    QString database_;
    QMap<QString, Document> documents_;
    QMap<int, Request> inFlight_;
    std::optional<Request> queued_;
    int nextId_ = 1;
    int initializationId_ = 0;
    bool ready_ = false;
};
