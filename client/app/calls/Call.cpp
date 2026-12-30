#include "calls/Call.h"
#include "app/Guarded.h"
#include "app/NetworkWatcher.h"
#include "app/Notices.h"
#include "call/room_events.hpp"
#include "calls/CallBackend.h"
#include "data/CountryRegion.h"
#include "data/Directory.h"
#include "data/UserDirectory.h"
#include "session/AuthManager.h"
#include "session/Profile.h"
#include "utils/log.hpp"
#include "utils/match.hpp"
#include <QDebug>
#include <QSet>
#include <chrono>
#include <utility>

namespace {
    namespace call = driscord::call;
    using ConnectionId = driscord::media::Kind;

    bool hasEnded(call::StreamFocus::Phase phase) {
        switch (phase) {
            case call::StreamFocus::Phase::Live:
                return false;
            case call::StreamFocus::Phase::Ended:
                return true;
        }
        LOG_ERROR() << "[call] a stream focused in an unknown phase" << static_cast<int>(phase);
        return false;
    }

    QString refusalNotice(driscord::call::WatchRejectReason reason) {
        switch (reason) {
            case driscord::call::WatchRejectReason::Capacity:
                return Call::tr("No free screen-stream slot. Stop watching another stream and try again.");
            case driscord::call::WatchRejectReason::NotStreaming:
                return Call::tr("This stream has already stopped.");
            case driscord::call::WatchRejectReason::UnknownPeer:
                return Call::tr("This stream is no longer available.");
        }
        LOG_ERROR() << "[call] watch refused for an unknown reason" << static_cast<int>(reason);
        return Call::tr("This stream is no longer available.");
    }

    std::string_view retryName(call::Retry why) {
        switch (why) {
            case call::Retry::FirstJoin:
                return "first_join";
            case call::Retry::Lost:
                return "lost";
            case call::Retry::ServerRestarting:
                return "server_restarting";
            case call::Retry::ServerUnavailable:
                return "server_unavailable";
            case call::Retry::Refused:
                return "refused";
            case call::Retry::NetworkChanged:
                return "network_changed";
            case call::Retry::TokenUnavailable:
                return "token_unavailable";
        }
        LOG_ERROR() << "[call] unknown retry reason" << static_cast<int>(why);
        return "unknown";
    }

    std::string_view endReasonName(call::EndReason why) {
        switch (why) {
            case call::EndReason::Left:
                return "left";
            case call::EndReason::SessionReplaced:
                return "session_replaced";
            case call::EndReason::Disconnected:
                return "disconnected";
            case call::EndReason::NoLongerAllowed:
                return "no_longer_allowed";
            case call::EndReason::TokenUnavailable:
                return "token_unavailable";
            case call::EndReason::Afk:
                return "afk";
        }
        LOG_ERROR() << "[call] unknown end reason" << static_cast<int>(why);
        return "unknown";
    }

    std::int64_t elapsedMs(std::chrono::steady_clock::time_point started) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started)
            .count();
    }

    QVariantMap statsOf(const call::CallStatsSnapshot& stats) {
        const auto connectionRegion = QString::fromStdString(stats.connection_region);
        const auto roomRegion = QString::fromStdString(stats.voice_server_region);
        QVariantList history;
        history.reserve(static_cast<qsizetype>(stats.history.size()));
        for (const auto& sample : stats.history) {
            history.append(QVariantMap{
                {QStringLiteral("t"), static_cast<qint64>(sample.at_ms)},
                {QStringLiteral("rtt"), sample.rtt_ms.value_or(-1)},
            });
        }
        return {
            {QStringLiteral("avgRttMs"), stats.avg_rtt_ms.value_or(-1)},
            {QStringLiteral("lastRttMs"), stats.last_rtt_ms.value_or(-1)},
            {QStringLiteral("rttHistory"), history},
            {QStringLiteral("packetsLost"), static_cast<qint64>(stats.packets_lost)},
            {QStringLiteral("remoteVoiceTracks"), static_cast<int>(stats.remote_tracks)},
            {QStringLiteral("connectionServerName"), QString::fromStdString(stats.connection_server_name)},
            {QStringLiteral("connectionRegion"), connectionRegion},
            {QStringLiteral("connectionRegionName"), country_region::name(connectionRegion)},
            {QStringLiteral("connectionRegionFlag"), country_region::flagSource(connectionRegion)},
            {QStringLiteral("connectionServerIndex"), stats.connection_server_index},
            {QStringLiteral("voiceServerRegion"), roomRegion},
            {QStringLiteral("voiceServerRegionName"), country_region::name(roomRegion)},
            {QStringLiteral("voiceServerRegionFlag"), country_region::flagSource(roomRegion)},
            {QStringLiteral("screenEncoder"), QString::fromStdString(stats.screen_encoder)},
            {QStringLiteral("screenEncoderHardware"), stats.screen_encoder_hardware},
        };
    }
} // namespace

