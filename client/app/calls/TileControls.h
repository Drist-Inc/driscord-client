#pragma once
#include "app/QmlEnums.h"
#include "call/policy/tile_controls.hpp"
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QtQml/qqmlregistration.h>
#include <optional>

class Participants;
class QModelIndex;

class TileControls : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(Participants* participants READ participants WRITE setParticipants NOTIFY targetChanged)
    Q_PROPERTY(QmlTileKind::Value kind READ kind WRITE setKind NOTIFY targetChanged)
    Q_PROPERTY(QString key READ key WRITE setKey NOTIFY targetChanged)
    Q_PROPERTY(bool watch READ watch NOTIFY changed)
    Q_PROPERTY(bool leaveStream READ leaveStream NOTIFY changed)
    Q_PROPERTY(bool volume READ volume NOTIFY changed)
    Q_PROPERTY(bool ownVoice READ ownVoice NOTIFY changed)
    Q_PROPERTY(bool streamStats READ streamStats NOTIFY changed)
    Q_PROPERTY(bool stopSharing READ stopSharing NOTIFY changed)
public:
    explicit TileControls(QObject* parent = nullptr);

    Participants* participants() const;
    void setParticipants(Participants* participants);
    QmlTileKind::Value kind() const;
    void setKind(QmlTileKind::Value kind);
    QString key() const;
    void setKey(const QString& key);

    bool present() const;
    bool watch() const;
    bool leaveStream() const;
    bool volume() const;
    bool ownVoice() const;
    bool streamStats() const;
    bool stopSharing() const;

signals:
    void targetChanged();
    void changed();
    void gone();

private:
    void onDataChanged(const QModelIndex& from, const QModelIndex& to, const QList<int>& roles);
    void refresh();

    QPointer<Participants> m_participants;
    QmlTileKind::Value m_kind = QmlTileKind::Participant;
    QString m_key;
    std::optional<driscord::call::TileControls> m_controls;
};
