#include "calls/BroadcastTiles.h"
#include "app/QmlEnums.h"
#include "calls/Participants.h"
#include "calls/Tiles.h"

BroadcastTiles::BroadcastTiles(QObject* parent)
    : QSortFilterProxyModel(parent) {
    setFilterRole(Participants::KeyRole);
}

Tiles* BroadcastTiles::tiles() const { return qobject_cast<Tiles*>(sourceModel()); }

void BroadcastTiles::setTiles(Tiles* tiles) {
    if (sourceModel() == tiles)
        return;
    setSourceModel(tiles);
    emit tilesChanged();
}

QString BroadcastTiles::key() const { return m_key; }

void BroadcastTiles::setKey(const QString& key) {
    if (m_key == key)
        return;
    beginFilterChange();
    m_key = key;
    endFilterChange(Direction::Rows);
    emit keyChanged();
}

bool BroadcastTiles::filterAcceptsRow(int row, const QModelIndex& parent) const {
    const auto index = sourceModel()->index(row, 0, parent);
    return !m_key.isEmpty() && index.data(Participants::KeyRole).toString() == m_key &&
           index.data(Participants::KindRole).value<QmlTileKind::Value>() == QmlTileKind::Stream &&
           !index.data(Participants::IsYouRole).toBool();
}