Call::Call(CallBackend* backend,
           AuthManager* auth,
           Directory* directory,
           UserDirectory* users,
           Profile* profile,
           Notices* notices,
           driscord::call::CallId id,
           handlers::ServerId serverId,
           handlers::ChannelId channelId,
           QObject* parent,
           std::optional<handlers::PrivateCall> privateCall,
           int spaceRoomId,
           handlers::ChannelId spaceChannelId)
    : QObject(parent)
    , m_backend(backend)
    , m_auth(auth)
    , m_directory(directory)
    , m_users(users)
    , m_profile(profile)
    , m_notices(notices)
    , m_id(id)
    , m_serverId(serverId)
    , m_channelId(channelId)
    , m_privateCall(std::move(privateCall))
    , m_spaceRoomId(spaceRoomId)
    , m_spaceChannelId(spaceChannelId)
    , m_privateVersion(m_privateCall ? m_privateCall->version : 0)
    , m_ringing(m_privateCall && m_privateCall->state == handlers::PrivateCallState::Ringing)
    , m_serverName(m_privateCall ? tr("Private call") : directory->serverName(serverId))
    , m_channelName(m_privateCall ? tr("Private call")
                                  : directory->channelName(spaceChannelId.value > 0 ? spaceChannelId : channelId))
    , m_participants(new Participants(this))
    , m_tiles(new Tiles(m_participants, this))
    , m_permissions({
          .refresh = [this] { m_directory->core().refresh_permissions(m_serverId); },
          .leave = [this] { leave(); },
          .publish =
              [this](call::CallPermissions::Publishing rights, bool reconnect) {
                  m_backend->setPublishingPermissions(m_id, rights.speak, rights.video, rights.stream, reconnect);
              },
          .changed = [this] { emit permissionsChanged(); },
      }) {
    LOG_INFO() << "call.join phase=connecting reason=first_join attempt=0";
    connect(m_backend, &CallBackend::stateChanged, this, &Call::onState);
    connect(m_backend, &CallBackend::participantUpdated, this, &Call::onRow);
    connect(m_backend, &CallBackend::participantLeft, this, &Call::onLeft);
    connect(m_backend, &CallBackend::watchRejected, this, &Call::onWatchRejected);
    connect(m_backend, &CallBackend::peerVideoChanged, this, [this](call::CallId call, std::string key, bool disabled) {
        if (call != m_id || ended())
            return;
        const auto participantKey = QString::fromStdString(key);
        if (disabled)
            m_disabledPeerVideos.insert(participantKey);
        else
            m_disabledPeerVideos.remove(participantKey);
        emit peerVideoChanged(participantKey);
    });
    connect(m_backend, &CallBackend::speakingChanged, this, &Call::onSpeakingChanged);
    connect(m_backend, &CallBackend::statsChanged, this, &Call::onStats);
    connect(m_backend, &CallBackend::focusChanged, this, &Call::onFocus);
    connect(m_backend, &CallBackend::tokenNeeded, this, &Call::onTokenNeeded);
    connect(m_backend,
            &CallBackend::activityPreviewDemandChanged,
            this,
            [this](call::CallId call, const QString& activity, bool requested) {
                if (call != m_id || ended() || m_leaving)
                    return;
                emit activityPreviewDemandChanged(activity, requested);
            });
    connect(m_directory, &Directory::serversChanged, this, &Call::onServersChanged);
    connect(m_directory, &Directory::serversChanged, this, &Call::updateMedia);
    connect(m_directory, &Directory::voiceChannelsChanged, this, &Call::updateMedia);
    connect(m_directory, &Directory::voiceChannelsChanged, this, &Call::onVoiceChannelsChanged);
    connect(m_directory, &Directory::rolesChanged, this, &Call::updatePermissions);
    connect(m_profile, &Profile::changed, this, &Call::showOwnIdentity);
    connect(m_users, &UserDirectory::changed, this, &Call::onUserChanged);
#ifndef Q_OS_WASM
    auto* network = new NetworkWatcher(this);
    connect(network, &NetworkWatcher::changed, this, [this] {
        if (m_state != State::Ended && !m_leaving) {
            if (!m_privateCall)
                m_directory->core().refresh_permissions(m_serverId, true);
            m_backend->networkChanged(m_id);
        }
    });
#endif
    updatePermissions();
    updateMedia();
}

