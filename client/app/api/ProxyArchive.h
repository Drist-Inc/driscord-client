#pragma once

#include <QByteArray>
#include <QString>

namespace proxy_archive {
    // The caller verifies the archive digest and provides a new, private staging directory.
    [[nodiscard]] bool extract(const QString& archivePath,
                               const QString& filename,
                               const QString& installDir,
                               const QByteArray& executableSha256);
} // namespace proxy_archive
