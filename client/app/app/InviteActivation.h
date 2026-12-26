#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

#include <memory>
#include <optional>

class QLocalServer;
class QLocalSocket;
class QLockFile;
class QTimer;

class InviteActivation final : public QObject {
    Q_OBJECT
public:
    enum class Result
    {
        Launch,
        Delivered,
        Unavailable,
    };
    Q_ENUM(Result)

    InviteActivation(const QString& applicationDirectory,
                     const QString& profileName,
                     const QString& apiBaseUrl,
                     QObject* parent = nullptr);
    ~InviteActivation() override;

    static std::optional<QString> parseInvite(const QString& input, const QString& apiBaseUrl);

    QString serverName() const;
    QString lockFilePath() const;
    void start(const QString& code = {});
    void release();

signals:
    void finished(InviteActivation::Result result);
    void inviteReceived(const QString& code);
    void showRequested();

private:
    enum class State
    {
        Idle,
        Starting,
        Sending,
        Owner,
        Finished,
    };

    enum class Ownership
    {
        Acquired,
        Occupied,
        Failed,
    };

    void activate();
    Ownership acquireEndpoint();
    void becameOwner();
    void connectToOwner();
    void connectionFailed();
    void readResponse();
    void timedOut();
    void finishSending(Result result);
    void acceptConnections();

    const QByteArray m_endpointHash;
    const QString m_serverName;
    const QString m_lockFilePath;
    std::unique_ptr<QLockFile> m_lock;
    QLocalServer* m_server;
    QLocalSocket* m_socket;
    QTimer* m_deadline;
    QTimer* m_retry;
    State m_state = State::Idle;
    QString m_code;
    QByteArray m_response;
};