void Call::leave() {
    if (m_leaving || ended())
        return;
    m_leaving = true;
    ++m_tokenRequest;
    m_backend->leave(m_id);
}
void Call::retryNow() {
    if (!m_leaving && !ended())
        m_backend->retryNow(m_id);
}
void Call::joinStream(const QString& key) { m_backend->setWatching(m_id, key, call::WatchChange::Switch); }
void Call::watchAlongside(const QString& key) { m_backend->setWatching(m_id, key, call::WatchChange::Add); }
void Call::leaveStreams() {
    QStringList keys;
    for (int row = 0; row < m_participants->rowCount(); ++row) {
        const auto index = m_participants->index(row);
        if (!index.data(Participants::IsYouRole).toBool() && index.data(Participants::StreamingRole).toBool() &&
            index.data(Participants::KeyRole).toString() != m_pictureInPictureKey)
            keys.push_back(index.data(Participants::KeyRole).toString());
    }
    for (const auto& key : keys) leaveStream(key);
}
void Call::leaveStream(const QString& key) {
    if (key == m_pictureInPictureKey)
        setPictureInPictureKey({});
    m_backend->setWatching(m_id, key, call::WatchChange::Leave);
}
void Call::openStream(const QString& key) { m_backend->openStream(m_id, key); }
bool Call::peerVideoDisabled(const QString& key) const { return m_disabledPeerVideos.contains(key); }

void Call::setPeerVideoDisabled(const QString& key, bool disabled) {
    const auto participant = m_participants->participant(key);
    if (ended() || !participant || participant->self)
        return;
    m_backend->setPeerVideoDisabled(m_id, key, disabled);
}

QString Call::pictureInPictureKey() const { return m_pictureInPictureKey; }

void Call::setPictureInPictureKey(const QString& key) {
    if (m_pictureInPictureKey == key)
        return;
    if (!key.isEmpty()) {
        const auto participant = m_participants->participant(key);
        if (ended() || !participant || participant->self || !call::watched(participant->stream))
            return;
    }
    if (!ended()) {
        if (!m_pictureInPictureKey.isEmpty())
            m_backend->setWatching(m_id, m_pictureInPictureKey, call::WatchChange::Unpin);
        if (!key.isEmpty())
            m_backend->setWatching(m_id, key, call::WatchChange::Pin);
    }
    m_pictureInPictureKey = key;
    emit pictureInPictureChanged();
}

void Call::setStreamPreview(QObject* owner, const QString& key) {
    if (!owner || m_state == State::Ended)
        return;
    if (key.isEmpty()) {
        const auto connection = m_previewOwners.take(owner);
        if (!connection)
            return;
        disconnect(connection);
    } else if (!m_previewOwners.contains(owner)) {
        m_previewOwners.insert(owner, connect(owner, &QObject::destroyed, this, [this, owner] {
                                   m_previewOwners.remove(owner);
                                   if (m_state != State::Ended)
                                       m_backend->setStreamPreview(m_id, reinterpret_cast<uintptr_t>(owner), {});
                               }));
    }
    m_backend->setStreamPreview(m_id, reinterpret_cast<uintptr_t>(owner), key);
}

void Call::setActivityPreviewSource(QObject* owner, const QString& activity) {
    if (!owner || ended())
        return;
    if (activity.isEmpty()) {
        m_activityPreviewSources.remove(owner);
        disconnect(m_activityPreviewOwners.take(owner));
    } else {
        m_activityPreviewSources.insert(owner, activity);
        if (!m_activityPreviewOwners.contains(owner))
            m_activityPreviewOwners.insert(owner, connect(owner, &QObject::destroyed, this, [this, owner] {
                                               m_activityPreviewSources.remove(owner);
                                               m_activityPreviewOwners.remove(owner);
                                               if (!ended())
                                                   m_backend->setActivityPreviewSources(
                                                       m_id,
                                                       m_activityPreviewSources.values());
                                           }));
    }
    m_backend->setActivityPreviewSources(m_id, m_activityPreviewSources.values());
}

