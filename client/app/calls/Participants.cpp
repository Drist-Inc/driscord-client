#include "calls/Participants.h"
#include "app/QmlEnums.h"
#include "calls/CoreVoiceMode.h"
#include "data/UserModels.h"
#include "media/VideoSinks.h"
#include "utils/log.hpp"
#include <QDebug>
#include <QStringList>
#include <QVariantMap>
#include <algorithm>
#include <string_view>

namespace {
    namespace call = driscord::call;
    using driscord::call::ParticipantView;
    using driscord::call::Stream;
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
    if (role == ViewersRole)
        return viewerEntries(m_entries.at(index.row()));
    return value(m_entries.at(index.row()), role);
}

QVariant Participants::value(const Entry& entry, int role) {
    const ParticipantView& view = entry.view;
    switch (static_cast<Role>(role)) {
        case KeyRole:
            return QString::fromStdString(view.key);
        case PeerIdRole:
            return QString::fromStdString(view.peer_id);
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
            return user_models::label(entry.displayName,
                                      QString::fromStdString(view.user.username.value),
                                      QString::fromStdString(view.key));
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
            if (!view.camera)
                return QString();
            return view.self ? VideoSinks::kSelfCamera : VideoSinks::cameraId(QString::fromStdString(view.key));
        case ScreenPausedRole:
            return view.screen_paused;
        case CameraPausedRole:
            return view.camera_paused;
        case ConnectionQualityRole:
            return view.connection_quality;
        case StreamSinkIdRole:
            return view.self || watched(view.stream) ? QString::fromStdString(view.key) : QString();
        case ViewersRole: {
            QStringList keys;
            for (const auto& key : view.viewers) keys.append(QString::fromStdString(key));
            return keys;
        }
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

int Participants::indexOfKey(const std::string& key) const {
    const auto it = m_rowByKey.find(key);
    return it == m_rowByKey.end() ? -1 : it->second;
}

int Participants::indexOf(const QString& key) const { return indexOfKey(key.toStdString()); }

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
    int at = indexOfKey(participant.key);
    if (at < 0 && participant.self)
        at = selfIndex();
    if (at < 0) {
        insert(participant.self ? 0 : static_cast<int>(m_entries.size()), participant, identity.value_or(Identity{}));
        return;
    }
    update(at, participant, identity);
    if (participant.self && at != 0) {
        beginMoveRows(QModelIndex(), at, at, QModelIndex(), 0);
        m_entries.move(at, 0);
        for (int i = 0; i <= at; ++i) m_rowByKey[m_entries.at(i).view.key] = i;
        endMoveRows();
    }
}

void Participants::insert(int at, const ParticipantView& participant, const Identity& identity) {
    if (participant.self && call::streaming(participant.stream))
        LOG_INFO() << "call.local_share state=started";
    if (participant.self && participant.camera)
        LOG_INFO() << "call.local_camera state=started";
    if (!participant.self && call::watched(participant.stream))
        LOG_INFO() << "call.stream_watch state=watching";
    beginInsertRows(QModelIndex(), at, at);
    m_entries.insert(at,
                     Entry{.view = participant,
                           .displayName = identity.displayName,
                           .avatarUrl = identity.avatarUrl,
                           .displayNameStyle = identity.displayNameStyle,
                           .displayNameFont = identity.displayNameFont,
                           .displayNameColor = identity.displayNameColor,
                           .speaking = m_speaking.contains(QString::fromStdString(participant.key))});
    if (at == m_entries.size() - 1) {
        m_rowByKey[participant.key] = at;
    } else {
        for (int i = at; i < m_entries.size(); ++i) m_rowByKey[m_entries.at(i).view.key] = i;
    }
    endInsertRows();
    refreshViewerIdentity(QString::fromStdString(participant.key));
}

void Participants::update(int at, const ParticipantView& participant, const std::optional<Identity>& identity) {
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
    if (before.view.key != participant.key) {
        m_rowByKey.erase(before.view.key);
        m_rowByKey[participant.key] = at;
    }
    entry.view = participant;
    if (identity) {
        entry.displayName = identity->displayName;
        entry.avatarUrl = identity->avatarUrl;
        entry.displayNameStyle = identity->displayNameStyle;
        entry.displayNameFont = identity->displayNameFont;
        entry.displayNameColor = identity->displayNameColor;
    }
    entry.speaking = m_speaking.contains(QString::fromStdString(participant.key));
    report(at, before);
}

void Participants::remove(const QString& key) {
    const int row = indexOf(key);
    if (row < 0)
        return;
    beginRemoveRows(QModelIndex(), row, row);
    m_rowByKey.erase(m_entries.at(row).view.key);
    m_entries.removeAt(row);
    for (int i = row; i < m_entries.size(); ++i) m_rowByKey[m_entries.at(i).view.key] = i;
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
        const bool speaking = keys.contains(QString::fromStdString(entry.view.key));
        if (entry.speaking == speaking)
            continue;
        entry.speaking = speaking;
        const QModelIndex idx = index(i);
        emit dataChanged(idx, idx, {SpeakingRole});
    }
}

