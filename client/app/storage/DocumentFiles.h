#pragma once

#include <QString>
#include <expected>
#include <memory>
#include <optional>

class QFile;
class QFileDevice;
class QUrl;

namespace document_files {
    enum class CopyError
    {
        Read,
        Write,
    };

    struct FileInfo {
        QString path;
        QString name;
        qint64 size = 0;
    };

    std::optional<QString> path(const QUrl& url);
    std::expected<FileInfo, QString> info(const QUrl& url);
    std::expected<std::unique_ptr<QFile>, QString> openRead(const QString& path);
    std::expected<std::unique_ptr<QFileDevice>, QString> openSave(const QString& path);
    std::expected<void, QString> finishSave(QFileDevice& file);
    std::expected<void, CopyError> copy(const QString& source, const QString& destination);
} // namespace document_files
