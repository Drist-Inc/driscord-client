#include "calls/Participants.h"
#include "app/QmlEnums.h"
#include "calls/CoreVoiceMode.h"
#include "data/UserModels.h"
#include "media/VideoSinks.h"
#include "utils/log.hpp"
#include <QDebug>
#include <QVariantMap>

namespace {
    namespace call = driscord::call;
    using driscord::call::ParticipantView;
} // namespace

Participants::Participants(QObject* parent)
    : QAbstractListModel(parent) {}

int Participants::rowCount(const QModelIndex& parent) const {
    if (parent.isValid())
        return 0;
    return static_cast<int>(m_entries.size());
}

QVariant Participants::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= m_entries.size())
        return {};
    const auto& entry = m_entries.at(index.row());
    const ParticipantView& view = entry.view;
    switch (static_cast<Role>(role)) {
        case KeyRole:
            return entry.key;
        case PeerIdRole:
            return entry.peerId;
        case UserIdRole:
            return view.user.id ? static_cast<int>(view.user.id->value) : -1;
        case DisplayNameStyleRole:
            return entry.displayNameStyle;
        case DisplayNameFontRole:
            return entry.displayNameFont;
        case DisplayNameColorRole:
            return entry.displayNameColor;
        case KindRole:
            return QVariant::fromValue(QmlTileKind::Participant);
        case AvatarUrlRole:
            return entry.avatarUrl;
        case LabelRole:
            return entry.label;
        case VoiceRole:
            return QVariant::fromValue(VoiceMode::fromCore(view.voice));
        case StreamingRole:
            return streaming(view.stream);
        case CameraRole:
            return view.camera;
        case WatchingRole:
            return watched(view.stream);
        case SpeakingRole:
            return entry.speaking;
        case IsYouRole:
            return view.self;
        case SinkIdRole:
            return entry.sinkId;
        case ScreenPausedRole:
            return view.screen_paused;
        case CameraPausedRole:
            return view.camera_paused;
        case ConnectionQualityRole:
            return view.connection_quality;
        case StreamSinkIdRole:
            return entry.streamSinkId;
        case ViewersRole:
            return viewerEntries(entry);
    }
    return {};
}

QHash<int, QByteArray> Participants::roleNames() const {
    return {
        {KeyRole, "key"},
        {PeerIdRole, "peerId"},
        {DisplayNameStyleRole, "displayNameStyle"},
        {DisplayNameFontRole, "displayNameFont"},
        {DisplayNameColorRole, "displayNameColor"},
        {UserIdRole, "userId"},
        {KindRole, "kind"},
        {AvatarUrlRole, "avatarUrl"},
        {LabelRole, "label"},
        {VoiceRole, "voice"},
        {StreamingRole, "streaming"},
        {CameraRole, "camera"},
        {WatchingRole, "watching"},
        {SpeakingRole, "speaking"},
        {IsYouRole, "isYou"},
        {SinkIdRole, "sinkId"},
        {ScreenPausedRole, "screenPaused"},
        {CameraPausedRole, "cameraPaused"},
        {ConnectionQualityRole, "connectionQuality"},
        {ViewersRole, "viewers"},
    };
}

void Participants::Entry::refreshStrings(const Entry* before) {
    const bool keyChanged = !before || before->key != key;
    if (!before || before->view.peer_id != view.peer_id)
        peerId = QString::fromStdString(view.peer_id);
    if (keyChanged || before->displayName != displayName || before->view.user.username != view.user.username)
        label = user_models::label(displayName, QString::fromStdString(view.user.username.value), key);
    if (keyChanged || before->view.camera != view.camera || before->view.self != view.self)
        sinkId = !view.camera ? QString{} : view.self ? VideoSinks::kSelfCamera : VideoSinks::cameraId(key);
    streamSinkId = view.self || watched(view.stream) ? key : QString{};
    if (!before || before->view.viewers != view.viewers) {
        viewerKeys.clear();
        viewerKeys.reserve(static_cast<qsizetype>(view.viewers.size()));
        for (const auto& viewer : view.viewers) viewerKeys.append(QString::fromStdString(viewer));
    }
}

int Participants::indexOf(const QString& key) const { return m_rowByKey.value(key, -1); }

int Participants::selfIndex() const {
    for (int i = 0; i < m_entries.size(); ++i) {
        if (m_entries.at(i).view.self)
            return i;
    }
    return -1;
}

