#pragma once

#include "api/JsonDecoder.h"
#include "api/gen/schemas.hpp"
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>
#include <cstdint>
#include <vector>

class Session;
class EncryptedCache;

class SessionCache final : public QObject {
    Q_OBJECT
public:
    SessionCache(Session* session, EncryptedCache* cache, QObject* parent = nullptr);
    void start();
    void flush();

private:
    void restoreCatalogue();
    void restoreServer();
    void restoreConversation();
    void save();
    void scheduleSave();
    void invalidate(const QString& identity);
    void invalidateConversation(const handlers::MessageLocation& location);
    void touchRecent(const handlers::MessageLocation& location);
    void invalidateServer(qint64 server);
    bool current(quint64 generation) const;

    Session* m_session;
    EncryptedCache* m_cache;
    JsonDecoder m_codec;
    QTimer m_save;
    QHash<QString, std::uint64_t> m_writes;
    QHash<QString, QByteArray> m_hashes;
    std::vector<handlers::MessageLocation> m_recent;
    QSet<qint64> m_invalidServers;
    bool m_catalogueReady = false;
    quint64 m_generation = 0;
    std::uint64_t m_conversation = 0;
    std::uint64_t m_navigation = 0;
};
