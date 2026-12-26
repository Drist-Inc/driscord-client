#pragma once
#include "data/RecordModel.h"
#include "data/VoiceRooms.h"
#include <QHash>
#include <QList>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>
#include <functional>
#include <optional>
#include <vector>

class QAbstractItemModel;
class QTimer;

class VoiceChannels : public RecordModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Voice channels belong to a session")
    Q_PROPERTY(QVariantMap rooms READ rooms NOTIFY roomsChanged)
    Q_PROPERTY(QVariantMap serverActivity READ serverActivity NOTIFY serverActivityChanged)
public:
    struct Channel {
        int id = -1;
        QString name{};
        QString appearanceAccent{};
        bool operator==(const Channel&) const = default;
    };

    struct CallPlace {
        int serverId = -1;
        int channelId = -1;
        QAbstractItemModel* participants = nullptr;
        std::optional<qint64> roomElapsedMs{};
    };

    using Clock = std::function<qint64()>;

    explicit VoiceChannels(QObject* parent = nullptr, Clock now = {});

    void setChannels(const QList<Channel>& channels);
    void setChannels(const QList<Channel>& channels, int serverId, int channelId);
    void setRoomSnapshot(const VoiceRooms::Snapshot& snapshot);
    void setActivities(const QVariantMap& activities);
    QVariantMap rooms() const;
    void setServerActivity(const QVariantMap& activity);
    QVariantMap serverActivity() const;
    void setSelection(int serverId, int channelId);
    void setCall(const std::optional<CallPlace>& call);

signals:
    void roomsChanged();
    void serverActivityChanged();

private:
    using RecordModel::setRecords;

    void showRooms();
    void show();
    void updateElapsed();
    static QVariantMap memberRecord(const VoiceRooms::MemberSnapshot& member);

    struct TickingRow {
        int id = -1;
        qint64 startedAtMs = 0;
        QString elapsed;
    };

    Clock m_now;
    QTimer* m_ticker;
    QList<Channel> m_channels;
    std::vector<TickingRow> m_tickingRows;
    struct Room {
        int serverId;
        std::optional<qint64> startedAtMs;
        QVariantList members;
        bool operator==(const Room&) const = default;
    };
    QHash<int, Room> m_rooms;
    QVariantMap m_serverActivity;
    QVariantMap m_activities;
    QHash<int, RecordModel*> m_roomMembers;
    int m_serverId = -1;
    int m_selectedChannelId = -1;
    std::optional<CallPlace> m_call;
    std::optional<qint64> m_callStartedAtMs;
    QPointer<QAbstractItemModel> m_participants;
    QList<QMetaObject::Connection> m_participantsConnections;
};
