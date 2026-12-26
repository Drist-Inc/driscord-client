#include "storage/DocumentFiles.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QSaveFile>
#include <QUrl>

#ifdef Q_OS_ANDROID
#include <QCoreApplication>
#include <QJniEnvironment>
#include <QJniObject>
#include <unistd.h>
#endif

namespace {
    Q_LOGGING_CATEGORY(documentFilesLog, "driscord.document")
#ifdef Q_OS_ANDROID
    bool isContent(const QString& path) { return QUrl(path).scheme() == QLatin1StringView("content"); }

    QJniObject contentResolver() {
        const QJniObject context = QNativeInterface::QAndroidApplication::context();
        return context.callObjectMethod("getContentResolver", "()Landroid/content/ContentResolver;");
    }

    QJniObject documentUri(const QString& path) {
        return QJniObject::callStaticObjectMethod("android/net/Uri",
                                                  "parse",
                                                  "(Ljava/lang/String;)Landroid/net/Uri;",
                                                  QJniObject::fromString(path).object());
    }

    std::expected<QJniObject, QString> openAndroidDocument(const QString& path, const QString& mode) {
        const auto descriptor =
            contentResolver().callObjectMethod("openFileDescriptor",
                                               "(Landroid/net/Uri;Ljava/lang/String;)Landroid/os/ParcelFileDescriptor;",
                                               documentUri(path).object(),
                                               QJniObject::fromString(mode).object());
        QJniEnvironment environment;
        if (environment.checkAndClearExceptions() || !descriptor.isValid()) {
            qCWarning(documentFilesLog) << "[document] stage=open_descriptor result=unavailable";
            return std::unexpected(QStringLiteral("Could not open the selected Android document"));
        }
        return descriptor;
    }

    std::expected<int, QString> openDescriptor(const QString& path, const QString& mode) {
        const auto descriptor = openAndroidDocument(path, mode);
        if (!descriptor)
            return std::unexpected(descriptor.error());
        const auto fd = descriptor->callMethod<std::expected<jint, jthrowable>>("detachFd", "()I");
        QJniEnvironment environment;
        if (!fd) {
            qCWarning(documentFilesLog) << "[document] stage=detach_descriptor result=java_exception";
            environment->DeleteLocalRef(fd.error());
            descriptor->callMethod<void>("close", "()V");
            return std::unexpected(QStringLiteral("Could not access the selected Android document"));
        }
        if (*fd < 0) {
            qCWarning(documentFilesLog) << "[document] stage=detach_descriptor result=invalid";
            return std::unexpected(QStringLiteral("Could not access the selected Android document"));
        }
        return *fd;
    }

    std::expected<document_files::FileInfo, QString> contentInfo(const QString& path) {
        const auto cursor =
            contentResolver().callObjectMethod("query",
                                               "(Landroid/net/Uri;[Ljava/lang/String;Ljava/lang/String;[Ljava/lang/"
                                               "String;Ljava/lang/String;)Landroid/database/Cursor;",
                                               documentUri(path).object(),
                                               static_cast<jobjectArray>(nullptr),
                                               static_cast<jstring>(nullptr),
                                               static_cast<jobjectArray>(nullptr),
                                               static_cast<jstring>(nullptr));
        QJniEnvironment environment;
        if (environment.checkAndClearExceptions() || !cursor.isValid())
            return std::unexpected(QStringLiteral("Could not inspect the selected Android document"));
        document_files::FileInfo result{path, {}, -1};
        if (cursor.callMethod<jboolean>("moveToFirst", "()Z")) {
            const jint name = cursor.callMethod<jint>("getColumnIndex",
                                                      "(Ljava/lang/String;)I",
                                                      QJniObject::fromString(QStringLiteral("_display_name")).object());
            const jint size = cursor.callMethod<jint>("getColumnIndex",
                                                      "(Ljava/lang/String;)I",
                                                      QJniObject::fromString(QStringLiteral("_size")).object());
            if (name >= 0)
                result.name = cursor.callObjectMethod("getString", "(I)Ljava/lang/String;", name).toString();
            if (size >= 0 && !cursor.callMethod<jboolean>("isNull", "(I)Z", size))
                result.size = cursor.callMethod<jlong>("getLong", "(I)J", size);
        }
        cursor.callMethod<void>("close", "()V");
        if (environment.checkAndClearExceptions())
            return std::unexpected(QStringLiteral("Could not inspect the selected Android document"));
        if (result.size < 0) {
            if (const auto descriptor = openAndroidDocument(path, QStringLiteral("r"))) {
                const auto size = descriptor->callMethod<std::expected<jlong, jthrowable>>("getStatSize", "()J");
                descriptor->callMethod<void>("close", "()V");
                if (size)
                    result.size = *size;
                else
                    environment->DeleteLocalRef(size.error());
            }
        }
        if (result.name.isEmpty() || result.size < 0)
            return std::unexpected(QStringLiteral("The selected Android document has no readable name or size"));
        return result;
    }
#endif

