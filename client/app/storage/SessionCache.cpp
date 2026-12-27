#include "storage/SessionCache.h"
#include "api/gen_support.hpp"
#include "data/UserDirectory.h"
#include "session/Session.h"
#include "storage/EncryptedCache.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QPointer>
#include <QSet>
#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

namespace {
    struct Catalogue {
        std::vector<handlers::ServerSummary> servers;
        std::vector<handlers::DirectConversation> directs;
        std::vector<handlers::PrivateConversation> groups;
        std::vector<handlers::User> users;
        handlers::MessageLocation location;
        std::optional<handlers::ServerId> selected_server;
        std::optional<handlers::ChannelId> selected_channel;
        std::optional<std::vector<handlers::MessageLocation>> recent;
    };
    struct Conversation {
        handlers::MessageLocation location;
        handlers::MessagePage page;
        std::vector<handlers::User> users;
    };

    QString conversationKey(const handlers::MessageLocation& where) {
        if (where.server_id && where.channel_id)
            return QStringLiteral("chat/channel/%1/%2").arg(where.server_id->value).arg(where.channel_id->value);
        if (where.user_id)
            return QStringLiteral("chat/direct/%1").arg(where.user_id->value);
        if (where.conversation_id)
            return QStringLiteral("chat/group/%1").arg(where.conversation_id->value);
        return {};
    }

    std::vector<handlers::User> profiles(Session* session, const std::vector<handlers::Message>& messages) {
        QSet<qint64> ids;
        ids.insert(session->profile()->id());
        for (const auto& message : messages) {
            ids.insert(message.author_id.value);
            if (message.reply_to && message.reply_to->author_id)
                ids.insert(message.reply_to->author_id->value);
            if (message.actor_id)
                ids.insert(message.actor_id->value);
        }
        for (const auto& conversation : session->messages()->core().conversations())
            ids.insert(conversation.user_id.value);
        std::vector<handlers::User> result;
        for (const auto id : ids)
            if (const auto* user = session->users()->cache().find(handlers::UserId{id}))
                result.push_back(*user);
        return result;
    }

    void restoreProfiles(Session* session, const std::vector<handlers::User>& users) {
        for (const auto& user : users) session->users()->cache().restore(user);
    }

    template<class T>
    QByteArray encode(const T& value) {
        return QByteArray::fromStdString(driscord::api::write(value));
    }
} // namespace

SessionCache::SessionCache(Session* session, EncryptedCache* cache, QObject* parent)
    : QObject(parent)
    , m_session(session)
    , m_cache(cache)
    , m_codec(*this) {
    m_save.setSingleShot(true);
    m_save.setInterval(250);
    connect(&m_save, &QTimer::timeout, this, &SessionCache::save);
    const auto changed = [this] { scheduleSave(); };
    connect(session->directory(), &Directory::serversChanged, this, changed);
    connect(session->directory(), &Directory::cardsChanged, this, changed);
    connect(session->directory(), &Directory::rolesChanged, this, changed);
    connect(session->directory(), &Directory::selectionChanged, this, [this] {
        ++m_navigation;
        restoreServer();
        scheduleSave();
    });
    connect(session, &Session::contentChanged, this, [this] { ++m_navigation; });
    connect(session->messages(), &Messages::historyInvalidated, this, [this](const handlers::MessageLocation& where) {
        invalidateConversation(where);
        scheduleSave();
    });
    connect(session->messages(), &Messages::groupRemoved, this, [this](int id) {
        handlers::MessageLocation where;
        where.conversation_id = handlers::ConversationId{id};
        invalidateConversation(where);
        scheduleSave();
    });
    connect(session->directory(), &Directory::serverInvalidated, this, &SessionCache::invalidateServer);
    connect(session->messages(), &Messages::conversationChanged, this, changed);
    connect(session->messages(), &Messages::conversationsChanged, this, changed);
    connect(session->users(), &UserDirectory::changed, this, changed);
    connect(session->messages(), &Messages::placeChanged, this, [this] {
        ++m_navigation;
        restoreConversation();
        scheduleSave();
    });
}

