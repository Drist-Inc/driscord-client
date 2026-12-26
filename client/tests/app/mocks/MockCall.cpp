#include "MockCall.h"
#include "utils/log.hpp"

MockCall::MockCall(int serverId, int channelId, QObject* parent)
    : QObject(parent)
    , serverId_(serverId)
    , channelId_(channelId)
    , tiles_(&participants_)
    , stats_(noStats())
    , focus_({
          .watch =
              [this](const std::string& key, driscord::call::WatchChange change) {
                  QMetaObject::invokeMethod(
                      this,
                      [this, key, change] {
                          switch (change) {
                              case driscord::call::WatchChange::Switch:
                                  return joinStream(QString::fromStdString(key));
                              case driscord::call::WatchChange::Add:
                                  return watchAlongside(QString::fromStdString(key));
                              case driscord::call::WatchChange::Leave:
                                  return leaveStream(QString::fromStdString(key));
                              case driscord::call::WatchChange::Pin:
                              case driscord::call::WatchChange::Unpin:
                                  return;
                          }
                          LOG_ERROR() << "MockCall: an unknown watch change " << static_cast<int>(change);
                      },
                      Qt::QueuedConnection);
              },
          .changed = [this](const driscord::call::Focus& focus) { showFocus(focus); },
      }) {
    connect(this, &MockCall::stateChanged, this, [this] {
        if (state_ == State::Ended)
            setPictureInPictureKey({});
    });
}

int MockCall::serverId() const { return serverId_; }

int MockCall::channelId() const { return channelId_; }

bool MockCall::privateCall() const { return privateCall_; }

int MockCall::conversationId() const { return conversationId_; }

bool MockCall::ringing() const { return ringing_; }

bool MockCall::connected() const { return state_ == State::Connected; }

double MockCall::roomStartedAtMs() const { return roomStartedAtMs_; }

Participants* MockCall::participants() { return &participants_; }

Tiles* MockCall::tiles() { return &tiles_; }

QVariantMap MockCall::stats() const { return stats_; }

QString MockCall::focusKey() const { return focusKey_; }

bool MockCall::focusEnded() const { return focusEnded_; }

QString MockCall::pictureInPictureKey() const { return pictureInPictureKey_; }

void MockCall::setPictureInPictureKey(const QString& key) {
    if (key == pictureInPictureKey_)
        return;
    if (!key.isEmpty()) {
        const auto participant = participants_.participant(key);
        if (state_ == State::Ended || !participant || participant->self ||
            !driscord::call::watched(participant->stream))
            return;
    }
    pictureInPictureKey_ = key;
    emit pictureInPictureChanged();
}

void MockCall::toggleFocus(QmlTileKind::Value kind, const QString& key) {
    focus_.toggle(QmlTileKind::toCore(kind), key.toStdString());
}

void MockCall::openStream(const QString& key) { focus_.open_stream(key.toStdString()); }

void MockCall::setTileViewport(QObject* tile, QmlTileKind::Value kind, const QString& key, int width, int height) {
    if (width <= 0 || height <= 0)
        viewports_.remove(tile);
    else
        viewports_[tile] = {{"kind", static_cast<int>(kind)}, {"key", key}, {"width", width}, {"height", height}};
}
QVariantMap MockCall::tileViewport(QObject* tile) const { return viewports_.value(tile); }

void MockCall::clearFocus() { focus_.clear(); }
void MockCall::setRestoreStreamFocus(bool enabled) { focus_.set_restore_stream_focus(enabled); }

void MockCall::joinStream(const QString& key) {
    focus_.watch_changed(key.toStdString(), driscord::call::WatchChange::Switch);
    ++joinStreamCalls_;
    emit callsChanged();
    for (int row = 0; row < participants_.rowCount(); ++row) {
        const auto other = participants_.index(row).data(Participants::KeyRole).toString();
        if (other != key && other != pictureInPictureKey_)
            setRow({{QStringLiteral("key"), other}, {QStringLiteral("watching"), false}});
    }
    if (participants_.contains(key))
        setRow({{QStringLiteral("key"), key}, {QStringLiteral("watching"), true}});
}

void MockCall::watchAlongside(const QString& key) {
    focus_.watch_changed(key.toStdString(), driscord::call::WatchChange::Add);
    ++watchAlongsideCalls_;
    emit callsChanged();
    if (participants_.contains(key))
        setRow({{QStringLiteral("key"), key}, {QStringLiteral("watching"), true}});
}

