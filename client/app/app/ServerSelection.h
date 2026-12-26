#pragma once
#include <QElapsedTimer>
#include <QHash>
#include <QHostAddress>
#include <QObject>
#include <QVariantList>
#include <memory>
#include <optional>

class ServerRoute;
class QNetworkAccessManager;

class ServerSelection final : public QObject {
    Q_OBJECT
public:
    ServerSelection(QString apiBaseUrl,
                    QString settingsGroup,
                    std::shared_ptr<ServerRoute> route,
                    QNetworkAccessManager* network,
                    QObject* parent);
    void start();
    bool available() const;
    QString selection() const;
    QVariantList options() const;
    void select(const QString& id);
    void checkAvailability();
    void retryAutomaticRoute();

signals:
    void routeReady();
    void addressChanged();
    void optionsChanged();
    void selectionChanged();
    void retryDue();

private:
    void announceReady();
    void refreshServerDirectory();
    bool applyServerDirectory(const QByteArray& document);
    void useServerAddress(const QHostAddress& address);
    void probeServers(bool measureLatency);

    struct ServerOption {
        QString id;
        QString label;
        QHostAddress address;
        QString region;
        int index = 0;
        bool operator==(const ServerOption&) const = default;
    };
    struct ServerLatencySample {
        qint64 atMs;
        qint64 latencyMs;
    };
    struct ServerProbeResult {
        enum class State
        {
            Unknown,
            Available,
            Unreachable,
        };
        State state = State::Unknown;
        QList<ServerLatencySample> samples;
    };
    QHostAddress selectedServerAddress() const;
    int serverRegionIndex(const ServerOption& server) const;

    const QString m_apiBaseUrl;
    const QString m_serverSettingsGroup;
    const std::shared_ptr<ServerRoute> m_serverRoute;
    QNetworkAccessManager* m_network;
    QNetworkAccessManager* m_serverDirectoryNetwork = nullptr;
    bool m_ready = false;
    bool m_serverProbeInProgress = false;
    bool m_serverDirectoryInProgress = false;
    quint64 m_serverDirectoryRevision = 0;
    QElapsedTimer m_serverProbeClock;
    std::optional<qint64> m_lastServerLatencyProbeMs;
    QList<ServerOption> m_serverOptions;
    QHash<QHostAddress, ServerProbeResult> m_serverProbes;
    QString m_serverPreference;
};