bool SessionCache::current(quint64 generation) const {
    return !m_session->ended() && m_cache->enabled() && m_cache->generation() == generation;
}

void SessionCache::start() {
    if (!m_cache->enabled() || m_generation == m_cache->generation())
        return;
    m_generation = m_cache->generation();
    m_catalogueReady = false;
    m_invalidServers.clear();
    m_codec.cancel();
    m_hashes.clear();
    m_writes.clear();
    restoreCatalogue();
}

void SessionCache::restoreCatalogue() {
    const auto generation = m_generation;
    const auto navigation = m_navigation;
    m_cache->read(
        EncryptedCache::Kind::Metadata,
        QStringLiteral("catalogue"),
        this,
        [this, generation, navigation](EncryptedCache::ReadResult result) {
            if (!current(generation))
                return;
            if (result.status != EncryptedCache::Status::Hit) {
                m_catalogueReady = true;
                m_hashes.remove(QStringLiteral("catalogue"));
                scheduleSave();
                return;
            }
            const bool accepted = m_codec.submit(
                result.bytes.size(),
                [self = QPointer(this), generation, navigation, bytes = std::move(result.bytes)] {
                    auto value = driscord::api::parse<Catalogue>(std::string_view(bytes.constData(), bytes.size()));
                    return [self, generation, navigation, value = std::move(value)] {
                        if (!self || !self->current(generation))
                            return;
                        self->m_catalogueReady = true;
                        self->scheduleSave();
                        if (!value) {
                            self->invalidate(QStringLiteral("catalogue"));
                            return;
                        }
                        auto* session = self->m_session;
                        // Model hydration emits the same selection/place signals
                        // as navigation. Capture the user's eligibility before
                        // those synchronous callbacks advance m_navigation.
                        const bool restoreRoute =
                            self->m_navigation == navigation && session->content() == Session::Content::Home;
                        auto& directory = session->directory()->core();
                        // The live catalogue is authoritative even if disk finishes later.
                        self->m_recent.clear();
                        for (const auto& where : value->recent.value_or(std::vector<handlers::MessageLocation>{})) {
                            if (!driscord::messages::valid_location(where) ||
                                std::ranges::find(self->m_recent, where) != self->m_recent.end())
                                continue;
                            if (self->m_invalidServers.contains(where.server_id ? where.server_id->value : 0) ||
                                self->m_recent.size() >= driscord::message_config::kCachedConversations) {
                                self->invalidate(conversationKey(where));
                                continue;
                            }
                            self->m_recent.push_back(where);
                        }
                        const auto cachedServers = value->servers;
                        directory.restore_servers(std::move(value->servers));
                        if (!directory.restored()) {
                            for (const auto& server : cachedServers)
                                if (!directory.server(server.id))
                                    self->invalidateServer(server.id.value);
                            const auto recent = self->m_recent;
                            for (const auto& where : recent)
                                if (where.server_id && !directory.server(*where.server_id))
                                    self->invalidateServer(where.server_id->value);
                        }
                        restoreProfiles(session, value->users);
                        session->messages()->core().restore_conversations(value->directs, value->groups);
                        if (!restoreRoute)
                            return;
                        if (value->selected_server && directory.server(*value->selected_server)) {
                            session->restoreSelection(value->selected_server, value->selected_channel);
                        } else if (value->location.user_id) {
                            session->openDirect(static_cast<int>(value->location.user_id->value));
                        } else if (value->location.conversation_id) {
                            session->openGroup(static_cast<int>(value->location.conversation_id->value));
                        }
                    };
                });
            if (!accepted)
                QTimer::singleShot(50, this, &SessionCache::restoreCatalogue);
        });
}