void Call::acquireVideoSurface(QObject* owner, const QString& key) {
    if (!owner || ended())
        return;
    if (key.isEmpty()) {
        releaseVideoSurface(owner);
        return;
    }
    if (!m_videoOwners.contains(owner))
        m_videoOwners.insert(owner, connect(owner, &QObject::destroyed, this, [this, owner] {
                                 m_videoOwners.remove(owner);
                                 if (!ended()) {
                                     m_backend->setVideoSurface(m_id, reinterpret_cast<uintptr_t>(owner), {});
                                     m_backend->setViewport(
                                         m_id,
                                         {reinterpret_cast<uintptr_t>(owner), call::TileKind::Stream, {}, 0, 0});
                                 }
                             }));
    m_backend->setVideoSurface(m_id, reinterpret_cast<uintptr_t>(owner), key);
}

void Call::releaseVideoSurface(QObject* owner) {
    const auto connection = m_videoOwners.take(owner);
    if (!connection)
        return;
    disconnect(connection);
    if (!ended()) {
        m_backend->setVideoSurface(m_id, reinterpret_cast<uintptr_t>(owner), {});
        m_backend->setViewport(m_id, {reinterpret_cast<uintptr_t>(owner), call::TileKind::Stream, {}, 0, 0});
    }
}

void Call::submitActivityPreview(const QString& activity, const QByteArray& jpeg) {
    if (connected())
        m_backend->submitActivityPreview(m_id, activity, jpeg);
}

void Call::submitActivityVideo(const QString& activity, const driscord::media::BgraVideoFrameView& frame) {
    if (connected())
        m_backend->submitActivityVideo(m_id, activity, frame);
}
void Call::forgetActivityVideo(const QString& activity) { m_backend->forgetActivityVideo(m_id, activity); }

void Call::toggleFocus(QmlTileKind::Value kind, const QString& key) {
    m_backend->toggleFocus(m_id, QmlTileKind::toCore(kind), key);
}

void Call::setTileViewport(QObject* tile, QmlTileKind::Value kind, const QString& key, int width, int height) {
    if (ended())
        return;
    const auto coreKind = QmlTileKind::toCore(kind);
    if (tile) {
        if (width <= 0 || height <= 0) {
            if (const auto connection = m_viewportOwners.take(tile))
                disconnect(connection);
        } else if (!m_viewportOwners.contains(tile)) {
            m_viewportOwners.insert(tile, connect(tile, &QObject::destroyed, this, [this, tile, coreKind] {
                                        m_viewportOwners.remove(tile);
                                        if (!ended())
                                            m_backend->setViewport(
                                                m_id,
                                                {reinterpret_cast<uintptr_t>(tile), coreKind, {}, 0, 0});
                                    }));
        }
    }
    m_backend->setViewport(m_id, {reinterpret_cast<uintptr_t>(tile), coreKind, key.toStdString(), width, height});
}

void Call::clearFocus() { m_backend->clearFocus(m_id); }
void Call::setRestoreStreamFocus(bool enabled) { m_backend->setRestoreStreamFocus(m_id, enabled); }

float Call::peerVolume(const QString& key) const { return m_backend->volume(key, ConnectionId::Voice); }
void Call::setPeerVolume(const QString& key, float volume) { m_backend->setVolume(key, ConnectionId::Voice, volume); }
bool Call::peerMuted(const QString& key) const { return m_backend->muted(key, ConnectionId::Voice); }
void Call::setPeerMuted(const QString& key, bool muted) {
    m_backend->setMuted(key, ConnectionId::Voice, muted);
    emit peerSoundChanged(key);
}
float Call::streamVolume(const QString& key) const { return m_backend->volume(key, ConnectionId::Screen); }
void Call::setStreamVolume(const QString& key, float volume) {
    m_backend->setVolume(key, ConnectionId::Screen, volume);
    emit streamSoundChanged();
}
bool Call::streamMuted(const QString& key) const { return m_backend->muted(key, ConnectionId::Screen); }
void Call::setStreamMuted(const QString& key, bool muted) {
    m_backend->setMuted(key, ConnectionId::Screen, muted);
    emit streamSoundChanged();
}
driscord::media::ScreenStreamStats Call::screenStats(const QString& key) const { return m_backend->screenStats(key); }

