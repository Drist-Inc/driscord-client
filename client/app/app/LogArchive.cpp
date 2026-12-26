#include "app/LogArchive.h"
#include "storage/DocumentFiles.h"

#include <QCoreApplication>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <config.hpp>
#include <zlib.h>

#include <array>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
#include <unistd.h>
#endif

namespace {
    Q_LOGGING_CATEGORY(logArchiveLog, "driscord.log_export")
    constexpr qint64 kChunkBytes = 64 * 1024;
    constexpr qint64 kMaxInputBytes = std::numeric_limits<quint32>::max() - 1;
    constexpr qint64 kMaxZipBytes = driscord::message_config::kLogReportBytes;
    constexpr qint64 kEntryLimit = kMaxZipBytes - 64 * 1024;
    constexpr quint16 kDescriptorFlag = 8 | 0x800;

    struct Entry {
        QByteArray name;
        quint32 offset;
        quint32 size = 0;
        quint32 compressed = 0;
        quint32 crc = 0;
        quint16 time = 0;
        quint16 date = 0;
    };

    template<class Read>
    std::expected<void, LogArchiveError> appendEntry(QSaveFile& output,
                                                     QDataStream& stream,
                                                     const QString& filename,
                                                     QDateTime modified,
                                                     Read read,
                                                     std::vector<Entry>& entries) {
        const QByteArray name = filename.toUtf8();
        if (name.size() > 255 || output.pos() > kEntryLimit - 46 - name.size())
            return std::unexpected(LogArchiveError::TooLarge);
        if (!modified.isValid() || modified.date().year() < 1980 || modified.date().year() > 2107)
            modified = QDateTime(QDate(1980, 1, 1), QTime(0, 0));
        const QTime clock = modified.time();
        const QDate day = modified.date();
        Entry entry{name, static_cast<quint32>(output.pos())};
        entry.time = (clock.hour() << 11) | (clock.minute() << 5) | (clock.second() / 2);
        entry.date = ((day.year() - 1980) << 9) | (day.month() << 5) | day.day();
        z_stream zip{};
        if (deflateInit2(&zip, Z_BEST_SPEED, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
            return std::unexpected(LogArchiveError::WriteFailed);
        const std::unique_ptr<z_stream, decltype(&deflateEnd)> cleanup(&zip, deflateEnd);
        stream << quint32(0x04034b50) << quint16(20) << kDescriptorFlag << quint16(8) << entry.time << entry.date
               << quint32(0) << quint32(0) << quint32(0) << quint16(name.size()) << quint16(0);
        if (output.write(name) != name.size())
            return std::unexpected(LogArchiveError::WriteFailed);
        const qint64 dataOffset = output.pos();
        std::array<unsigned char, kChunkBytes> compressed{};
        for (;;) {
            auto bytes = read();
            if (!bytes)
                return std::unexpected(bytes.error());
            if (bytes->size() > kMaxInputBytes - entry.size)
                return std::unexpected(LogArchiveError::TooLarge);
            entry.size += bytes->size();
            entry.crc = crc32(entry.crc, reinterpret_cast<const Bytef*>(bytes->constData()), bytes->size());
            zip.next_in = reinterpret_cast<Bytef*>(bytes->data());
            zip.avail_in = bytes->size();
            int status;
            do {
                zip.next_out = compressed.data();
                zip.avail_out = compressed.size();
                status = deflate(&zip, bytes->isEmpty() ? Z_FINISH : Z_NO_FLUSH);
                if (status != Z_OK && status != Z_STREAM_END)
                    return std::unexpected(LogArchiveError::WriteFailed);
                const auto count = static_cast<qint64>(compressed.size() - zip.avail_out);
                if (count > kEntryLimit - output.pos() - 16)
                    return std::unexpected(LogArchiveError::TooLarge);
                if (output.write(reinterpret_cast<const char*>(compressed.data()), count) != count)
                    return std::unexpected(LogArchiveError::WriteFailed);
            } while (status != Z_STREAM_END && (zip.avail_out == 0 || bytes->isEmpty()));
            if (bytes->isEmpty())
                break;
        }
        entry.compressed = output.pos() - dataOffset;
        stream << quint32(0x08074b50) << entry.crc << entry.compressed << entry.size;
        entries.push_back(std::move(entry));
        return {};
    }

    std::expected<void, LogArchiveError>
    appendFile(QSaveFile& output, QDataStream& stream, const QFileInfo& info, std::vector<Entry>& entries) {
        QFile input(info.absoluteFilePath());
        if (!input.open(QIODevice::ReadOnly))
            return std::unexpected(LogArchiveError::Unreadable);
        qint64 remaining = input.size();
        if (remaining < 0 || remaining > kMaxInputBytes)
            return std::unexpected(LogArchiveError::TooLarge);
        return appendEntry(
            output,
            stream,
            info.fileName(),
            info.lastModified(),
            [&]() -> std::expected<QByteArray, LogArchiveError> {
                if (!remaining)
                    return QByteArray{};
                auto bytes = input.read(qMin(remaining, kChunkBytes));
                if (bytes.isEmpty())
                    return std::unexpected(LogArchiveError::Unreadable);
                remaining -= bytes.size();
                return bytes;
            },
            entries);
    }

    QString outcome(const std::expected<void, LogArchiveError>& result) {
        if (result)
            return QStringLiteral("included");
        return result.error() == LogArchiveError::TooLarge ? QStringLiteral("omitted: size limit")
                                                           : QStringLiteral("omitted: unreadable or collection failed");
    }

    std::expected<void, LogArchiveError>
    keepOptional(QSaveFile& output, qint64 start, const std::expected<void, LogArchiveError>& result) {
        if (result)
            return {};
        if (result.error() == LogArchiveError::WriteFailed || !output.resize(start) || !output.seek(start))
            return std::unexpected(LogArchiveError::WriteFailed);
        return {};
    }
} // namespace

std::expected<void, LogArchiveError> writeLogArchive(const QString& directory, const QString& destination) {
    const QDir logs(directory);
    std::vector<QFileInfo> files;
    for (const auto* name : {"driscord.log", "driscord.previous.log", "driscord.stderr.log"}) {
        QFileInfo info(logs.filePath(QLatin1StringView(name)));
        if (info.exists() && info.isFile() && !info.isSymLink())
            files.push_back(std::move(info));
    }
    if (files.empty())
        return std::unexpected(LogArchiveError::NoLogs);
    const QFileInfo startup(logs.filePath(QStringLiteral("startup.json")));
    if (startup.exists() && startup.isFile() && !startup.isSymLink())
        files.push_back(startup);

    QSaveFile output(destination);
    if (!output.open(QIODevice::WriteOnly))
        return std::unexpected(LogArchiveError::WriteFailed);
    QDataStream stream(&output);
    stream.setByteOrder(QDataStream::LittleEndian);
    std::vector<Entry> entries;
    for (const auto& info : files) {
        if (auto result = appendFile(output, stream, info, entries); !result)
            return result;
    }
    QStringList report{QStringLiteral("Diagnostic archive limit: %1 bytes").arg(kMaxZipBytes),
                       QStringLiteral("Crash collection includes the newest report from each source.")};
    const auto collect = [&](const QDir& source,
                             const QStringList& patterns,
                             const QString& label) -> std::expected<void, LogArchiveError> {
        const auto candidates = source.entryInfoList(patterns, QDir::Files | QDir::NoSymLinks, QDir::Time);
        if (candidates.isEmpty()) {
            report << label + QStringLiteral(": no accessible reports");
            return {};
        }
        const auto& info = candidates.front();
        const auto start = output.pos();
        const auto result = appendFile(output, stream, info, entries);
        report << QStringLiteral("%1: %2; %3; older reports omitted: %4")
                      .arg(label, info.fileName(), outcome(result))
                      .arg(candidates.size() - 1);
        return keepOptional(output, start, result);
    };
    if (auto result = collect(logs,
                              {QStringLiteral("driscord-crash-*.dmp"),
                               QStringLiteral("driscord-crash-*.core"),
                               QStringLiteral("driscord-crash-*.ips"),
                               QStringLiteral("driscord-crash-*.crash")},
                              QStringLiteral("local"));
        !result)
        return result;
#if defined(Q_OS_MACOS)
    if (auto result = collect(QDir(QDir::homePath() + QStringLiteral("/Library/Logs/DiagnosticReports")),
                              {QStringLiteral("driscord_client-*.ips"),
                               QStringLiteral("driscord_client-*.crash"),
                               QStringLiteral("driscord_client_*.ips"),
                               QStringLiteral("driscord_client_*.crash")},
                              QStringLiteral("macOS"));
        !result)
        return result;
#elif defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    const QString coredumpctl = QStandardPaths::findExecutable(QStringLiteral("coredumpctl"));
    if (coredumpctl.isEmpty()) {
        report << QStringLiteral("systemd: coredumpctl unavailable");
    } else {
        QProcess core;
        core.setStandardErrorFile(QProcess::nullDevice());
        const QFileInfo executable(QCoreApplication::applicationFilePath());
        const bool appImage =
            qEnvironmentVariableIsSet("APPIMAGE") && executable.fileName() == QStringLiteral("driscord_client");
        const QString match = appImage ? QStringLiteral("COREDUMP_COMM=driscord_client")
                                       : QStringLiteral("COREDUMP_EXE=") + executable.canonicalFilePath();
        core.start(coredumpctl,
                   {QStringLiteral("--no-pager"),
                    QStringLiteral("--since=-14days"),
                    QStringLiteral("dump"),
                    match,
                    QStringLiteral("COREDUMP_UID=%1").arg(getuid())});
        const bool started = core.waitForStarted(1000);
        QElapsedTimer elapsed;
        elapsed.start();
        const auto start = output.pos();
        const auto coreName = entries.back().name == "driscord-crash-systemd.core"
                                  ? QStringLiteral("driscord-crash-systemd-collected.core")
                                  : QStringLiteral("driscord-crash-systemd.core");
        const auto result = appendEntry(
            output,
            stream,
            coreName,
            QDateTime::currentDateTime(),
            [&]() -> std::expected<QByteArray, LogArchiveError> {
                for (;;) {
                    if (!started || elapsed.elapsed() > 30000)
                        return std::unexpected(LogArchiveError::Unreadable);
                    auto bytes = core.read(kChunkBytes);
                    if (!bytes.isEmpty())
                        return bytes;
                    if (core.state() == QProcess::NotRunning) {
                        if (core.exitStatus() == QProcess::NormalExit && core.exitCode() == 0)
                            return QByteArray{};
                        return std::unexpected(LogArchiveError::Unreadable);
                    }
                    core.waitForReadyRead(100);
                }
            },
            entries);
        if (core.state() != QProcess::NotRunning) {
            core.kill();
            core.waitForFinished(1000);
        }
        report << QStringLiteral("systemd (own executable, own uid, last 14 days): ") + outcome(result);
        if (auto kept = keepOptional(output, start, result); !kept)
            return kept;
    }
#endif
    QByteArray status = (report.join('\n') + '\n').toUtf8();
    if (auto result = appendEntry(
            output,
            stream,
            QStringLiteral("diagnostics.txt"),
            QDateTime::currentDateTime(),
            [&]() -> std::expected<QByteArray, LogArchiveError> { return std::exchange(status, {}); },
            entries);
        !result)
        return result;
    const qint64 centralOffset = output.pos();
    for (const auto& entry : entries) {
        stream << quint32(0x02014b50) << quint16(20) << quint16(20) << kDescriptorFlag << quint16(8) << entry.time
               << entry.date << entry.crc << entry.compressed << entry.size << quint16(entry.name.size()) << quint16(0)
               << quint16(0) << quint16(0) << quint16(0) << quint32(0) << entry.offset;
        if (output.write(entry.name) != entry.name.size())
            return std::unexpected(LogArchiveError::WriteFailed);
    }
    const qint64 centralSize = output.pos() - centralOffset;
    if (output.pos() > kMaxZipBytes - 22)
        return std::unexpected(LogArchiveError::TooLarge);
    stream << quint32(0x06054b50) << quint16(0) << quint16(0) << quint16(entries.size()) << quint16(entries.size())
           << quint32(centralSize) << quint32(centralOffset) << quint16(0);
    if (stream.status() != QDataStream::Ok || !output.commit())
        return std::unexpected(LogArchiveError::WriteFailed);
    return {};
}

std::expected<void, LogArchiveError> saveLogArchive(const QString& archive, const QString& destination) {
    QFile input(archive);
    if (!input.open(QIODevice::ReadOnly)) {
        qCWarning(logArchiveLog) << "[log_export] phase=save stage=read_archive code="
                                 << static_cast<int>(input.error());
        return std::unexpected(LogArchiveError::Unreadable);
    }
    const auto output = document_files::openSave(destination);
    if (!output) {
        qCWarning(logArchiveLog) << "[log_export] phase=save stage=open_destination";
        return std::unexpected(LogArchiveError::WriteFailed);
    }
    while (!input.atEnd()) {
        const QByteArray bytes = input.read(kChunkBytes);
        if (bytes.isEmpty()) {
            qCWarning(logArchiveLog) << "[log_export] phase=save stage=read_archive code="
                                     << static_cast<int>(input.error());
            return std::unexpected(LogArchiveError::Unreadable);
        }
        if ((*output)->write(bytes) != bytes.size()) {
            qCWarning(logArchiveLog) << "[log_export] phase=save stage=write_destination code="
                                     << static_cast<int>((*output)->error());
            return std::unexpected(LogArchiveError::WriteFailed);
        }
    }
    if (!document_files::finishSave(**output)) {
        qCWarning(logArchiveLog) << "[log_export] phase=save stage=finish_destination code="
                                 << static_cast<int>((*output)->error());
        return std::unexpected(LogArchiveError::WriteFailed);
    }
    return {};
}