void SessionCache::restoreServer() {
    if (!m_cache->enabled())
        return;
    const auto selected = m_session->directory()->core().selection().server;
    if (!selected)
        return;
    const auto generation = m_generation;
    m_cache->read(EncryptedCache::Kind::Metadata,
                  QStringLiteral("server/%1").arg(selected->value),
                  this,
                  [this, generation, selected](EncryptedCache::ReadResult result) {
                      if (!current(generation))
                          return;
                      if (result.status != EncryptedCache::Status::Hit) {
                          m_hashes.remove(QStringLiteral("server/%1").arg(selected->value));
                          scheduleSave();
                          return;
                      }
                      m_codec.submit(result.bytes.size(),
                                     [self = QPointer(this), generation, selected, bytes = std::move(result.bytes)] {
                                         auto value = driscord::api::parse<handlers::Server>(
                                             std::string_view(bytes.constData(), bytes.size()));
                                         return [self, generation, selected, value = std::move(value)] {
                                             if (!self || !self->current(generation))
                                                 return;
                                             if (!value || value->id != *selected) {
                                                 self->invalidate(QStringLiteral("server/%1").arg(selected->value));
                                                 return;
                                             }
                                             self->m_session->directory()->core().restore_server(*value);
                                         };
                                     });
                  });
}

void SessionCache::restoreConversation() {
    ++m_conversation;
    if (!m_cache->enabled() || m_session->messages()->core().thread_root())
        return;
    const auto where = m_session->messages()->core().location();
    const auto key = conversationKey(where);
    if (key.isEmpty())
        return;
    const auto generation = m_generation;
    const auto request = m_conversation;
    m_cache->read(EncryptedCache::Kind::Metadata,
                  key,
                  this,
                  [this, generation, request, where](EncryptedCache::ReadResult result) {
                      if (!current(generation) || request != m_conversation)
                          return;
                      if (result.status != EncryptedCache::Status::Hit) {
                          m_hashes.remove(conversationKey(where));
                          scheduleSave();
                          return;
                      }
                      m_codec.submit(
                          result.bytes.size(),
                          [self = QPointer(this), generation, request, where, bytes = std::move(result.bytes)] {
                              auto value =
                                  driscord::api::parse<Conversation>(std::string_view(bytes.constData(), bytes.size()));
                              return [self, generation, request, where, value = std::move(value)] {
                                  if (!self || !self->current(generation) || request != self->m_conversation)
                                      return;
                                  if (!value || value->location != where) {
                                      self->invalidate(conversationKey(where));
                                      return;
                                  }
                                  restoreProfiles(self->m_session, value->users);
                                  if (self->m_session->messages()->core().restore(where, std::move(value->page))) {
                                      self->touchRecent(where);
                                      self->scheduleSave();
                                  }
                              };
                          });
                  });
}

void SessionCache::flush() {
    m_save.stop();
    save();
}