void MockCall::leaveStreams() {
    QStringList keys;
    for (int row = 0; row < participants_.rowCount(); ++row) {
        const auto index = participants_.index(row);
        if (!index.data(Participants::IsYouRole).toBool() && index.data(Participants::StreamingRole).toBool() &&
            index.data(Participants::KeyRole).toString() != pictureInPictureKey_)
            keys.push_back(index.data(Participants::KeyRole).toString());
    }
    for (const auto& key : keys) leaveStream(key);
}
void MockCall::leaveStream(const QString& key) {
    if (key == pictureInPictureKey_)
        setPictureInPictureKey({});
    focus_.watch_changed(key.toStdString(), driscord::call::WatchChange::Leave);
    ++leaveStreamCalls_;
    emit callsChanged();
    if (participants_.contains(key))
        setRow({{QStringLiteral("key"), key}, {QStringLiteral("watching"), false}});
}

void MockCall::setStreamPreview(QObject* owner, const QString& key) {
    if (!owner)
        return;
    if (key.isEmpty()) {
        previews_.remove(owner);
        return;
    }
    if (!previews_.contains(owner)) {
        connect(owner, &QObject::destroyed, this, [this, owner] {
            previews_.remove(owner);
            viewports_.remove(owner);
        });
    }
    previews_.insert(owner, key);
}

QString MockCall::streamPreview(QObject* owner) const { return previews_.value(owner); }

void MockCall::acquireVideoSurface(QObject* owner, const QString& key) {
    if (!owner)
        return;
    if (key.isEmpty()) {
        releaseVideoSurface(owner);
        return;
    }
    if (!videoSurfaces_.contains(owner))
        connect(owner, &QObject::destroyed, this, [this, owner] {
            videoSurfaces_.remove(owner);
            viewports_.remove(owner);
        });
    videoSurfaces_.insert(owner, key);
}
void MockCall::releaseVideoSurface(QObject* owner) {
    videoSurfaces_.remove(owner);
    viewports_.remove(owner);
}
QString MockCall::videoSurface(QObject* owner) const { return videoSurfaces_.value(owner); }
int MockCall::videoSurfaceCount() const { return static_cast<int>(videoSurfaces_.size()); }

int MockCall::streamPreviewCount() const { return static_cast<int>(previews_.size()); }

float MockCall::peerVolume(const QString& key) const {
    return sound_.volume(handlers::Username{key.toStdString()}, driscord::media::Kind::Voice);
}

void MockCall::setPeerVolume(const QString& key, float volume) {
    sound_.set_volume(handlers::Username{key.toStdString()}, driscord::media::Kind::Voice, volume);
    emit peerSoundChanged(key);
}

bool MockCall::peerMuted(const QString& key) const {
    return sound_.muted(handlers::Username{key.toStdString()}, driscord::media::Kind::Voice);
}

void MockCall::setPeerMuted(const QString& key, bool muted) {
    sound_.set_muted(handlers::Username{key.toStdString()}, driscord::media::Kind::Voice, muted);
    emit peerSoundChanged(key);
}

bool MockCall::peerVideoDisabled(const QString& key) const { return disabledPeerVideos_.contains(key); }

void MockCall::setPeerVideoDisabled(const QString& key, bool disabled) {
    if (disabled)
        disabledPeerVideos_.insert(key);
    else
        disabledPeerVideos_.remove(key);
    emit peerVideoChanged(key);
}

float MockCall::streamVolume(const QString& key) const {
    return sound_.volume(handlers::Username{key.toStdString()}, driscord::media::Kind::Screen);
}

void MockCall::setStreamVolume(const QString& key, float volume) {
    sound_.set_volume(handlers::Username{key.toStdString()}, driscord::media::Kind::Screen, volume);
    emit streamSoundChanged();
}

bool MockCall::streamMuted(const QString& key) const {
    return sound_.muted(handlers::Username{key.toStdString()}, driscord::media::Kind::Screen);
}

void MockCall::setStreamMuted(const QString& key, bool muted) {
    sound_.set_muted(handlers::Username{key.toStdString()}, driscord::media::Kind::Screen, muted);
    emit streamSoundChanged();
}

driscord::media::ScreenStreamStats MockCall::screenStats(const QString&) const { return {}; }

QVariantMap MockCall::row(const QString& key) const {
    for (int i = 0; i < participants_.rowCount(); ++i) {
        const QModelIndex index = participants_.index(i);
        if (index.data(Participants::KeyRole).toString() != key)
            continue;
        QVariantMap row;
        const auto roles = participants_.roleNames();
        for (auto it = roles.cbegin(); it != roles.cend(); ++it)
            row.insert(QString::fromUtf8(it.value()), index.data(it.key()));
        row[QStringLiteral("voice")] = row.value(QStringLiteral("voice")).toInt();
        row[QStringLiteral("kind")] = row.value(QStringLiteral("kind")).toInt();
        return row;
    }
    return {};
}

void MockCall::setRow(const QVariantMap& fields) {
    QVariantMap merged = row(fields.value(QStringLiteral("key")).toString());
    for (auto it = fields.cbegin(); it != fields.cend(); ++it) merged.insert(it.key(), it.value());
    applyRow(merged);
}