void Participants::report(int at, const Entry& before) {
    const Entry& entry = m_entries.at(at);
    const ParticipantView& prev = before.view;
    const ParticipantView& curr = entry.view;

    QList<int> roles;
    const bool keyChanged = prev.key != curr.key;
    if (keyChanged)
        roles.append(KeyRole);
    if (before.avatarUrl != entry.avatarUrl)
        roles.append(AvatarUrlRole);
    if (before.displayName != entry.displayName || prev.user.username.value != curr.user.username.value || keyChanged) {
        const auto prevLabel = user_models::label(before.displayName,
                                                  QString::fromStdString(prev.user.username.value),
                                                  QString::fromStdString(prev.key));
        const auto currLabel = user_models::label(entry.displayName,
                                                  QString::fromStdString(curr.user.username.value),
                                                  QString::fromStdString(curr.key));
        if (prevLabel != currLabel)
            roles.append(LabelRole);
    }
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

    const bool cameraSinkChanged =
        prev.camera != curr.camera || (curr.camera && (prev.self != curr.self || (!curr.self && keyChanged)));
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

    if (!cameraSinkChanged) {
        const std::string_view prevStreamSink =
            (prev.self || prevWatched) ? std::string_view(prev.key) : std::string_view{};
        const std::string_view currStreamSink =
            (curr.self || currWatched) ? std::string_view(curr.key) : std::string_view{};
        if (prevStreamSink != currStreamSink)
            roles.append(SinkIdRole);
    }

    if (roles.isEmpty())
        return;

    const QModelIndex idx = index(at);
    emit dataChanged(idx, idx, roles);
    if (roles.contains(LabelRole) || roles.contains(AvatarUrlRole) || roles.contains(IsYouRole))
        refreshViewerIdentity(QString::fromStdString(curr.key));
}

QVariantList Participants::viewerEntries(const Entry& entry) const {
    QVariantList result;
    for (const auto& key : entry.view.viewers) {
        const QString viewerKey = QString::fromStdString(key);
        const int at = indexOfKey(key);
        const Entry* viewer = at >= 0 ? &m_entries.at(at) : nullptr;
        result.append(QVariantMap{{"key", viewerKey},
                                  {"label", viewer ? value(*viewer, LabelRole) : QVariant(viewerKey)},
                                  {"avatarUrl", viewer ? viewer->avatarUrl : QString()},
                                  {"isYou", viewer && viewer->view.self}});
    }
    return result;
}

void Participants::refreshViewerIdentity(const QString& key) {
    const auto wanted = key.toStdString();
    for (int at = 0; at < m_entries.size(); ++at) {
        if (std::ranges::find(m_entries.at(at).view.viewers, wanted) != m_entries.at(at).view.viewers.end())
            emit dataChanged(index(at), index(at), {ViewersRole});
    }
}