void Call::onWatchRejected(call::CallId call, std::string key, driscord::call::WatchRejectReason reason) {
    if (call != m_id || m_state == State::Ended)
        return;
    std::string_view outcome = "unknown";
    switch (reason) {
        case driscord::call::WatchRejectReason::Capacity:
            outcome = "capacity";
            break;
        case driscord::call::WatchRejectReason::NotStreaming:
            outcome = "not_streaming";
            break;
        case driscord::call::WatchRejectReason::UnknownPeer:
            outcome = "unavailable";
            break;
    }
    if (outcome == "unknown")
        LOG_ERROR() << "[call] unknown watch rejection reason" << static_cast<int>(reason);
    LOG_INFO() << "call.stream_watch outcome=rejected reason=" << outcome;
    if (QString::fromStdString(key) == m_pictureInPictureKey)
        setPictureInPictureKey({});
    m_notices->show(refusalNotice(reason));
}

void Call::onSpeakingChanged(call::CallId call, std::vector<std::string> speaking) {
    if (call != m_id || m_state == State::Ended)
        return;
    QSet<QString> keys;
    for (const auto& key : speaking) keys.insert(QString::fromStdString(key));
    m_participants->setSpeaking(keys);
}

void Call::onState(call::CallId call,
                   const call::Phase& phase,
                   handlers::ServerId,
                   handlers::ChannelId,
                   std::optional<int64_t> roomStartedAt) {
    if (call != m_id || m_state == State::Ended)
        return;
    const double startedAt = roomStartedAt ? static_cast<double>(*roomStartedAt) : -1;
    utils::Match(
        phase,
        [&](const call::Connecting& connecting) {
            if (connecting.why != call::Retry::FirstJoin || connecting.attempt != 0)
                LOG_INFO() << "call.join phase=connecting reason=" << retryName(connecting.why)
                           << " attempt=" << connecting.attempt;
            setState(State::Connecting, startedAt);
        },
        [&](const call::Connected&) {
            if (!m_everConnected) {
                LOG_INFO() << "call.join outcome=connected duration_ms=" << elapsedMs(m_joinStartedAt);
                m_everConnected = true;
            } else if (m_state == State::Reconnecting) {
                LOG_INFO() << "call.reconnect outcome=recovered duration_ms=" << elapsedMs(m_reconnectStartedAt);
            }
            setState(State::Connected, startedAt);
        },
        [&](const call::Reconnecting& reconnecting) {
            if (m_state != State::Reconnecting) {
                m_reconnectStartedAt = std::chrono::steady_clock::now();
                LOG_INFO() << "call.reconnect phase=started reason=" << retryName(reconnecting.why)
                           << " attempt=" << reconnecting.attempt;
            }
            setState(State::Reconnecting, startedAt);
        },
        [this](const call::Ended& end) {
            if (!m_everConnected) {
                LOG_INFO() << "call.join outcome=" << (m_leaving ? "cancelled" : "error")
                           << " reason=" << endReasonName(end.why) << " duration_ms=" << elapsedMs(m_joinStartedAt);
            } else if (m_state == State::Reconnecting) {
                LOG_INFO() << "call.reconnect outcome=" << (m_leaving ? "cancelled" : "failed")
                           << " reason=" << endReasonName(end.why)
                           << " duration_ms=" << elapsedMs(m_reconnectStartedAt);
            }
            LOG_INFO() << "call.ended reason=" << endReasonName(end.why)
                       << " connected=" << (m_everConnected ? "true" : "false");
            setState(State::Ended, m_roomStartedAtMs);
            emit ended(end.why);
        });
}

void Call::setState(State state, double roomStartedAtMs) {
    if (state == m_state && roomStartedAtMs == m_roomStartedAtMs)
        return;
    m_state = state;
    if (state == State::Ended) {
        setPictureInPictureKey({});
        for (const auto& connection : m_activityPreviewOwners) disconnect(connection);
        m_activityPreviewOwners.clear();
        m_activityPreviewSources.clear();
        for (const auto& connection : m_previewOwners) disconnect(connection);
        m_previewOwners.clear();
        for (const auto& connection : m_videoOwners) disconnect(connection);
        m_videoOwners.clear();
        for (const auto& connection : m_viewportOwners) disconnect(connection);
        m_viewportOwners.clear();
    }
    m_roomStartedAtMs = roomStartedAtMs;
    emit stateChanged();
}

