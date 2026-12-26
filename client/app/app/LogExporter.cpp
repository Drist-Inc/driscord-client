#include "app/LogExporter.h"
#include "api/gen/schemas.hpp"
#include "app/LogArchive.h"
#include "app/Notices.h"
#include "storage/DocumentFiles.h"

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFutureWatcher>
#include <QLoggingCategory>
#include <QPointer>
#include <QPromise>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThreadPool>

#ifdef Q_OS_WASM
#include <QFile>
#include <QFileDialog>
#endif

#include <utility>

namespace {
    Q_LOGGING_CATEGORY(logExporterLog, "driscord.log_export")
    const auto kArchiveName = QStringLiteral("driscord-logs.zip");
    using Prepared = std::expected<std::shared_ptr<QTemporaryDir>, LogArchiveError>;
    using Saved = std::expected<void, LogArchiveError>;

    bool telemetryPreference(const QString& key) {
        if (key.isEmpty())
            return false;
        const QSettings settings;
        const auto choice = settings.value(key);
        if (settings.status() != QSettings::NoError)
            return false;
        // Default on only when the account can save an opt-out.
        return choice.isValid() ? choice.toBool() : settings.isWritable();
    }
} // namespace

LogExporter::LogExporter(QString directory, QObject* parent)
    : QObject(parent)
    , m_directory(std::move(directory)) {}

LogExporter::~LogExporter() { releaseArchive(); }

void LogExporter::releaseArchive() {
    auto archive = std::exchange(m_archive, {});
    if (!archive)
        return;
    if (auto* pool = QThreadPool::globalInstance())
        pool->start([archive = std::move(archive)]() mutable { archive.reset(); });
}

bool LogExporter::telemetryEnabled() const { return telemetryPreference(m_telemetryKey); }

void LogExporter::setTelemetryEnabled(bool enabled) {
    if (!telemetryAvailable() || telemetryEnabled() == enabled)
        return;
    QSettings().setValue(m_telemetryKey, enabled);
    emit telemetryChanged();
}

bool LogExporter::mediaTelemetryEnabled() const { return telemetryPreference(m_mediaTelemetryKey); }

void LogExporter::setMediaTelemetryEnabled(bool enabled) {
    if (m_mediaTelemetryKey.isEmpty() || mediaTelemetryEnabled() == enabled)
        return;
    QSettings().setValue(m_mediaTelemetryKey, enabled);
    emit telemetryChanged();
}

void LogExporter::setTelemetryAccount(const QString& key) {
    if (m_telemetryKey == key)
        return;
    m_telemetryKey = key;
    m_mediaTelemetryKey = key.isEmpty() ? QString{} : key + QStringLiteral("/media");
    emit telemetryChanged();
}

bool LogExporter::busy() const {
    return m_state == State::Preparing || m_state == State::PreparingToSend || m_state == State::Sending ||
           m_state == State::Ready || m_state == State::Saving;
}

bool LogExporter::failed() const { return m_state == State::Error; }

QString LogExporter::statusText() const { return m_status; }

QUrl LogExporter::suggestedFile() const { return m_suggestedFile; }

void LogExporter::setSender(Sender sender) {
    m_sender = std::move(sender);
    if (!m_sender) {
        discard();
        if (m_state == State::Sending || m_state == State::PreparingToSend) {
            ++m_request;
            releaseArchive();
            m_description.clear();
            if (m_state == State::Sending)
                m_state = State::Idle;
            m_status.clear();
            emit changed();
        }
    }
}

void LogExporter::sendToAdmin(const QString& description) {
    if (busy() || !m_sender)
        return;
    m_description = description.trimmed();
    if (std::cmp_greater(m_description.toUcs4().size(), handlers::limits::kMessageCreateContent.max_length)) {
        m_state = State::Error;
        m_status =
            Notices::errorText({.fault = driscord::api::Fault::Refused, .code = "log_report_description_too_long"});
        emit changed();
        return;
    }
    prepareArchive(true);
}

void LogExporter::prepare() { prepareArchive(false); }