void MockCall::removeRow(const QString& key) {
    if (key == pictureInPictureKey_)
        setPictureInPictureKey({});
    participants_.remove(key);
    focus_.row_left(key.toStdString());
}

void MockCall::setSpeaking(const QStringList& keys) { applySpeaking({keys.cbegin(), keys.cend()}); }

void MockCall::setStats(const QVariantMap& snapshot) { applyStats(snapshot); }

void MockCall::applyRow(const QVariantMap& row) {
    const QString key = row.value(QStringLiteral("key")).toString();
    const bool streaming = row.value(QStringLiteral("streaming")).toBool();
    const bool watching = row.value(QStringLiteral("watching")).toBool();
    if (key == pictureInPictureKey_ && (!streaming || !watching))
        setPictureInPictureKey({});
    std::vector<std::string> viewers;
    for (const auto& viewer : row.value(QStringLiteral("viewers")).toList()) {
        const auto map = viewer.toMap();
        viewers.push_back(
            (map.isEmpty() ? viewer.toString() : map.value(QStringLiteral("key")).toString()).toStdString());
    }
    const driscord::call::ParticipantView upserted{
        .key = key.toStdString(),
        .user = {.id = std::nullopt,
                 .username = handlers::Username{row.value(QStringLiteral("username")).toString().toStdString()}},
        .voice = voiceOf(row.value(QStringLiteral("voice"), VoiceMode::Active).toInt()),
        .stream = driscord::call::stream_of(streaming, watching),
        .camera = row.value(QStringLiteral("camera")).toBool(),
        .self = row.value(QStringLiteral("isYou")).toBool(),
        .screen_paused = row.value(QStringLiteral("screenPaused")).toBool(),
        .camera_paused = row.value(QStringLiteral("cameraPaused")).toBool(),
        .connection_quality = row.value(QStringLiteral("connectionQuality"), -1).toInt(),
        .viewers = std::move(viewers),
    };
    participants_.upsert(upserted);
    participants_.setIdentity(key,
                              row.value(QStringLiteral("label")).toString(),
                              row.value(QStringLiteral("avatarUrl")).toString(),
                              row.value(QStringLiteral("displayNameStyle")).toString(),
                              row.value(QStringLiteral("displayNameFont")).toString(),
                              row.value(QStringLiteral("displayNameColor")).toString());
    QSet<QString> speaking = speakingKeys();
    if (row.value(QStringLiteral("speaking")).toBool())
        speaking.insert(key);
    else
        speaking.remove(key);
    applySpeaking(speaking);
    focus_.row_updated(upserted);
}

handlers::VoiceMode MockCall::voiceOf(int voice) {
    switch (static_cast<VoiceMode::Value>(voice)) {
        case VoiceMode::Active:
            return handlers::VoiceMode::Active;
        case VoiceMode::Muted:
            return handlers::VoiceMode::Muted;
        case VoiceMode::Deafened:
            return handlers::VoiceMode::Deafened;
    }
    LOG_ERROR() << "[mock] unknown voice " << voice;
    return handlers::VoiceMode::Active;
}

void MockCall::showFocus(const driscord::call::Focus& focus) {
    QString key;
    auto kind = driscord::call::TileKind::Participant;
    bool ended = false;
    utils::Match(
        focus,
        [](const driscord::call::NoFocus&) {},
        [&](const driscord::call::ParticipantFocus& focused) { key = QString::fromStdString(focused.key); },
        [&](const driscord::call::StreamFocus& focused) {
            key = QString::fromStdString(focused.key);
            kind = driscord::call::TileKind::Stream;
            ended = focused.phase == driscord::call::StreamFocus::Phase::Ended;
        });
    tiles_.setFocus(kind, key);
    focusKey_ = key;
    focusEnded_ = ended;
    emit focusChanged();
}

void MockCall::applySpeaking(const QSet<QString>& keys) { participants_.setSpeaking(keys); }

void MockCall::applyStats(const QVariantMap& snapshot) {
    stats_ = noStats();
    for (auto it = snapshot.cbegin(); it != snapshot.cend(); ++it) stats_.insert(it.key(), it.value());
    emit statsChanged();
}

QVariantMap MockCall::noStats() {
    return {{QStringLiteral("avgRttMs"), -1},
            {QStringLiteral("lastRttMs"), -1},
            {QStringLiteral("rttHistory"), QVariantList{}},
            {QStringLiteral("packetsLost"), 0},
            {QStringLiteral("remoteVoiceTracks"), 0},
            {QStringLiteral("screenEncoder"), QString{}},
            {QStringLiteral("screenEncoderHardware"), false}};
}

QSet<QString> MockCall::speakingKeys() const {
    QSet<QString> keys;
    for (int i = 0; i < participants_.rowCount(); ++i) {
        const QModelIndex index = participants_.index(i);
        if (index.data(Participants::SpeakingRole).toBool())
            keys.insert(index.data(Participants::KeyRole).toString());
    }
    return keys;
}