void Call::onStats(call::CallId call, call::CallStatsSnapshot stats) {
    if (call != m_id || m_state == State::Ended)
        return;
    if (stats == m_statsSnapshot)
        return;
    m_statsSnapshot = std::move(stats);
    m_stats.clear();
    emit statsChanged();
}

void Call::onRow(call::CallId call, call::ParticipantView participant) {
    if (call != m_id || m_state == State::Ended)
        return;
    const QString key = QString::fromStdString(participant.key);
    if (key == m_pictureInPictureKey && !call::watched(participant.stream))
        setPictureInPictureKey({});
    if (participant.self) {
        m_ownKey = key;
        m_participants->upsert(participant,
                               m_profile->displayName(),
                               m_profile->avatarUrl(),
                               m_profile->displayNameStyle(),
                               m_profile->displayNameFont(),
                               m_profile->displayNameColor());
        return;
    }
    if (participant.user.id)
        m_accounts.insert(key, participant.user.id->value);
    else
        m_accounts.remove(key);
    const auto shown = m_users->identity(participant.user, key);
    m_participants->upsert(participant,
                           shown.label,
                           shown.avatarUrl,
                           shown.displayNameStyle,
                           shown.displayNameFont,
                           shown.displayNameColor);
}

void Call::onLeft(call::CallId call, std::string left) {
    if (call != m_id || m_state == State::Ended)
        return;
    const auto key = QString::fromStdString(left);
    if (key == m_pictureInPictureKey)
        setPictureInPictureKey({});
    m_participants->remove(key);
    m_accounts.remove(key);
    if (key == m_ownKey)
        m_ownKey.clear();
}

void Call::onFocus(call::CallId call, const call::Focus& focus) {
    if (call != m_id || m_state == State::Ended)
        return;
    QString key;
    auto kind = call::TileKind::Participant;
    bool streamEnded = false;
    utils::Match(
        focus,
        [](const call::NoFocus&) {},
        [&](const call::ParticipantFocus& focused) { key = QString::fromStdString(focused.key); },
        [&](const call::StreamFocus& focused) {
            key = QString::fromStdString(focused.key);
            kind = call::TileKind::Stream;
            streamEnded = hasEnded(focused.phase);
        });
    m_tiles->setFocus(kind, key);
    if (key == m_focusKey && streamEnded == m_focusEnded)
        return;
    m_focusKey = key;
    m_focusEnded = streamEnded;
    emit focusChanged();
}

void Call::showIdentity(const QString& key) {
    const auto participant = m_participants->participant(key);
    if (!participant || participant->self)
        return;
    const auto shown = m_users->identity(participant->user, key);
    m_participants->setIdentity(key,
                                shown.label,
                                shown.avatarUrl,
                                shown.displayNameStyle,
                                shown.displayNameFont,
                                shown.displayNameColor);
}

void Call::onUserChanged(qint64 userId) {
    for (auto it = m_accounts.cbegin(); it != m_accounts.cend(); ++it) {
        if (it.value() == userId)
            showIdentity(it.key());
    }
}

void Call::showOwnIdentity() {
    if (m_ownKey.isEmpty())
        return;
    m_participants->setIdentity(m_ownKey,
                                m_profile->displayName(),
                                m_profile->avatarUrl(),
                                m_profile->displayNameStyle(),
                                m_profile->displayNameFont(),
                                m_profile->displayNameColor());
}

void Call::onTokenNeeded(call::CallId call, uint64_t request, driscord::api::Freshness freshness) {
    if (call != m_id || m_state == State::Ended || m_leaving)
        return;
    m_tokenRequest = request;
    const auto answer = guarded(this, [this, request](std::optional<handlers::LiveKitToken> access) {
        if (m_state != State::Ended && !m_leaving && request == m_tokenRequest) {
            if (m_spaceChannelId.value > 0 && access && (!access->channel_id || *access->channel_id != m_channelId)) {
                access.reset();
                emit spaceTargetChanged();
            }
            m_backend->provideToken(m_id, request, access);
        }
    });
    if (m_privateCall)
        m_auth->liveKitToken(m_privateCall->conversation_id, m_privateCall->id, freshness, answer);
    else if (m_spaceRoomId > 0)
        m_auth->spaceLiveKitToken(m_serverId, m_spaceChannelId, m_spaceRoomId, freshness, answer);
    else
        m_auth->liveKitToken(m_serverId, m_channelId, freshness, answer);
}

