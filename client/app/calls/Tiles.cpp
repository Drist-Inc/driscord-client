#include "calls/Tiles.h"
#include "app/QmlEnums.h"
#include "calls/Participants.h"

using driscord::call::TileKind;

VisibleTiles::VisibleTiles(QObject* parent)
    : QSortFilterProxyModel(parent) {
    setFilterRole(Participants::KeyRole);
    connect(this, &QAbstractItemModel::rowsInserted, this, &VisibleTiles::focusedRowChanged);
    connect(this, &QAbstractItemModel::rowsRemoved, this, &VisibleTiles::focusedRowChanged);
    connect(this, &QAbstractItemModel::rowsMoved, this, &VisibleTiles::focusedRowChanged);
    connect(this, &QAbstractItemModel::modelReset, this, &VisibleTiles::focusedRowChanged);
    connect(this, &QAbstractItemModel::layoutChanged, this, &VisibleTiles::focusedRowChanged);
}

Tiles* VisibleTiles::tiles() const { return qobject_cast<Tiles*>(sourceModel()); }

void VisibleTiles::setTiles(Tiles* tiles) {
    if (sourceModel() == tiles)
        return;
    disconnect(m_focusConnection);
    for (const auto& connection : m_sourceConnections) disconnect(connection);
    m_sourceConnections.clear();
    setSourceModel(tiles);
    beginFilterChange();
    m_speakerKey.clear();
    m_speakerHasSpoken = false;
    if (tiles) {
        m_focusConnection = connect(tiles, &Tiles::focusedRowChanged, this, &VisibleTiles::focusedRowChanged);
        m_sourceConnections.append(
            connect(tiles,
                    &QAbstractItemModel::dataChanged,
                    this,
                    [this](const QModelIndex& first, const QModelIndex& last, const QList<int>& roles) {
                        sourceDataChanged(first, last, roles);
                    }));
        const auto updateSpeaker = [this] {
            if (m_presentation == Presentation::Speaker)
                updateSpeakerKey();
        };
        m_sourceConnections.append(connect(tiles, &QAbstractItemModel::rowsInserted, this, updateSpeaker));
        m_sourceConnections.append(connect(tiles, &QAbstractItemModel::rowsRemoved, this, updateSpeaker));
        m_sourceConnections.append(connect(tiles, &QAbstractItemModel::rowsMoved, this, updateSpeaker));
        m_sourceConnections.append(connect(tiles, &QAbstractItemModel::modelReset, this, updateSpeaker));
        m_sourceConnections.append(connect(tiles, &QAbstractItemModel::layoutChanged, this, updateSpeaker));
    }
    if (m_presentation == Presentation::Speaker)
        m_speakerKey = selectSpeakerKey();
    endFilterChange(Direction::Rows);
    emit tilesChanged();
    emit focusedRowChanged();
}

QString VisibleTiles::excludedStream() const { return m_excludedStream; }

void VisibleTiles::setExcludedStream(const QString& key) {
    if (m_excludedStream == key)
        return;
    beginFilterChange();
    m_excludedStream = key;
    endFilterChange(Direction::Rows);
    emit excludedStreamChanged();
    emit focusedRowChanged();
}

VisibleTiles::Presentation VisibleTiles::presentation() const { return m_presentation; }

void VisibleTiles::setPresentation(Presentation presentation) {
    if (m_presentation == presentation)
        return;
    beginFilterChange();
    m_presentation = presentation;
    if (m_presentation == Presentation::Speaker)
        m_speakerKey = selectSpeakerKey();
    endFilterChange(Direction::Rows);
    emit presentationChanged();
}

int VisibleTiles::focusedRow() const {
    const auto* source = tiles();
    return source ? mapFromSource(source->index(source->focusedRow())).row() : -1;
}