bool Participants::contains(const QString& key) const { return indexOf(key) >= 0; }

std::optional<ParticipantView> Participants::participant(const QString& key) const {
    const int at = indexOf(key);
    if (at < 0)
        return std::nullopt;
    return m_entries.at(at).view;
}

void Participants::upsert(const ParticipantView& participant) { upsert(participant, std::nullopt); }

void Participants::upsert(const ParticipantView& participant,
                          const QString& displayName,
                          const QString& avatarUrl,
                          const QString& displayNameStyle,
                          const QString& displayNameFont,
                          const QString& displayNameColor) {
    upsert(participant, Identity{displayName, avatarUrl, displayNameStyle, displayNameFont, displayNameColor});
}

void Participants::upsert(const ParticipantView& participant, const std::optional<Identity>& identity) {
    const auto key = QString::fromStdString(participant.key);
    int at = indexOf(key);
    if (at < 0 && participant.self)
        at = selfIndex();
    if (at < 0) {
        insert(participant.self ? 0 : static_cast<int>(m_entries.size()),
               key,
               participant,
               identity.value_or(Identity{}));
        return;
    }
    update(at, key, participant, identity);
    if (participant.self && at != 0) {
        beginMoveRows(QModelIndex(), at, at, QModelIndex(), 0);
        m_entries.move(at, 0);
        for (int i = 0; i <= at; ++i) m_rowByKey[m_entries.at(i).key] = i;
        endMoveRows();
    }
}

void Participants::insert(int at, const QString& key, const ParticipantView& participant, const Identity& identity) {
    if (participant.self && call::streaming(participant.stream))
        LOG_INFO() << "call.local_share state=started";
    if (participant.self && participant.camera)
        LOG_INFO() << "call.local_camera state=started";
    if (!participant.self && call::watched(participant.stream))
        LOG_INFO() << "call.stream_watch state=watching";
    beginInsertRows(QModelIndex(), at, at);
    m_entries.insert(at,
                     Entry{.view = participant,
                           .key = key,
                           .displayName = identity.displayName,
                           .avatarUrl = identity.avatarUrl,
                           .displayNameStyle = identity.displayNameStyle,
                           .displayNameFont = identity.displayNameFont,
                           .displayNameColor = identity.displayNameColor,
                           .speaking = m_speaking.contains(key)});
    m_entries[at].refreshStrings();
    for (int i = at; i < m_entries.size(); ++i) m_rowByKey[m_entries.at(i).key] = i;
    endInsertRows();
    refreshViewerIdentity(key);
}

void Participants::update(int at,
                          const QString& key,
                          const ParticipantView& participant,
                          const std::optional<Identity>& identity) {
    Entry& entry = m_entries[at];
    const ParticipantView& previous = entry.view;
    if (participant.self) {
        if (call::streaming(previous.stream) != call::streaming(participant.stream))
            LOG_INFO() << "call.local_share state=" << (call::streaming(participant.stream) ? "started" : "stopped");
        if (previous.camera != participant.camera)
            LOG_INFO() << "call.local_camera state=" << (participant.camera ? "started" : "stopped");
    } else if (call::watched(previous.stream) != call::watched(participant.stream)) {
        LOG_INFO() << "call.stream_watch state=" << (call::watched(participant.stream) ? "watching" : "stopped");
    }
    const Entry before = entry;
    if (before.key != key) {
        m_rowByKey.remove(before.key);
        m_rowByKey[key] = at;
        entry.key = key;
    }
    entry.view = participant;
    if (identity) {
        entry.displayName = identity->displayName;
        entry.avatarUrl = identity->avatarUrl;
        entry.displayNameStyle = identity->displayNameStyle;
        entry.displayNameFont = identity->displayNameFont;
        entry.displayNameColor = identity->displayNameColor;
    }
    entry.speaking = m_speaking.contains(key);
    report(at, before);
}

void Participants::remove(const QString& key) {
    const int row = indexOf(key);
    if (row < 0)
        return;
    beginRemoveRows(QModelIndex(), row, row);
    m_rowByKey.remove(key);
    m_entries.removeAt(row);
    for (int i = row; i < m_entries.size(); ++i) m_rowByKey[m_entries.at(i).key] = i;
    endRemoveRows();
    refreshViewerIdentity(key);
}