void LogExporter::prepareArchive(bool sending) {
    if (busy())
        return;
    qCInfo(logExporterLog) << "[log_export] event=prepare";
    const auto request = ++m_request;
    m_state = sending ? State::PreparingToSend : State::Preparing;
    m_status = tr("Preparing logs…");
    const QString name = QStringLiteral("driscord-logs-%1.zip")
                             .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")));
    m_suggestedFile =
        QUrl::fromLocalFile(QDir(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation)).filePath(name));
    emit changed();

    auto* watcher = new QFutureWatcher<Prepared>(this);
    connect(watcher, &QFutureWatcher<Prepared>::finished, this, [this, watcher, request] {
        const auto result = watcher->result();
        watcher->deleteLater();
        if (request != m_request) {
            m_state = State::Idle;
            emit changed();
            return;
        }
        if (!result) {
            fail(result.error());
            return;
        }
        m_archive = *result;
        if (m_state == State::PreparingToSend) {
            sendArchive();
            return;
        }
        m_state = State::Ready;
        m_status.clear();
        qCInfo(logExporterLog) << "[log_export] event=archive_ready";
        emit changed();
        emit archiveReady();
    });
    QPromise<Prepared> promise;
    watcher->setFuture(promise.future());
    const QString cacheDirectory = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    QThreadPool::globalInstance()->start(
        [directory = m_directory, cacheDirectory, promise = std::move(promise)]() mutable {
            promise.start();
            if (cacheDirectory.isEmpty() || !QDir().mkpath(cacheDirectory)) {
                qCWarning(logExporterLog) << "[log_export] phase=prepare stage=cache_directory";
                promise.addResult(Prepared(std::unexpected(LogArchiveError::WriteFailed)));
                promise.finish();
                return;
            }
            auto archive = std::make_shared<QTemporaryDir>(
                QDir(cacheDirectory).filePath(QStringLiteral("driscord-log-export-XXXXXX")));
            Prepared result = std::unexpected(LogArchiveError::WriteFailed);
            if (archive->isValid()) {
                const auto written = writeLogArchive(directory, archive->filePath(kArchiveName));
                if (written)
                    result = std::move(archive);
                else
                    result = std::unexpected(written.error());
            } else {
                qCWarning(logExporterLog) << "[log_export] phase=prepare stage=temporary_directory";
            }
            promise.addResult(std::move(result));
            promise.finish();
        });
}

void LogExporter::sendArchive() {
    m_state = State::Sending;
    m_status = tr("Sending logs to admin…");
    emit changed();
    m_sender(m_archive->filePath(kArchiveName),
             m_description,
             [guard = QPointer(this), request = m_request](Result result) {
                 const bool success = result.has_value();
                 if (!guard || guard->m_request != request)
                     return;
                 guard->releaseArchive();
                 guard->m_description.clear();
                 guard->m_state = success ? State::Saved : State::Error;
                 guard->m_status = success ? tr("Logs sent to admin.")
                                           : Notices::errorText(result.error(), tr("Could not send logs to admin"));
                 emit guard->changed();
                 if (success)
                     emit guard->sent();
             });
}

void LogExporter::save(const QUrl& destination) {
    if (m_state != State::Ready) {
        qCWarning(logExporterLog) << "[log_export] event=save_ignored state=" << static_cast<int>(m_state);
        return;
    }
#ifdef Q_OS_WASM
    Q_UNUSED(destination);
    QFile archive(m_archive->filePath(kArchiveName));
    const auto bytes = archive.open(QIODevice::ReadOnly) ? archive.readAll() : QByteArray{};
    if (bytes.isEmpty() || archive.error() != QFileDevice::NoError) {
        fail(LogArchiveError::Unreadable);
        return;
    }
    archive.close();
    QFileDialog::saveFileContent(bytes, m_suggestedFile.fileName());
    releaseArchive();
    m_state = State::Saved;
    m_status = tr("Logs saved.");
    emit changed();
#else
    const auto* kind = destination.isLocalFile()                              ? "file"
                       : destination.scheme() == QLatin1StringView("content") ? "document"
                                                                              : "unsupported";
    qCInfo(logExporterLog) << "[log_export] event=save destination=" << kind;
    const auto path = document_files::path(destination);
    if (!path) {
        fail(LogArchiveError::WriteFailed);
        return;
    }
    m_state = State::Saving;
    m_status = tr("Saving logs…");
    emit changed();
    auto* watcher = new QFutureWatcher<Saved>(this);
    connect(watcher, &QFutureWatcher<Saved>::finished, this, [this, watcher] {
        const auto result = watcher->result();
        watcher->deleteLater();
        releaseArchive();
        if (!result) {
            fail(result.error());
            return;
        }
        m_state = State::Saved;
        m_status = tr("Logs saved.");
        qCInfo(logExporterLog) << "[log_export] event=saved";
        emit changed();
    });
    QPromise<Saved> promise;
    watcher->setFuture(promise.future());
    QThreadPool::globalInstance()->start(
        [archive = m_archive, destination = *path, promise = std::move(promise)]() mutable {
            promise.start();
            promise.addResult(saveLogArchive(archive->filePath(kArchiveName), destination));
            promise.finish();
        });
#endif
}

void LogExporter::discard() {
    if (m_state != State::Ready && m_state != State::Preparing)
        return;
    qCInfo(logExporterLog) << "[log_export] event=discard state=" << static_cast<int>(m_state);
    ++m_request;
    releaseArchive();
    if (m_state == State::Ready)
        m_state = State::Idle;
    m_status.clear();
    emit changed();
}

void LogExporter::fail(LogArchiveError error) {
    qCWarning(logExporterLog) << "[log_export] event=failed state=" << static_cast<int>(m_state)
                              << "code=" << static_cast<int>(error);
    releaseArchive();
    m_state = State::Error;
    switch (error) {
        case LogArchiveError::NoLogs:
            m_status = tr("No client logs are available yet.");
            break;
        case LogArchiveError::Unreadable:
            m_status = tr("Could not read the client logs. Please try again.");
            break;
        case LogArchiveError::TooLarge:
            m_status = tr("The client logs are too large to export.");
            break;
        case LogArchiveError::WriteFailed:
            m_status = tr("Could not save the logs. Check the location and available space.");
            break;
    }
    emit changed();
}
