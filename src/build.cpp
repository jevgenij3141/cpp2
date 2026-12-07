#include "build.h"

#include <QDir>
#ifdef Q_OS_WIN
#include <QFileInfo>
#include <QStandardPaths>
#include <windows.h>
#else
#include <signal.h>
#include <unistd.h>
#endif

QStringList cmakeConfigureArguments(const QString &source, const QString &build) {
    QStringList arguments{"-S", source, "-B", build, "-DCMAKE_BUILD_TYPE=Debug"};
#ifdef Q_OS_WIN
    if (!QFileInfo::exists(QDir(build).filePath("CMakeCache.txt")) &&
        qEnvironmentVariableIsEmpty("CMAKE_GENERATOR") &&
        !QStandardPaths::findExecutable("ninja").isEmpty() &&
        !QStandardPaths::findExecutable("gcc").isEmpty() &&
        !QStandardPaths::findExecutable("g++").isEmpty()) {
        arguments += {"-G", "Ninja"};
        if (qEnvironmentVariableIsEmpty("CC")) arguments.append("-DCMAKE_C_COMPILER=gcc");
        if (qEnvironmentVariableIsEmpty("CXX")) arguments.append("-DCMAKE_CXX_COMPILER=g++");
    }
#endif
    return arguments;
}

Builder::Builder(QObject *parent) : QObject(parent) {
#ifdef Q_OS_WIN
    connect(&process_, &QProcess::started, this, [this] {
        job_ = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        const auto child = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE,
                                       static_cast<DWORD>(process_.processId()));
        if (!job_ || !child ||
            !SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) ||
            !AssignProcessToJobObject(job_, child))
            closeJob();
        if (child) CloseHandle(child);
    });
#else
    process_.setChildProcessModifier([] { ::setpgid(0, 0); });
#endif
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
#ifdef Q_OS_WIN
        closeJob();
#endif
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
#ifdef Q_OS_WIN
    closeJob();
#endif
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
#ifdef Q_OS_WIN
    process_.setNativeArguments(plan_.nativeArguments);
    if (!plan_.nativeArguments.isEmpty()) {
        Q_EMIT output(QString("> %1 %2\n").arg(program, plan_.nativeArguments));
        process_.start(program, QStringList{});
        return;
    }
#endif
    Q_EMIT output(QString("> %1 %2\n").arg(program, arguments.join(' ')));
    process_.start(program, arguments);
}

void Builder::cancel() {
    cancelled_ = true;
#ifdef Q_OS_WIN
    closeJob();
#else
    const auto pid = process_.processId();
    if (pid > 0) ::kill(-static_cast<pid_t>(pid), SIGKILL);
#endif
    process_.kill();
}

#ifdef Q_OS_WIN
void Builder::closeJob() {
    if (job_) CloseHandle(job_);
    job_ = nullptr;
}
#endif

void Builder::complete(bool successful) {
    busy_ = false;
    Q_EMIT completed(successful, plan_.executable);
}