    std::expected<void, QString> openFile(QFile& file, QIODevice::OpenMode mode) {
#ifdef Q_OS_ANDROID
        if (isContent(file.fileName())) {
            const auto fd = openDescriptor(file.fileName(),
                                           mode == QIODevice::ReadOnly ? QStringLiteral("r") : QStringLiteral("wt"));
            if (!fd)
                return std::unexpected(fd.error());
            if (!file.open(*fd, mode, QFileDevice::AutoCloseHandle)) {
                qCWarning(documentFilesLog)
                    << "[document] stage=open_file_descriptor code=" << static_cast<int>(file.error());
                ::close(*fd);
                return std::unexpected(file.errorString());
            }
            return {};
        }
#endif
        if (!file.open(mode)) {
            qCWarning(documentFilesLog) << "[document] stage=open_local_file code=" << static_cast<int>(file.error());
            return std::unexpected(file.errorString());
        }
        return {};
    }
} // namespace

std::optional<QString> document_files::path(const QUrl& url) {
    if (url.isLocalFile() && !url.toLocalFile().isEmpty())
        return url.toLocalFile();
#ifdef Q_OS_ANDROID
    if (url.isValid() && url.scheme() == QLatin1StringView("content") && !url.host().isEmpty())
        return url.toString(QUrl::FullyEncoded);
#endif
    return std::nullopt;
}

std::expected<document_files::FileInfo, QString> document_files::info(const QUrl& url) {
    const auto selected = path(url);
    if (!selected)
        return std::unexpected(QStringLiteral("The selected URL is not a readable document"));
#ifdef Q_OS_ANDROID
    if (isContent(*selected))
        return contentInfo(*selected);
#endif
    const QFileInfo file(*selected);
    return FileInfo{file.absoluteFilePath(), file.fileName(), file.size()};
}

std::expected<std::unique_ptr<QFile>, QString> document_files::openRead(const QString& path) {
    auto file = std::make_unique<QFile>(path);
    if (const auto opened = openFile(*file, QIODevice::ReadOnly); !opened)
        return std::unexpected(opened.error());
    return file;
}

std::expected<std::unique_ptr<QFileDevice>, QString> document_files::openSave(const QString& path) {
#ifdef Q_OS_ANDROID
    if (isContent(path)) {
        auto file = std::make_unique<QFile>(path);
        if (const auto opened = openFile(*file, QIODevice::WriteOnly); !opened)
            return std::unexpected(opened.error());
        return std::unique_ptr<QFileDevice>(std::move(file));
    }
#endif
    QDir().mkpath(QFileInfo(path).absolutePath());
    auto file = std::make_unique<QSaveFile>(path);
    if (!file->open(QIODevice::WriteOnly)) {
        qCWarning(documentFilesLog) << "[document] stage=open_local_destination code="
                                    << static_cast<int>(file->error());
        return std::unexpected(file->errorString());
    }
    return std::unique_ptr<QFileDevice>(std::move(file));
}

std::expected<void, QString> document_files::finishSave(QFileDevice& file) {
    if (auto* atomic = qobject_cast<QSaveFile*>(&file)) {
        if (!atomic->commit())
            return std::unexpected(atomic->errorString());
    } else {
        if (!file.flush())
            return std::unexpected(file.errorString());
        file.close();
    }
    return {};
}

std::expected<void, document_files::CopyError> document_files::copy(const QString& source, const QString& destination) {
    const auto input = openRead(source);
    if (!input)
        return std::unexpected(CopyError::Read);
    const auto output = openSave(destination);
    if (!output)
        return std::unexpected(CopyError::Write);
    constexpr qint64 kChunkBytes = 64 * 1024;
    while (!(*input)->atEnd()) {
        const QByteArray bytes = (*input)->read(kChunkBytes);
        if (bytes.isEmpty())
            return std::unexpected(CopyError::Read);
        if ((*output)->write(bytes) != bytes.size())
            return std::unexpected(CopyError::Write);
    }
    if (!finishSave(**output))
        return std::unexpected(CopyError::Write);
    return {};
}