void Call::onServersChanged() {
    if (m_privateCall)
        return;
    updatePermissions();
    const QString name = m_directory->serverName(m_serverId);
    if (name.isEmpty() || name == m_serverName)
        return;
    m_serverName = name;
    emit namesChanged();
}

void Call::onVoiceChannelsChanged() {
    if (m_privateCall)
        return;
    updatePermissions();
    const QString name = m_directory->channelName(m_spaceChannelId.value > 0 ? m_spaceChannelId : m_channelId);
    if (name.isEmpty() || name == m_channelName)
        return;
    m_channelName = name;
    emit namesChanged();
}

void Call::updatePermissions() {
    if (ended() || m_leaving || m_privateCall)
        return;

    const auto& directory = m_directory->core();
    const auto channel = m_spaceChannelId.value > 0 ? m_spaceChannelId : m_channelId;
    m_permissions.update(directory.server(m_serverId) != nullptr, directory.channel_permissions(m_serverId, channel));
}

void Call::updateMedia() {
    if (ended() || m_leaving || m_privateCall)
        return;
    const auto* channel =
        m_directory->core().server_channel(m_serverId, m_spaceChannelId.value > 0 ? m_spaceChannelId : m_channelId);
    if (!channel)
        return;
    const auto media = channel->media.value_or(handlers::ChannelMedia{});
    if (m_media == media)
        return;
    m_media = media;
    m_backend->setChannelMedia(m_id, media);
    emit mediaChanged();
}

int Call::streamMaxHeight() const { return m_media ? static_cast<int>(m_media->stream_max_height.value_or(0)) : 0; }

int Call::streamMaxFps() const { return m_media ? static_cast<int>(m_media->stream_max_fps.value_or(0)) : 0; }

driscord::call::CallId Call::id() const { return m_id; }

void Call::retranslate() {
    if (!m_privateCall || m_serverName == tr("Private call"))
        return;
    m_serverName = tr("Private call");
    emit namesChanged();
}

handlers::ServerId Call::serverId() const { return m_serverId; }

handlers::ChannelId Call::channelId() const { return m_channelId; }

int Call::qmlServerId() const { return static_cast<int>(m_serverId.value); }

int Call::qmlChannelId() const { return static_cast<int>(m_channelId.value); }

bool Call::privateCall() const { return m_privateCall.has_value(); }
int Call::spaceRoomId() const { return m_spaceRoomId; }
bool Call::ringing() const { return m_ringing; }
void Call::updatePrivateCall(const handlers::PrivateCall& call) {
    if (!m_privateCall || m_privateCall->id != call.id || call.version <= m_privateVersion)
        return;
    m_privateVersion = call.version;
    const bool ringing = call.state == handlers::PrivateCallState::Ringing;
    if (std::exchange(m_ringing, ringing) != ringing)
        emit invitationChanged();
}
int Call::conversationId() const { return m_privateCall ? static_cast<int>(m_privateCall->conversation_id.value) : 0; }
handlers::PrivateCallId Call::privateCallId() const {
    return m_privateCall ? m_privateCall->id : handlers::PrivateCallId{};
}
void Call::setPrivateName(const QString& name) {
    if (m_privateCall && !name.isEmpty() && name != m_channelName) {
        m_channelName = name;
        emit namesChanged();
    }
}

QString Call::serverName() const { return m_serverName; }

QString Call::channelName() const { return m_channelName; }

Call::State Call::state() const { return m_state; }

bool Call::connected() const { return m_state == State::Connected; }
bool Call::canSpeak() const { return m_permissions.publishing().speak; }
bool Call::canVideo() const { return m_permissions.publishing().video; }
bool Call::canStream() const { return m_permissions.publishing().stream; }

double Call::roomStartedAtMs() const { return m_roomStartedAtMs; }

Participants* Call::participants() const { return m_participants; }

Tiles* Call::tiles() const { return m_tiles; }

const driscord::call::CallStatsSnapshot& Call::statsSnapshot() const { return m_statsSnapshot; }

QVariantMap Call::stats() const {
    if (m_stats.isEmpty())
        m_stats = statsOf(m_statsSnapshot);
    return m_stats;
}

QString Call::focusKey() const { return m_focusKey; }

bool Call::focusEnded() const { return m_focusEnded; }

bool Call::ended() const { return m_state == State::Ended; }

handlers::ChannelId Call::spaceChannelId() const { return m_spaceChannelId; }
int Call::qmlSpaceChannelId() const { return static_cast<int>(m_spaceChannelId.value); }
