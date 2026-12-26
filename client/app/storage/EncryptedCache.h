#pragma once

#include "config.hpp"
#include <QByteArray>
#include <QObject>
#include <QString>
#include <functional>
#include <memory>

class QThread;

// Account-scoped, disposable data. The caller supplies a key from SecretStore;
// this class never derives one from account data or persists it beside the data.
class EncryptedCache final : public QObject {
    Q_OBJECT
public:
    enum class Kind
    {
        Metadata,
        Avatar
    };
    enum class Status
    {
        Hit,
        Miss,
        Disabled,
        Rejected,
        IoError,
        Stale,
        Stored,
        Removed
    };
    struct ReadResult {
        Status status = Status::Miss;
        QByteArray bytes;
    };
    using ReadCallback = std::function<void(ReadResult)>;
    using Completion = std::function<void(Status)>;

    explicit EncryptedCache(QString root,
                            QObject* parent = nullptr,
                            qint64 metadataQuota = driscord::client_config::kAccountMetadataCacheBytes,
                            qint64 avatarQuota = driscord::client_config::kAccountAvatarCacheBytes);
    ~EncryptedCache() override;

    static QString accountNamespace(const QString& origin, const QString& profile, const QString& accountId);
    bool activate(QString accountNamespace, QByteArray key);
    void deactivate();
    bool enabled() const;
    QString namespaceToken() const;
    quint64 generation() const;

    // Callbacks are always queued to receiver's event loop. A revoked generation
    // returns Stale, never bytes from the previous account.
    void read(Kind kind, QString identity, QObject* receiver, ReadCallback done);
    void write(Kind kind, QString identity, QByteArray bytes, QObject* receiver = nullptr, Completion done = {});
    void remove(Kind kind, QString identity, QObject* receiver = nullptr, Completion done = {});
    // Revokes the active namespace immediately, then removes it on the same
    // serial worker as writes. Older jobs cannot recreate the removed directory.
    void erase(QString accountNamespace, QObject* receiver = nullptr, Completion done = {});

signals:
    void stateChanged();

private:
    struct State;
    std::shared_ptr<State> m_state;
    QThread* m_thread;
    QObject* m_worker;
    QString m_namespace;
    QByteArray m_key;
};
