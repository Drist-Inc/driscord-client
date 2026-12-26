#pragma once

#include "mocks/MockProperty.h"

#include <QObject>
#include <QString>
#include <QUrl>

class MockLogExporter final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy WRITE setBusy NOTIFY changed)
    Q_PROPERTY(bool failed READ failed WRITE setFailed NOTIFY changed)
    Q_PROPERTY(bool telemetryAvailable READ telemetryAvailable WRITE setTelemetryAvailable NOTIFY changed)
    Q_PROPERTY(bool telemetryEnabled READ telemetryEnabled WRITE setTelemetryEnabled NOTIFY changed)
    Q_PROPERTY(bool mediaTelemetryEnabled READ mediaTelemetryEnabled WRITE setMediaTelemetryEnabled NOTIFY changed)
    Q_PROPERTY(QString statusText READ statusText WRITE setStatusText NOTIFY changed)
    Q_PROPERTY(QUrl suggestedFile READ suggestedFile CONSTANT)
    Q_PROPERTY(QString sentDescription MEMBER m_sentDescription NOTIFY changed)
    Q_PROPERTY(int sendCount MEMBER m_sendCount NOTIFY changed)
    Q_PROPERTY(int prepareCount READ prepareCount NOTIFY changed)
    Q_PROPERTY(int discardCount READ discardCount NOTIFY changed)
    Q_PROPERTY(QUrl savedFile READ savedFile NOTIFY changed)

    MOCK_PROPERTY(bool, busy, setBusy, changed, false)
    MOCK_PROPERTY(bool, failed, setFailed, changed, false)
    MOCK_PROPERTY(bool, telemetryAvailable, setTelemetryAvailable, changed, false)
    MOCK_PROPERTY(bool, telemetryEnabled, setTelemetryEnabled, changed, false)
    MOCK_PROPERTY(bool, mediaTelemetryEnabled, setMediaTelemetryEnabled, changed, false)
    MOCK_PROPERTY(QString, statusText, setStatusText, changed, {})

public:
    QUrl suggestedFile() const { return QUrl(QStringLiteral("file:///tmp/driscord-logs-test.zip")); }
    int prepareCount() const { return m_prepares; }
    int discardCount() const { return m_discards; }
    QUrl savedFile() const { return m_saved; }

    Q_INVOKABLE void sendToAdmin(const QString& description) {
        ++m_sendCount;
        m_sentDescription = description;
        busy_ = true;
        emit changed();
    }
    Q_INVOKABLE void finishSend(bool success) {
        busy_ = false;
        failed_ = !success;
        emit changed();
        if (success)
            emit sent();
    }
    Q_INVOKABLE void prepare() {
        ++m_prepares;
        busy_ = true;
        statusText_ = QStringLiteral("Preparing logs");
        emit changed();
    }
    Q_INVOKABLE void save(const QUrl& destination) {
        m_saved = destination;
        busy_ = false;
        emit changed();
    }
    Q_INVOKABLE void discard() {
        ++m_discards;
        busy_ = false;
        statusText_.clear();
        emit changed();
    }
    Q_INVOKABLE void ready() {
        statusText_.clear();
        emit changed();
        emit archiveReady();
    }

    void reset() {
        busy_ = false;
        failed_ = false;
        telemetryAvailable_ = false;
        telemetryEnabled_ = false;
        mediaTelemetryEnabled_ = false;
        statusText_.clear();
        m_prepares = 0;
        m_sendCount = 0;
        m_sentDescription.clear();
        m_discards = 0;
        m_saved.clear();
        emit changed();
    }

signals:
    void changed();
    void archiveReady();
    void sent();

private:
    QString m_sentDescription;
    int m_sendCount = 0;
    int m_prepares = 0;
    int m_discards = 0;
    QUrl m_saved;
};