bool VisibleTiles::filterAcceptsRow(int row, const QModelIndex& parent) const {
    if (m_presentation == Presentation::All && m_excludedStream.isEmpty())
        return true;

    const auto index = sourceModel()->index(row, 0, parent);
    const auto kind = QmlTileKind::toCore(index.data(Participants::KindRole).value<QmlTileKind::Value>());
    const auto key = index.data(Participants::KeyRole).toString();
    switch (m_presentation) {
        case Presentation::All:
            return key != m_excludedStream || kind != TileKind::Stream;
        case Presentation::Speaker:
            return kind == TileKind::Participant && key == m_speakerKey;
        case Presentation::Video:
            if (kind == TileKind::Stream)
                return key != m_excludedStream && index.data(Participants::StreamingRole).toBool();
            if (kind == TileKind::Participant)
                return index.data(Participants::CameraRole).toBool();
            return false;
    }
    return false;
}

void VisibleTiles::sourceDataChanged(const QModelIndex&, const QModelIndex&, const QList<int>& roles) {
    const auto hasRole = [&roles](int role) { return roles.isEmpty() || roles.contains(role); };
    if (m_presentation == Presentation::Speaker && hasRole(Participants::SpeakingRole)) {
        scheduleSpeakerUpdate();
        return;
    }
    if (m_presentation == Presentation::Video &&
        (hasRole(Participants::CameraRole) || hasRole(Participants::StreamingRole) ||
         hasRole(Participants::KindRole))) {
        beginFilterChange();
        endFilterChange(Direction::Rows);
    }
}

void VisibleTiles::scheduleSpeakerUpdate() {
    if (m_speakerUpdatePending)
        return;
    m_speakerUpdatePending = true;
    QMetaObject::invokeMethod(
        this,
        [this] {
            m_speakerUpdatePending = false;
            if (m_presentation == Presentation::Speaker)
                updateSpeakerKey();
        },
        Qt::QueuedConnection);
}

void VisibleTiles::updateSpeakerKey() {
    const QString nextKey = selectSpeakerKey();
    if (nextKey == m_speakerKey)
        return;
    beginFilterChange();
    m_speakerKey = nextKey;
    endFilterChange(Direction::Rows);
}

QString VisibleTiles::selectSpeakerKey() {
    const auto* source = sourceModel();
    QString firstSpeaking;
    QString firstNonSelf;
    QString firstSelf;
    bool currentExists = false;
    bool currentSpeaking = false;
    if (source) {
        for (int row = 0; row < source->rowCount(); ++row) {
            const auto index = source->index(row, 0);
            if (index.data(Participants::KindRole).value<QmlTileKind::Value>() != QmlTileKind::Participant)
                continue;

            const QString key = index.data(Participants::KeyRole).toString();
            const bool self = index.data(Participants::IsYouRole).toBool();
            const bool speaking = index.data(Participants::SpeakingRole).toBool();
            if (key == m_speakerKey) {
                currentExists = true;
                currentSpeaking = speaking;
            }
            if (speaking && firstSpeaking.isEmpty())
                firstSpeaking = key;
            if (self && firstSelf.isEmpty())
                firstSelf = key;
            if (!self && firstNonSelf.isEmpty())
                firstNonSelf = key;
        }
    }

    if (currentSpeaking) {
        m_speakerHasSpoken = true;
        return m_speakerKey;
    }

    QString nextKey;
    if (!firstSpeaking.isEmpty()) {
        nextKey = firstSpeaking;
        m_speakerHasSpoken = true;
    } else if (m_speakerHasSpoken && currentExists) {
        return m_speakerKey;
    } else if (!firstNonSelf.isEmpty()) {
        nextKey = firstNonSelf;
        m_speakerHasSpoken = false;
    } else {
        nextKey = firstSelf;
        m_speakerHasSpoken = false;
    }

    return nextKey;
}

