#pragma once
#include "call/enums.hpp"
#include <QAbstractListModel>
#include <QList>
#include <QSortFilterProxyModel>
#include <QString>
#include <QtQml/qqmlregistration.h>

class Participants;

class Tiles : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Tiles belong to a call")
    Q_PROPERTY(int focusedRow READ focusedRow NOTIFY focusedRowChanged)
public:
    explicit Tiles(Participants* participants, QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int focusedRow() const;
    void setFocus(driscord::call::TileKind kind, const QString& key);

signals:
    void focusedRowChanged();

private:
    struct Tile {
        driscord::call::TileKind kind;
        QString key;
        friend bool operator==(const Tile&, const Tile&) = default;
    };

    QList<Tile> wanted() const;
    void sync();
    void forward(const QModelIndex& from, const QModelIndex& to, const QList<int>& roles);
    void showFocus();

    Participants* m_participants;
    QList<Tile> m_tiles;
    QString m_focusKey;
    driscord::call::TileKind m_focusKind = driscord::call::TileKind::Participant;
    int m_focusedRow = -1;
};

class VisibleTiles : public QSortFilterProxyModel {
    Q_OBJECT
    QML_ELEMENT
public:
    enum class Presentation
    {
        All,
        Speaker,
        Video,
    };
    Q_ENUM(Presentation)
    Q_PROPERTY(Tiles* tiles READ tiles WRITE setTiles NOTIFY tilesChanged)
    Q_PROPERTY(QString excludedStream READ excludedStream WRITE setExcludedStream NOTIFY excludedStreamChanged)
    Q_PROPERTY(Presentation presentation READ presentation WRITE setPresentation NOTIFY presentationChanged)
    Q_PROPERTY(int focusedRow READ focusedRow NOTIFY focusedRowChanged)
    explicit VisibleTiles(QObject* parent = nullptr);
    Tiles* tiles() const;
    void setTiles(Tiles* tiles);
    QString excludedStream() const;
    void setExcludedStream(const QString& key);
    Presentation presentation() const;
    void setPresentation(Presentation presentation);
    int focusedRow() const;

signals:
    void tilesChanged();
    void excludedStreamChanged();
    void presentationChanged();
    void focusedRowChanged();

protected:
    bool filterAcceptsRow(int row, const QModelIndex& parent) const override;

private:
    void sourceDataChanged(const QModelIndex& first, const QModelIndex& last, const QList<int>& roles);
    void scheduleSpeakerUpdate();
    void updateSpeakerKey();
    QString selectSpeakerKey();

    QString m_excludedStream;
    Presentation m_presentation = Presentation::All;
    QString m_speakerKey;
    bool m_speakerHasSpoken = false;
    bool m_speakerUpdatePending = false;
    QList<QMetaObject::Connection> m_sourceConnections;
    QMetaObject::Connection m_focusConnection;
};
