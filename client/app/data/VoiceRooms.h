#pragma once
#include "api/presence/rooms.hpp"
#include <QObject>
#include <QString>
#include <QVariantMap>
#include <functional>
#include <map>
#include <optional>
#include <vector>

class UserDirectory;

class VoiceRooms : public QObject {
    Q_OBJECT
public:
    using Clock = driscord::presence::Rooms::Clock;

    struct MemberSnapshot {
        QString id;
        int userId = -1;
        QString username;
        QString label;
        QString avatarUrl;
        QString displayNameStyle;
        QString displayNameFont;
        QString displayNameColor;
        int voice = 0;
        bool streaming = false;
        bool camera = false;
        bool operator==(const MemberSnapshot&) const = default;
    };

    struct RoomSnapshot {
        int serverId = 0;
        std::optional<qint64> startedAtMs;
        std::vector<MemberSnapshot> members;
        bool operator==(const RoomSnapshot&) const = default;
    };

    using Snapshot = std::map<int, RoomSnapshot>;

    explicit VoiceRooms(UserDirectory* users, QObject* parent = nullptr, Clock now = {});

    driscord::presence::Rooms& core();
    const Snapshot& snapshot() const;
    QVariantMap serverActivity() const;

signals:
    void roomsChanged();
    void memberPresenceChanged();

private:
    bool hasRoomUser(qint64 userId) const;
    void rebuild(bool coreChanged);

    UserDirectory* m_users;
    driscord::presence::Rooms m_core;
    Snapshot m_snapshot;
};