Tiles::Tiles(Participants* participants, QObject* parent)
    : QAbstractListModel(parent)
    , m_participants(participants) {
    connect(participants, &QAbstractItemModel::rowsInserted, this, &Tiles::sync);
    connect(participants, &QAbstractItemModel::rowsRemoved, this, &Tiles::sync);
    connect(participants, &QAbstractItemModel::rowsMoved, this, &Tiles::sync);
    connect(participants, &QAbstractItemModel::layoutChanged, this, &Tiles::sync);
    connect(participants, &QAbstractItemModel::modelReset, this, &Tiles::sync);
    connect(participants, &QAbstractItemModel::dataChanged, this, &Tiles::forward);
    sync();
}

int Tiles::rowCount(const QModelIndex& parent) const {
    if (parent.isValid())
        return 0;
    return static_cast<int>(m_tiles.size());
}

QVariant Tiles::data(const QModelIndex& index, int role) const {
    if (!checkIndex(index, CheckIndexOption::IndexIsValid | CheckIndexOption::ParentIsInvalid))
        return {};
    const Tile& tile = m_tiles.at(index.row());
    if (role == Participants::KindRole)
        return QVariant::fromValue(QmlTileKind::fromCore(tile.kind));
    if (role == Participants::KeyRole)
        return tile.key;
    const int row = m_participants->indexOf(tile.key);
    if (row < 0)
        return {};
    if (role == Participants::SinkIdRole && tile.kind == TileKind::Stream)
        role = Participants::StreamSinkIdRole;
    return m_participants->index(row).data(role);
}

QHash<int, QByteArray> Tiles::roleNames() const { return m_participants->roleNames(); }

int Tiles::focusedRow() const { return m_focusedRow; }

void Tiles::setFocus(TileKind kind, const QString& key) {
    m_focusKind = kind;
    m_focusKey = key;
    sync();
}

QList<Tiles::Tile> Tiles::wanted() const {
    QList<Tile> tiles;
    for (int row = 0; row < m_participants->rowCount(); ++row) {
        const QModelIndex index = m_participants->index(row);
        const QString key = index.data(Participants::KeyRole).toString();
        tiles.append({TileKind::Participant, key});
        if (index.data(Participants::StreamingRole).toBool() || (m_focusKind == TileKind::Stream && m_focusKey == key))
            tiles.append({TileKind::Stream, key});
    }
    return tiles;
}

void Tiles::sync() {
    const QList<Tile> next = wanted();
    for (int at = static_cast<int>(m_tiles.size()) - 1; at >= 0; --at) {
        if (next.contains(m_tiles.at(at)))
            continue;
        beginRemoveRows({}, at, at);
        m_tiles.removeAt(at);
        endRemoveRows();
    }
    for (int at = 0; at < next.size(); ++at) {
        if (at < m_tiles.size() && m_tiles.at(at) == next.at(at))
            continue;
        const int from = static_cast<int>(m_tiles.indexOf(next.at(at), at));
        if (from < 0) {
            beginInsertRows({}, at, at);
            m_tiles.insert(at, next.at(at));
            endInsertRows();
            continue;
        }
        beginMoveRows({}, from, from, {}, at);
        m_tiles.move(from, at);
        endMoveRows();
    }
    showFocus();
}

void Tiles::forward(const QModelIndex& from, const QModelIndex& to, const QList<int>& roles) {
    if (roles.isEmpty() || roles.contains(Participants::KeyRole) || roles.contains(Participants::StreamingRole))
        sync();
    for (int row = from.row(); row <= to.row(); ++row) {
        const QString key = m_participants->index(row).data(Participants::KeyRole).toString();
        for (int at = 0; at < m_tiles.size(); ++at) {
            if (m_tiles.at(at).key == key)
                emit dataChanged(index(at), index(at), roles);
        }
    }
}

void Tiles::showFocus() {
    const int row =
        m_focusKey.isEmpty() ? -1 : static_cast<int>(m_tiles.indexOf(Tile{.kind = m_focusKind, .key = m_focusKey}));
    if (row == m_focusedRow)
        return;
    m_focusedRow = row;
    emit focusedRowChanged();
}
