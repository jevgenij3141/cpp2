#include "build.h"

#include <QDir>
#include <signal.h>
#include <unistd.h>

Builder::Builder(QObject *parent) : QObject(parent) {
    process_.setChildProcessModifier([] { ::setpgid(0, 0); });
    process_.setProcessChannelMode(QProcess::MergedChannels);
    connect(&process_, &QProcess::readyReadStandardOutput, this, [this] {
        Q_EMIT output(QString::fromLocal8Bit(process_.readAllStandardOutput()));
    });
    connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        Q_EMIT output(process_.errorString() + '\n');
        complete(false);
    });
    connect(&process_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        if (cancelled_ || status != QProcess::NormalExit || code != 0) {
            Q_EMIT output(cancelled_ ? QString("\nBuild cancelled.\n") : QString("\nBuild failed (exit %1).\n").arg(code));
            complete(false);
        } else {
            next();
        }
    });
}

Builder::~Builder() {
    if (process_.state() != QProcess::NotRunning) {
        process_.disconnect(this);
        cancel();
        process_.waitForFinished(1500);
    }
}

void Builder::start(const BuildPlan &plan) {
    if (busy_) return;
    plan_ = plan;
    command_ = 0;
    cancelled_ = false;
    busy_ = true;
    process_.setWorkingDirectory(plan.directory);
    next();
}

void Builder::next() {
    if (command_ == plan_.commands.size()) {
        Q_EMIT output("\nBuild finished successfully.\n");
        complete(true);
        return;
    }
    const auto &[program, arguments] = plan_.commands.at(command_++);
    Q_EMIT output(QString("> %1 %2\n").arg(program, arguments.join(' ')));
    process_.start(program, arguments);
}

void Builder::cancel() {
    cancelled_ = true;
    const auto pid = process_.processId();
    if (pid > 0) ::kill(-static_cast<pid_t>(pid), SIGKILL);
    process_.kill();
}

void Builder::complete(bool successful) {
    busy_ = false;
    Q_EMIT completed(successful, plan_.executable);
}
