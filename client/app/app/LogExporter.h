#pragma once

#include "api/retry.hpp"
#include <QObject>
#include <QString>
#include <QUrl>
#include <QtQml/qqmlregistration.h>
#include <expected>
#include <functional>
#include <memory>

class QTemporaryDir;
enum class LogArchiveError;

class LogExporter final : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(LogExporter)
    QML_UNCREATABLE("Owned by Application")
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool telemetryEnabled READ telemetryEnabled WRITE setTelemetryEnabled NOTIFY telemetryChanged)
    Q_PROPERTY(
        bool mediaTelemetryEnabled READ mediaTelemetryEnabled WRITE setMediaTelemetryEnabled NOTIFY telemetryChanged)
    Q_PROPERTY(bool telemetryAvailable READ telemetryAvailable NOTIFY telemetryChanged)
    Q_PROPERTY(bool failed READ failed NOTIFY changed)
    Q_PROPERTY(QString statusText READ statusText NOTIFY changed)
    Q_PROPERTY(QUrl suggestedFile READ suggestedFile NOTIFY changed)

public:
    explicit LogExporter(QString directory, QObject* parent = nullptr);
    ~LogExporter() override;

    bool busy() const;
    bool telemetryAvailable() const { return !m_telemetryKey.isEmpty(); }
    bool telemetryEnabled() const;
    void setTelemetryEnabled(bool enabled);
    bool mediaTelemetryEnabled() const;
    void setMediaTelemetryEnabled(bool enabled);
    void setTelemetryAccount(const QString& key);
    bool failed() const;
    QString statusText() const;
    QUrl suggestedFile() const;

    using Result = std::expected<void, driscord::api::Failure>;
    using Sender = std::function<void(const QString&, const QString&, std::function<void(Result)>)>;
    void setSender(Sender sender);
    Q_INVOKABLE void sendToAdmin(const QString& description);
    Q_INVOKABLE void prepare();
    Q_INVOKABLE void save(const QUrl& destination);
    Q_INVOKABLE void discard();

signals:
    void telemetryChanged();
    void changed();
    void archiveReady();
    void sent();

private:
    enum class State
    {
        Idle,
        Preparing,
        PreparingToSend,
        Sending,
        Ready,
        Saving,
        Saved,
        Error,
    };

    void prepareArchive(bool sending);
    void sendArchive();
    void releaseArchive();
    void fail(LogArchiveError error);

    Sender m_sender;
    QString m_description;
    QString m_directory;
    QString m_telemetryKey;
    QString m_mediaTelemetryKey;
    State m_state = State::Idle;
    QString m_status;
    QUrl m_suggestedFile;
    unsigned int m_request = 0;
    std::shared_ptr<QTemporaryDir> m_archive;
};
