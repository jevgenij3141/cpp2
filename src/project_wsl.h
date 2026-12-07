#pragma once

#include <QDir>
#include <QStringList>

namespace projectWsl {
inline QString distribution(const QString &directory) {
#ifdef Q_OS_WIN
    // A project on a WSL share belongs to that distribution even when opened from Explorer.
    const auto path = QDir::fromNativeSeparators(directory);
    if (path.startsWith("//wsl.localhost/", Qt::CaseInsensitive) ||
        path.startsWith("//wsl$/", Qt::CaseInsensitive)) {
        const auto share = path.section('/', 3, 3);
        if (!share.isEmpty()) return share;
    }
    return qEnvironmentVariable("VISUAL_CPP2_WSL_DISTRO");
#else
    Q_UNUSED(directory);
    return {};
#endif
}

inline QStringList arguments(const QString &distribution, const QString &directory) {
    // wsl.exe --cd translates drive-letter paths and WSL UNC paths itself.
    return {"--distribution", distribution, "--cd", QDir::toNativeSeparators(directory)};
}
}