void Participants::setIdentity(const QString& key,
                               const QString& displayName,
                               const QString& avatarUrl,
                               const QString& displayNameStyle,
                               const QString& displayNameFont,
                               const QString& displayNameColor) {
    const int row = indexOf(key);
    if (row < 0)
        return;
    Entry& entry = m_entries[row];
    const Entry before = entry;
    entry.displayName = displayName;
    entry.avatarUrl = avatarUrl;
    entry.displayNameStyle = displayNameStyle;
    entry.displayNameFont = displayNameFont;
    entry.displayNameColor = displayNameColor;
    report(row, before);
}

void Participants::setSpeaking(const QSet<QString>& keys) {
    m_speaking = keys;
    for (int i = 0; i < m_entries.size(); ++i) {
        Entry& entry = m_entries[i];
        const bool speaking = keys.contains(entry.key);
        if (entry.speaking == speaking)
            continue;
        entry.speaking = speaking;
        const QModelIndex idx = index(i);
        emit dataChanged(idx, idx, {SpeakingRole});
    }
}

void Participants::report(int at, const Entry& before) {
    Entry& entry = m_entries[at];
    entry.refreshStrings(&before);
    const ParticipantView& prev = before.view;
    const ParticipantView& curr = entry.view;

    QList<int> roles;
    if (before.key != entry.key)
        roles.append(KeyRole);
    if (before.avatarUrl != entry.avatarUrl)
        roles.append(AvatarUrlRole);
    if (before.label != entry.label)
        roles.append(LabelRole);
    if (VoiceMode::fromCore(prev.voice) != VoiceMode::fromCore(curr.voice))
        roles.append(VoiceRole);
    if (call::streaming(prev.stream) != call::streaming(curr.stream))
        roles.append(StreamingRole);
    if (prev.camera != curr.camera)
        roles.append(CameraRole);
    const bool prevWatched = call::watched(prev.stream);
    const bool currWatched = call::watched(curr.stream);
    if (prevWatched != currWatched)
        roles.append(WatchingRole);
    if (before.speaking != entry.speaking)
        roles.append(SpeakingRole);
    if (prev.self != curr.self)
        roles.append(IsYouRole);

    const bool cameraSinkChanged = before.sinkId != entry.sinkId;
    if (cameraSinkChanged)
        roles.append(SinkIdRole);
    if (prev.screen_paused != curr.screen_paused)
        roles.append(ScreenPausedRole);
    if (prev.camera_paused != curr.camera_paused)
        roles.append(CameraPausedRole);
    if (prev.connection_quality != curr.connection_quality)
        roles.append(ConnectionQualityRole);
    if (prev.viewers != curr.viewers)
        roles.append(ViewersRole);
    if (prev.user.id != curr.user.id)
        roles.append(UserIdRole);
    if (prev.peer_id != curr.peer_id)
        roles.append(PeerIdRole);
    if (before.displayNameStyle != entry.displayNameStyle)
        roles.append(DisplayNameStyleRole);
    if (before.displayNameFont != entry.displayNameFont)
        roles.append(DisplayNameFontRole);
    if (before.displayNameColor != entry.displayNameColor)
        roles.append(DisplayNameColorRole);

    if (!cameraSinkChanged && before.streamSinkId != entry.streamSinkId)
        roles.append(SinkIdRole);

    if (roles.isEmpty())
        return;

    const QString key = entry.key;
    const QModelIndex idx = index(at);
    emit dataChanged(idx, idx, roles);
    if (roles.contains(LabelRole) || roles.contains(AvatarUrlRole) || roles.contains(IsYouRole))
        refreshViewerIdentity(key);
}

QVariantList Participants::viewerEntries(const Entry& entry) const {
    QVariantList result;
    result.reserve(entry.viewerKeys.size());
    for (const auto& viewerKey : entry.viewerKeys) {
        const int at = indexOf(viewerKey);
        const Entry* viewer = at >= 0 ? &m_entries.at(at) : nullptr;
        result.append(QVariantMap{{QStringLiteral("key"), viewerKey},
                                  {QStringLiteral("label"), viewer ? viewer->label : viewerKey},
                                  {QStringLiteral("avatarUrl"), viewer ? viewer->avatarUrl : QString()},
                                  {QStringLiteral("isYou"), viewer && viewer->view.self}});
    }
    return result;
}

void Participants::refreshViewerIdentity(const QString& key) {
    for (int at = 0; at < m_entries.size(); ++at) {
        if (m_entries.at(at).viewerKeys.contains(key))
            emit dataChanged(index(at), index(at), {ViewersRole});
    }
}