void SessionCache::save() {
    if (!current(m_generation) || m_session->restoring() || !m_catalogueReady)
        return;
    auto& directory = m_session->directory()->core();
    auto& messages = m_session->messages()->core();
    const auto where = messages.location();
    if (!messages.restored() && driscord::messages::valid_location(where))
        touchRecent(where);

    Catalogue catalogue{directory.servers(),
                        messages.conversations(),
                        messages.groups(),
                        profiles(m_session, {}),
                        where,
                        directory.selection().server,
                        directory.selection().channel,
                        m_recent};
    // Commit the encrypted recent-window index before any window it names.
    // A crash may leave an unused index entry, never an unindexed history blob.
    if (directory.restored())
        return;
    std::optional<handlers::Server> document;
    if (const auto* shown = directory.document(); shown && directory.confirmed(shown->id))
        document = *shown;
    std::optional<Conversation> conversation;
    if (auto page = messages.cached_page()) {
        auto users = profiles(m_session, page->messages);
        conversation = Conversation{where, std::move(*page), std::move(users)};
    }
    const QString catalogueId = QStringLiteral("catalogue");
    const QString documentId = document ? QStringLiteral("server/%1").arg(document->id.value) : QString();
    const QString chatId = conversation ? conversationKey(where) : QString();
    QHash<QString, std::uint64_t> serials;
    for (const auto& id : {catalogueId, documentId, chatId})
        if (!id.isEmpty())
            serials.insert(id, ++m_writes[id]);
    const auto generation = m_generation;
    const bool accepted = m_codec.submit(
        driscord::client_config::kMetadataSnapshotBytes,
        [self = QPointer(this),
         catalogue = std::move(catalogue),
         document = std::move(document),
         conversation = std::move(conversation),
         catalogueId,
         documentId,
         chatId,
         serials,
         generation] {
            QHash<QString, QByteArray> encoded;
            encoded.insert(catalogueId, encode(catalogue));
            if (document)
                encoded.insert(documentId, encode(*document));
            if (conversation)
                encoded.insert(chatId, encode(*conversation));
            QHash<QString, QByteArray> hashes;
            for (auto it = encoded.cbegin(); it != encoded.cend(); ++it)
                hashes.insert(it.key(), QCryptographicHash::hash(it.value(), QCryptographicHash::Sha256));
            return [self, encoded = std::move(encoded), hashes, serials, generation, catalogueId]() mutable {
                if (!self || !self->current(generation) ||
                    self->m_writes.value(catalogueId) != serials.value(catalogueId))
                    return;
                const auto writeWindows = [self, encoded, hashes, serials, generation, catalogueId] {
                    if (!self || !self->current(generation))
                        return;
                    for (auto it = encoded.cbegin(); it != encoded.cend(); ++it) {
                        const auto id = it.key();
                        if (id == catalogueId || self->m_writes.value(id) != serials.value(id) ||
                            self->m_hashes.value(id) == hashes.value(id))
                            continue;
                        self->m_hashes.remove(id);
                        self->m_cache->write(EncryptedCache::Kind::Metadata,
                                             id,
                                             it.value(),
                                             self,
                                             [self, id, hashes, serials, generation](EncryptedCache::Status status) {
                                                 if (self && self->current(generation) &&
                                                     self->m_writes.value(id) == serials.value(id) &&
                                                     status == EncryptedCache::Status::Stored)
                                                     self->m_hashes.insert(id, hashes.value(id));
                                             });
                    }
                };
                if (self->m_hashes.value(catalogueId) == hashes.value(catalogueId)) {
                    writeWindows();
                    return;
                }
                self->m_hashes.remove(catalogueId);
                self->m_cache->write(
                    EncryptedCache::Kind::Metadata,
                    catalogueId,
                    encoded.value(catalogueId),
                    self,
                    [self, hashes, serials, generation, catalogueId, writeWindows](EncryptedCache::Status status) {
                        if (!self || !self->current(generation) ||
                            self->m_writes.value(catalogueId) != serials.value(catalogueId) ||
                            status != EncryptedCache::Status::Stored)
                            return;
                        self->m_hashes.insert(catalogueId, hashes.value(catalogueId));
                        writeWindows();
                    });
            };
        });
    if (!accepted)
        scheduleSave();
}

void SessionCache::invalidate(const QString& identity) {
    if (!current(m_generation) || identity.isEmpty())
        return;
    ++m_writes[identity];
    if (identity != QStringLiteral("catalogue"))
        ++m_writes[QStringLiteral("catalogue")];
    m_hashes.remove(identity);
    m_cache->remove(EncryptedCache::Kind::Metadata, identity);
}

void SessionCache::invalidateConversation(const handlers::MessageLocation& location) {
    invalidate(conversationKey(location));
    std::erase(m_recent, location);
}

void SessionCache::touchRecent(const handlers::MessageLocation& location) {
    std::erase(m_recent, location);
    m_recent.insert(m_recent.begin(), location);
    while (m_recent.size() > driscord::message_config::kCachedConversations) {
        const auto oldest = m_recent.back();
        m_recent.pop_back();
        invalidate(conversationKey(oldest));
    }
}

void SessionCache::invalidateServer(qint64 server) {
    m_invalidServers.insert(server);
    invalidate(QStringLiteral("server/%1").arg(server));
    std::erase_if(m_recent, [this, server](const auto& where) {
        if (!where.server_id || where.server_id->value != server)
            return false;
        invalidate(conversationKey(where));
        return true;
    });
    scheduleSave();
}

void SessionCache::scheduleSave() {
    if (!m_save.isActive())
        m_save.start();
}
