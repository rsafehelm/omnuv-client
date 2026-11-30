// Installed Windows clients keep logs and crash dumps under LocalAppData.
#pragma once

#include <QDir>
#include <QStandardPaths>
#include <QDebug>

inline QString omnuvInstalledLogDir()
{
    const auto root = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (!root.isEmpty()) {
        const auto path = QDir(root).filePath(QStringLiteral("Omnuv"));
        if (QDir().mkpath(path)) return path;
        qWarning() << "Omnuv could not create the log directory" << path;
    } else {
        qWarning() << "Omnuv could not locate the user's local data directory";
    }
    return QDir::tempPath();
}
