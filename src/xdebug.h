#pragma once

#include <QDomDocument>
#include <QMap>
#include <QProcess>
#include <QTcpServer>
#include <QTimer>
#include <QVariant>
#include <functional>

class Debugger;

class XdebugSession final : public QObject {
public:
    explicit XdebugSession(Debugger &debugger);
    ~XdebugSession() override;

    bool active() const { return active_; }
    void start(const QString &php, const QString &script, const QString &directory, const QStringList &arguments);
    void listen();
    void execute(const QByteArray &command);
    void stop();
    void selectFrame(int level);
    void evaluate(const QString &expression, std::function<void(QString)> callback);

private:
    using Reply = std::function<void(const QDomElement &)>;
    bool openListener(quint16 port);
    void acceptConnection();
    void read();
    void handle(const QDomElement &packet);
    void send(const QByteArray &command, const QByteArray &options = {}, Reply reply = {});
    void syncBreakpoints();
    void refreshStack();
    void closeEngine();
    void finish();

    Debugger &debugger_;
    QTcpServer server_;
    QTcpSocket *socket_ = nullptr;
    QProcess process_;
    QTimer attachTimer_;
    QByteArray incoming_;
    QMap<int, Reply> replies_;
    QMap<QString, QByteArray> breakpoints_;
    QVariantList frames_;
    int transaction_ = 0;
    int level_ = 0;
    int frameRevision_ = 0;
    bool active_ = false;
    bool browser_ = false;
    bool initialized_ = false;
    bool connected_ = false;
};
