#pragma once
#include "config.hpp"
#include "media/stats.hpp"
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

class StreamStatsSource;

class StreamStats : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QObject* call READ call WRITE setCall NOTIFY callChanged)
    Q_PROPERTY(QString key READ key WRITE setKey NOTIFY keyChanged)
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(int historyLength READ historyLength CONSTANT)
    Q_PROPERTY(int measuredKbps READ measuredKbps NOTIFY changed)
    Q_PROPERTY(double videoActualDelayMs READ videoActualDelayMs NOTIFY changed)
    Q_PROPERTY(double videoTargetDelayMs READ videoTargetDelayMs NOTIFY changed)
    Q_PROPERTY(double audioActualDelayMs READ audioActualDelayMs NOTIFY changed)
    Q_PROPERTY(double audioTargetDelayMs READ audioTargetDelayMs NOTIFY changed)
    Q_PROPERTY(double videoPacketsPerSecond READ videoPacketsPerSecond NOTIFY changed)
    Q_PROPERTY(double videoPacketsLostPerSecond READ videoPacketsLostPerSecond NOTIFY changed)
    Q_PROPERTY(double videoFramesDecodedPerSecond READ videoFramesDecodedPerSecond NOTIFY changed)
    Q_PROPERTY(double videoFramesReceivedPerSecond READ videoFramesReceivedPerSecond NOTIFY changed)
    Q_PROPERTY(double videoBufferOutputFps READ videoBufferOutputFps NOTIFY changed)
    Q_PROPERTY(double decodeMs READ decodeMs NOTIFY changed)
    Q_PROPERTY(double videoFramesDroppedPerSecond READ videoFramesDroppedPerSecond NOTIFY changed)
    Q_PROPERTY(double videoKeyFramesPerSecond READ videoKeyFramesPerSecond NOTIFY changed)
    Q_PROPERTY(double audioPacketsPerSecond READ audioPacketsPerSecond NOTIFY changed)
    Q_PROPERTY(double audioPacketsLostPerSecond READ audioPacketsLostPerSecond NOTIFY changed)
    Q_PROPERTY(double audioConcealedSamplesPerSecond READ audioConcealedSamplesPerSecond NOTIFY changed)
    Q_PROPERTY(QString videoDecoder READ videoDecoder NOTIFY changed)
    Q_PROPERTY(bool outgoing READ outgoing NOTIFY changed)
    Q_PROPERTY(QString videoCodec READ videoCodec NOTIFY changed)
    Q_PROPERTY(QString videoEncoder READ videoEncoder NOTIFY changed)
    Q_PROPERTY(bool hardwareEncoder READ hardwareEncoder NOTIFY changed)
    Q_PROPERTY(QString videoResolution READ videoResolution NOTIFY changed)
    Q_PROPERTY(QString decodedResolution READ decodedResolution NOTIFY changed)
    Q_PROPERTY(double videoFps READ videoFps NOTIFY changed)
    Q_PROPERTY(QString sourceResolution READ sourceResolution NOTIFY changed)
    Q_PROPERTY(double sourceFps READ sourceFps NOTIFY changed)
    Q_PROPERTY(bool videoSending READ videoSending NOTIFY changed)
    Q_PROPERTY(QString videoLimitation READ videoLimitation NOTIFY changed)
    Q_PROPERTY(double framesEncodedPerSecond READ framesEncodedPerSecond NOTIFY changed)
    Q_PROPERTY(double framesSentPerSecond READ framesSentPerSecond NOTIFY changed)
    Q_PROPERTY(double encodeMs READ encodeMs NOTIFY changed)
    Q_PROPERTY(double targetKbps READ targetKbps NOTIFY changed)
    Q_PROPERTY(QVariantList history READ history NOTIFY changed)
public:
    static constexpr int kRefreshMs = driscord::client_config::kStreamStatsRefreshMs;

    explicit StreamStats(QObject* parent = nullptr);

    QObject* call() const;
    void setCall(QObject* call);
    QString key() const;
    void setKey(const QString& key);
    bool active() const;
    void setActive(bool active);

    int historyLength() const;
    int measuredKbps() const;
    double videoActualDelayMs() const;
    double videoTargetDelayMs() const;
    double audioActualDelayMs() const;
    double audioTargetDelayMs() const;
    double videoPacketsPerSecond() const;
    double videoPacketsLostPerSecond() const;
    double videoFramesDecodedPerSecond() const;
    double videoFramesReceivedPerSecond() const;
    double videoBufferOutputFps() const;
    double decodeMs() const;
    double videoFramesDroppedPerSecond() const;
    double videoKeyFramesPerSecond() const;
    double audioPacketsPerSecond() const;
    double audioPacketsLostPerSecond() const;
    double audioConcealedSamplesPerSecond() const;
    QString videoDecoder() const;
    bool outgoing() const;
    QString videoCodec() const;
    QString videoEncoder() const;
    bool hardwareEncoder() const;
    QString videoResolution() const;
    QString decodedResolution() const;
    double videoFps() const;
    QString sourceResolution() const;
    double sourceFps() const;
    bool videoSending() const;
    QString videoLimitation() const;
    double framesEncodedPerSecond() const;
    double framesSentPerSecond() const;
    double encodeMs() const;
    double targetKbps() const;
    QVariantList history() const;

    Q_INVOKABLE QString delays(double actualMs, double targetMs) const;
    Q_INVOKABLE QString rates(double first, double second) const;
    Q_INVOKABLE void copyToClipboard() const;
    Q_INVOKABLE void copyToClipboard(bool outgoing) const;

signals:
    void callChanged();
    void keyChanged();
    void activeChanged();
    void changed();

private:
    void restart();
    void refresh();
    void show(driscord::media::ScreenStreamStats stats);
    QString textReport(bool outgoing) const;

    QPointer<QObject> m_call;
    StreamStatsSource* m_source = nullptr;
    QMetaObject::Connection m_callDestroyed;
    QString m_key;
    bool m_active = false;
    QTimer m_timer;
    driscord::media::ScreenStreamStats m_stats;
    QVariantList m_history;
};
