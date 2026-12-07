#pragma once

#include <QObject>
#include <QProcess>

struct BuildPlan {
    QString directory;
    QString executable;
    QList<QPair<QString, QStringList>> commands;
#ifdef Q_OS_WIN
    QString nativeArguments;
#endif
};

QStringList cmakeConfigureArguments(const QString &source, const QString &build);

class Builder final : public QObject {
    Q_OBJECT
public:
    explicit Builder(QObject *parent = nullptr);
    ~Builder() override;
    void start(const BuildPlan &plan);
    void cancel();
    bool busy() const { return busy_; }

Q_SIGNALS:
    void output(const QString &text);
    void completed(bool successful, const QString &executable);

private:
    void next();
    void complete(bool successful);
    QProcess process_;
    BuildPlan plan_;
    qsizetype command_ = 0;
    bool busy_ = false;
    bool cancelled_ = false;
#ifdef Q_OS_WIN
    void *job_ = nullptr;
    void closeJob();
#endif
};
