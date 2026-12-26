#include "calls/OverlayParticipants.h"

#include "calls/Participants.h"

OverlayParticipants::OverlayParticipants(QObject* parent)
    : QSortFilterProxyModel(parent) {
    setFilterRole(Participants::SpeakingRole);
    setDynamicSortFilter(true);
    connect(this, &QAbstractItemModel::rowsInserted, this, &OverlayParticipants::countChanged);
    connect(this, &QAbstractItemModel::rowsRemoved, this, &OverlayParticipants::countChanged);
    connect(this, &QAbstractItemModel::modelReset, this, &OverlayParticipants::countChanged);
}

bool OverlayParticipants::onlySpeaking() const { return m_onlySpeaking; }

void OverlayParticipants::setOnlySpeaking(bool onlySpeaking) {
    if (onlySpeaking == m_onlySpeaking)
        return;
    beginFilterChange();
    m_onlySpeaking = onlySpeaking;
    endFilterChange(Direction::Rows);
    emit onlySpeakingChanged();
}

int OverlayParticipants::count() const { return rowCount(); }

bool OverlayParticipants::filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const {
    return !m_onlySpeaking ||
           sourceModel()->index(sourceRow, 0, sourceParent).data(Participants::SpeakingRole).toBool();
}
