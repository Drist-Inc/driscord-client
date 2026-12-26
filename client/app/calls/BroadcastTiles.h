#pragma once

#include <QSortFilterProxyModel>
#include <QString>
#include <QtQml/qqmlregistration.h>

class Tiles;
Q_MOC_INCLUDE("calls/Tiles.h")

class BroadcastTiles : public QSortFilterProxyModel {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(Tiles* tiles READ tiles WRITE setTiles NOTIFY tilesChanged)
    Q_PROPERTY(QString key READ key WRITE setKey NOTIFY keyChanged)

public:
    explicit BroadcastTiles(QObject* parent = nullptr);
    Tiles* tiles() const;
    void setTiles(Tiles* tiles);
    QString key() const;
    void setKey(const QString& key);

signals:
    void tilesChanged();
    void keyChanged();

protected:
    bool filterAcceptsRow(int row, const QModelIndex& parent) const override;

private:
    QString m_key;
};
