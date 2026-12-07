#pragma once

#include <QMap>
#include <QProcess>
#include <QSet>
#include <QVariantMap>
#include <functional>
#include <memory>

class XdebugSession;

class Debugger final : public QObject {
    Q_OBJECT
public:
    enum class State { Idle, Starting, Running, Paused, Stopping };
    explicit Debugger(QObject *parent = nullptr);
    ~Debugger() override;
    State state() const { return state_; }
    void start(const QString &program, const QString &directory, const QStringList &arguments,
               const QString &tty);
    void startPhp(const QString &php, const QString &script, const QString &directory, const QStringList &arguments);
    void listenForXdebug();
    bool phpActive() const;
    void setBreakpoints(const QSet<QString> &locations);
    void resume();
    void stepOver();
    void stepInto();
    void stepOut();
    void interrupt();
    void stop();
    void selectFrame(int level);
    void evaluate(const QString &expression, std::function<void(QString)> callback);

Q_SIGNALS:
    void stateChanged();
    void output(const QString &text);
    void locationChanged(const QString &file, int line);
    void variablesChanged(const QVariantList &variables);
    void stackChanged(const QVariantList &frames);

private:
    friend class XdebugSession;
    using Reply = std::function<void(bool, const QVariantMap &)>;
    void setState(State state);
    void send(const QString &command, Reply reply = {});
    void read();
    void handle(const QString &line);
    void synchronizeBreakpoints(const std::function<void()> &done);
    void execute(const QString &command);
    void refreshFrame(const QVariantMap &frame);
    void reset();

    QProcess process_;
    QByteArray buffer_;
    QString tty_;
    State state_ = State::Idle;
    int token_ = 0;
    QMap<int, Reply> replies_;
    QSet<QString> requested_;
    QMap<QString, QString> installed_;
    int frameRevision_ = 0;
    bool commandPending_ = false;
    std::unique_ptr<XdebugSession> xdebug_;
};
