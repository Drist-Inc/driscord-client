#pragma once
#include "call/room_events.hpp"
#include <QAbstractListModel>
#include <QHash>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QtQml/qqmlregistration.h>
#include <optional>

class Participants : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Participants belong to a call")
public:
    enum Role
    {
        KeyRole = Qt::UserRole + 1,
        KindRole,
        AvatarUrlRole,
        LabelRole,
        VoiceRole,
        StreamingRole,
        CameraRole,
        WatchingRole,
        SpeakingRole,
        IsYouRole,
        SinkIdRole,
        StreamSinkIdRole,
        ScreenPausedRole,
        CameraPausedRole,
        ConnectionQualityRole,
        ViewersRole,
        UserIdRole,
        PeerIdRole,
        DisplayNameStyleRole,
        DisplayNameFontRole,
        DisplayNameColorRole,
    };

    explicit Participants(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    bool contains(const QString& key) const;
    int indexOf(const QString& key) const;
    std::optional<driscord::call::ParticipantView> participant(const QString& key) const;

    void upsert(const driscord::call::ParticipantView& participant);
    void upsert(const driscord::call::ParticipantView& participant,
                const QString& displayName,
                const QString& avatarUrl,
                const QString& displayNameStyle = {},
                const QString& displayNameFont = {},
                const QString& displayNameColor = {});
    void remove(const QString& key);
    void setIdentity(const QString& key,
                     const QString& displayName,
                     const QString& avatarUrl,
                     const QString& displayNameStyle = {},
                     const QString& displayNameFont = {},
                     const QString& displayNameColor = {});
    void setSpeaking(const QSet<QString>& keys);

private:
    struct Identity {
        QString displayName;
        QString avatarUrl;
        QString displayNameStyle;
        QString displayNameFont;
        QString displayNameColor;
    };

    struct Entry {
        driscord::call::ParticipantView view{};
        QString key;
        QString peerId{};
        QString label{};
        QString sinkId{};
        QString streamSinkId{};
        QStringList viewerKeys{};
        QString displayName{};
        QString avatarUrl{};
        QString displayNameStyle{};
        QString displayNameFont{};
        QString displayNameColor{};
        bool speaking = false;

        void refreshStrings(const Entry* before = nullptr);
    };

    int selfIndex() const;
    void upsert(const driscord::call::ParticipantView& participant, const std::optional<Identity>& identity);
    void
    insert(int at, const QString& key, const driscord::call::ParticipantView& participant, const Identity& identity);
    void update(int at,
                const QString& key,
                const driscord::call::ParticipantView& participant,
                const std::optional<Identity>& identity);
    void report(int at, const Entry& before);
    QVariantList viewerEntries(const Entry& entry) const;
    void refreshViewerIdentity(const QString& key);

    QList<Entry> m_entries;
    QHash<QString, int> m_rowByKey;
    QSet<QString> m_speaking;
};
