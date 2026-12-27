#include "data/RecordModel.h"
#include <QDebug>
#include <QPointer>
#include <Qt>
#include <utility>
#include <vector>

namespace {
    constexpr auto kIdKey = "id";

    bool integerId(const QVariant& id) {
        return id.metaType().id() == QMetaType::Int || id.metaType().id() == QMetaType::LongLong;
    }

    struct PositionTree {
        std::vector<int> tree;

        void reset(int count) {
            tree.assign(static_cast<std::size_t>(count) + 1, 0);
            for (int i = 1; i <= count; ++i) {
                tree[static_cast<std::size_t>(i)] += 1;
                const int next = i + (i & -i);
                if (next <= count)
                    tree[static_cast<std::size_t>(next)] += tree[static_cast<std::size_t>(i)];
            }
        }

        void add(int index, int delta) {
            const int limit = static_cast<int>(tree.size());
            for (int i = index + 1; i < limit; i += (i & -i)) tree[static_cast<std::size_t>(i)] += delta;
        }

        int prefixSum(int index) const {
            if (index < 0)
                return 0;
            int sum = 0;
            for (int i = index + 1; i > 0; i -= (i & -i)) sum += tree[static_cast<std::size_t>(i)];
            return sum;
        }

        int pushOne() {
            const int pos = static_cast<int>(tree.size());
            int sum = 1;
            const int parent = pos - (pos & -pos);
            for (int j = pos - 1; j > parent; j -= (j & -j)) sum += tree[static_cast<std::size_t>(j)];
            tree.push_back(sum);
            return pos - 1;
        }
    };
} // namespace

bool RecordModel::Row::hasPresent(int index) const {
    if (index < 64)
        return (presentMask & (std::uint64_t{1} << index)) != 0;
    const int overflow = index - 64;
    return overflow >= 0 && overflow < presentOverflow.size() && presentOverflow.at(overflow) != 0;
}

void RecordModel::Row::setPresent(int index) {
    if (index < 64) {
        presentMask |= (std::uint64_t{1} << index);
        return;
    }
    const int overflow = index - 64;
    if (overflow >= presentOverflow.size())
        presentOverflow.resize(overflow + 1, 0);
    presentOverflow[overflow] = 1;
}

RecordModel::RecordModel(QList<QByteArray> roleKeys, QObject* parent)
    : QAbstractListModel(parent)
    , m_roleKeys(std::move(roleKeys)) {
    m_roleNames.reserve(m_roleKeys.size());
    m_roleKeyStrings.reserve(m_roleKeys.size());
    m_keyRoleIndices.reserve(m_roleKeys.size());

    for (int i = 0; i < m_roleKeys.size(); ++i) {
        const auto& key = m_roleKeys.at(i);
        const auto keyString = QString::fromUtf8(key);
        m_roleNames.insert(Qt::UserRole + 1 + i, key);
        m_roleKeyStrings.append(keyString);
        m_keyRoleIndices.insert(keyString, i);
        if (key == kIdKey)
            m_idRoleIndex = i;
    }
}

RecordModel::Row RecordModel::makeRow(const QVariantMap& record) const {
    Row row;
    row.values.resize(m_roleKeys.size());
    if (m_roleKeys.size() > 64)
        row.presentOverflow.resize(m_roleKeys.size() - 64, 0);

    for (auto it = record.cbegin(); it != record.cend(); ++it) {
        const auto roleIt = m_keyRoleIndices.constFind(it.key());
        if (roleIt != m_keyRoleIndices.cend()) {
            const int idx = roleIt.value();
            row.values[idx] = it.value();
            row.setPresent(idx);
        } else {
            row.extras.insert(it.key(), it.value());
        }
    }

    if (m_idRoleIndex >= 0)
        row.id = row.values.at(m_idRoleIndex);
    else
        row.id = row.extras.value(QLatin1String(kIdKey));
    return row;
}

bool RecordModel::matchesCurrent(const QVariantList& records) const {
    if (records.size() != m_rows.size())
        return false;
    for (int i = 0; i < records.size(); ++i) {
        if (makeRow(records.at(i).toMap()) != m_rows.at(i))
            return false;
    }
    return true;
}

int RecordModel::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : m_rows.size(); }

QVariant RecordModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size())
        return {};
    const int roleIndex = role - (Qt::UserRole + 1);
    if (roleIndex < 0 || roleIndex >= m_roleKeys.size())
        return {};
    return m_rows.at(index.row()).values.at(roleIndex);
}

QHash<int, QByteArray> RecordModel::roleNames() const { return m_roleNames; }

QVariantMap RecordModel::get(int row) const {
    if (row < 0 || row >= m_rows.size())
        return {};
    const auto& entry = m_rows.at(row);
    QVariantMap map = entry.extras;
    for (int i = 0; i < m_roleKeyStrings.size(); ++i) {
        if (entry.hasPresent(i))
            map.insert(m_roleKeyStrings.at(i), entry.values.at(i));
    }
    return map;
}

void RecordModel::rebuildIdIndex() const {
    m_intIdIndex.clear();
    m_strIdIndex.clear();
    if (m_rows.isEmpty()) {
        m_idIndexState = IdIndexState::None;
        return;
    }

    bool allInt = true;
    bool allStr = true;
    bool unique = true;
    for (int row = 0; row < m_rows.size(); ++row) {
        const QVariant& id = m_rows.at(row).id;
        if (allInt && integerId(id)) {
            allStr = false;
            const auto key = id.toLongLong();
            if (m_intIdIndex.contains(key)) {
                unique = false;
                break;
            }
            m_intIdIndex.insert(key, row);
        } else if (allStr && id.metaType().id() == QMetaType::QString) {
            allInt = false;
            const auto key = id.toString();
            if (m_strIdIndex.contains(key)) {
                unique = false;
                break;
            }
            m_strIdIndex.insert(key, row);
        } else {
            allInt = false;
            allStr = false;
            break;
        }
    }

    if (unique && allInt) {
        m_strIdIndex.clear();
        m_idIndexState = IdIndexState::Integer;
    } else if (unique && allStr) {
        m_intIdIndex.clear();
        m_idIndexState = IdIndexState::String;
    } else {
        m_intIdIndex.clear();
        m_strIdIndex.clear();
        m_idIndexState = IdIndexState::None;
    }
}

int RecordModel::indexOfId(const QVariant& id) const {
    if (m_idIndexState == IdIndexState::Dirty)
        rebuildIdIndex();

    if (m_idIndexState == IdIndexState::Integer && integerId(id))
        return m_intIdIndex.value(id.toLongLong(), -1);
    if (m_idIndexState == IdIndexState::String && id.metaType().id() == QMetaType::QString)
        return m_strIdIndex.value(id.toString(), -1);

    for (int row = 0; row < m_rows.size(); ++row) {
        if (m_rows.at(row).id == id)
            return row;
    }
    return -1;
}

bool RecordModel::applyMutation(const PendingMutation& mutation) {
    switch (mutation.kind) {
        case PendingMutation::Kind::Row:
            return applyRowUpdate(mutation.id, mutation.record);
        case PendingMutation::Kind::Field:
            return applyFieldUpdate(mutation.id, mutation.key, mutation.value);
    }
    qWarning() << "[record-model] unknown pending mutation kind" << static_cast<int>(mutation.kind);
    return false;
}

bool RecordModel::drainPending() {
    const QPointer<RecordModel> alive(this);
    bool anyChanged = false;
    while (m_pendingRecords || !m_pendingMutations.empty()) {
        if (m_pendingRecords) {
            auto next = std::move(*m_pendingRecords);
            m_pendingRecords.reset();
            if (applyRecords(next))
                anyChanged = true;
            if (!alive)
                return anyChanged;
            continue;
        }
        auto mutation = std::move(m_pendingMutations.front());
        m_pendingMutations.pop_front();
        if (applyMutation(mutation))
            anyChanged = true;
        if (!alive)
            return anyChanged;
    }
    m_updating = false;
    return anyChanged;
}

bool RecordModel::setRecords(const QVariantList& records, const QVariantList* previous) {
    if (m_updating) {
        const bool changed = !matchesCurrent(records);
        m_pendingRecords = records;
        m_pendingMutations.clear();
        return changed;
    }

    m_updating = true;
    const QPointer<RecordModel> alive(this);
    bool anyChanged = applyRecords(records, previous);
    if (!alive)
        return anyChanged;
    const bool drained = drainPending();
    return anyChanged || drained;
}

bool RecordModel::updateRow(const QVariant& id, const QVariantMap& record) {
    if (m_updating) {
        m_pendingMutations.push_back(PendingMutation{
            .kind = PendingMutation::Kind::Row,
            .id = id,
            .record = record,
        });
        return true;
    }

    m_updating = true;
    const QPointer<RecordModel> alive(this);
    const bool changed = applyRowUpdate(id, record);
    if (!alive)
        return changed;
    (void) drainPending();
    return changed;
}

bool RecordModel::updateField(const QVariant& id, const QString& key, const QVariant& value) {
    if (m_updating) {
        m_pendingMutations.push_back(PendingMutation{
            .kind = PendingMutation::Kind::Field,
            .id = id,
            .key = key,
            .value = value,
        });
        return true;
    }

    m_updating = true;
    const QPointer<RecordModel> alive(this);
    const bool changed = applyFieldUpdate(id, key, value);
    if (!alive)
        return changed;
    (void) drainPending();
    return changed;
}

bool RecordModel::applyRowUpdate(const QVariant& id, const QVariantMap& record) {
    const int row = indexOfId(id);
    if (row < 0)
        return false;

    const auto& previous = m_rows.at(row);
    Row replacement = makeRow(record);
    if (previous == replacement)
        return false;

    QList<int> changedRoles;
    for (int r = 0; r < m_roleKeys.size(); ++r) {
        if (previous.values.at(r) != replacement.values.at(r))
            changedRoles.append(Qt::UserRole + 1 + r);
    }

    const bool idChanged = previous.id != replacement.id || previous.id.metaType() != replacement.id.metaType();
    m_rows[row] = std::move(replacement);
    if (idChanged)
        m_idIndexState = IdIndexState::Dirty;

    if (!changedRoles.isEmpty())
        emit dataChanged(index(row), index(row), changedRoles);
    return true;
}

bool RecordModel::applyFieldUpdate(const QVariant& id, const QString& key, const QVariant& value) {
    const int row = indexOfId(id);
    if (row < 0)
        return false;

    auto& existing = m_rows[row];
    const auto roleIt = m_keyRoleIndices.constFind(key);
    if (roleIt != m_keyRoleIndices.cend()) {
        const int roleIndex = roleIt.value();
        if (existing.hasPresent(roleIndex) && existing.values.at(roleIndex) == value)
            return false;

        const bool idChanged = roleIndex == m_idRoleIndex && existing.id != value;
        existing.values[roleIndex] = value;
        existing.setPresent(roleIndex);
        if (roleIndex == m_idRoleIndex)
            existing.id = value;
        if (idChanged)
            m_idIndexState = IdIndexState::Dirty;

        emit dataChanged(index(row), index(row), {Qt::UserRole + 1 + roleIndex});
        return true;
    }

    if (existing.extras.contains(key) && existing.extras.value(key) == value)
        return false;

    const bool idChanged = key == QLatin1String(kIdKey) && existing.id != value;
    existing.extras.insert(key, value);
    if (key == QLatin1String(kIdKey))
        existing.id = value;
    if (idChanged)
        m_idIndexState = IdIndexState::Dirty;
    return true;
}

bool RecordModel::applyRecords(const QVariantList& records, const QVariantList* previous) {
    QList<Row> target;
    QHash<qint64, int> targetIntIndex;
    QHash<QString, int> targetStrIndex;
    bool allIntegerIds = true;
    bool allStringIds = true;
    bool targetUniqueInt = true;
    bool targetUniqueStr = true;
    target.reserve(records.size());

    // A paged timeline or cached roster keeps its previous maps. Reuse shared role vectors
    // for unchanged rows even when an item moves or shifts by +/-1 or arbitrary positions.
    const bool reuse = previous && previous->size() == m_rows.size();
    if (reuse && m_idIndexState == IdIndexState::Dirty)
        rebuildIdIndex();
    const bool fastIdLookup = m_idIndexState == IdIndexState::Integer || m_idIndexState == IdIndexState::String;
    const auto delta = records.size() - m_rows.size();
    const auto shared = [&](qsizetype index, const QVariantMap& record) {
        return reuse && index >= 0 && index < previous->size() && record.isSharedWith(previous->at(index).toMap());
    };
    const auto findReusable = [&](int i, const QVariantMap& record) -> std::optional<qsizetype> {
        if (!reuse)
            return std::nullopt;
        if (shared(i, record))
            return i;
        if (delta != 0 && shared(i - delta, record))
            return i - delta;
        if (shared(i - 1, record))
            return i - 1;
        if (shared(i + 1, record))
            return i + 1;
        if (fastIdLookup) {
            if (const auto idIt = record.constFind(QLatin1String(kIdKey)); idIt != record.cend()) {
                int oldIdx = -1;
                if (m_idIndexState == IdIndexState::Integer && integerId(idIt.value()))
                    oldIdx = m_intIdIndex.value(idIt.value().toLongLong(), -1);
                else if (m_idIndexState == IdIndexState::String && idIt.value().metaType().id() == QMetaType::QString)
                    oldIdx = m_strIdIndex.value(idIt.value().toString(), -1);
                if (oldIdx >= 0 && shared(oldIdx, record))
                    return oldIdx;
            }
        }
        return std::nullopt;
    };
    for (int i = 0; i < records.size(); ++i) {
        const auto record = records.at(i).toMap();
        const auto reusedIdx = findReusable(i, record);
        Row row = reusedIdx ? m_rows.at(*reusedIdx) : makeRow(record);
        const QVariant& id = row.id;
        allIntegerIds = allIntegerIds && integerId(id);
        allStringIds = allStringIds && id.metaType().id() == QMetaType::QString;
        if (integerId(id)) {
            const auto key = id.toLongLong();
            if (targetIntIndex.contains(key))
                targetUniqueInt = false;
            else
                targetIntIndex.insert(key, i);
        } else if (id.metaType().id() == QMetaType::QString) {
            const auto key = id.toString();
            if (targetStrIndex.contains(key))
                targetUniqueStr = false;
            else
                targetStrIndex.insert(key, i);
        }
        target.append(std::move(row));
    }

    if (target == m_rows)
        return false;

    const QPointer<RecordModel> alive(this);
    bool changed = false;

    if (m_rows.isEmpty() && !target.isEmpty()) {
        beginInsertRows({}, 0, target.size() - 1);
        m_rows = std::move(target);
        m_idIndexState = IdIndexState::Dirty;
        endInsertRows();
        return true;
    }

    const auto containsId = [&](const QVariant& id) {
        if (allIntegerIds && integerId(id))
            return targetIntIndex.contains(id.toLongLong());
        if (allStringIds && id.metaType().id() == QMetaType::QString)
            return targetStrIndex.contains(id.toString());
        for (const auto& row : target) {
            if (row.id == id)
                return true;
        }
        return false;
    };

    for (int row = m_rows.size() - 1; row >= 0;) {
        if (containsId(m_rows.at(row).id)) {
            --row;
            continue;
        }
        int first = row;
        while (first > 0 && !containsId(m_rows.at(first - 1).id)) --first;
        beginRemoveRows({}, first, row);
        m_rows.erase(m_rows.begin() + first, m_rows.begin() + row + 1);
        m_idIndexState = IdIndexState::Dirty;
        endRemoveRows();
        changed = true;
        if (!alive || m_pendingRecords)
            return changed;
        row = first - 1;
    }

    QHash<qint64, int> origIntIndex;
    QHash<QString, int> origStrIndex;
    PositionTree positions;
    bool currentAllInt = allIntegerIds && targetUniqueInt;
    bool currentAllStr = !currentAllInt && allStringIds && targetUniqueStr;
    if (currentAllInt) {
        origIntIndex.reserve(m_rows.size());
        for (int row = 0; row < m_rows.size(); ++row) {
            const auto& id = m_rows.at(row).id;
            if (!integerId(id)) {
                currentAllInt = false;
                break;
            }
            const auto key = id.toLongLong();
            if (origIntIndex.contains(key)) {
                currentAllInt = false;
                break;
            }
            origIntIndex.insert(key, row);
        }
    } else if (currentAllStr) {
        origStrIndex.reserve(m_rows.size());
        for (int row = 0; row < m_rows.size(); ++row) {
            const auto& id = m_rows.at(row).id;
            if (id.metaType().id() != QMetaType::QString) {
                currentAllStr = false;
                break;
            }
            const auto key = id.toString();
            if (origStrIndex.contains(key)) {
                currentAllStr = false;
                break;
            }
            origStrIndex.insert(key, row);
        }
    }

    bool indexValid = currentAllInt || currentAllStr;
    if (indexValid)
        positions.reset(m_rows.size());

    const auto rebuildPositions = [&](int fromRow) {
        const int remaining = m_rows.size() - fromRow;
        positions.reset(remaining);
        if (currentAllInt) {
            origIntIndex.clear();
            origIntIndex.reserve(remaining);
            for (int r = fromRow; r < m_rows.size(); ++r)
                origIntIndex.insert(m_rows.at(r).id.toLongLong(), r - fromRow);
        } else if (currentAllStr) {
            origStrIndex.clear();
            origStrIndex.reserve(remaining);
            for (int r = fromRow; r < m_rows.size(); ++r) origStrIndex.insert(m_rows.at(r).id.toString(), r - fromRow);
        }
        indexValid = true;
    };

    const auto findOrig = [&](const QVariant& id) -> int {
        if (currentAllInt) {
            const auto it = origIntIndex.constFind(id.toLongLong());
            return it != origIntIndex.cend() ? it.value() : -1;
        }
        if (currentAllStr) {
            const auto it = origStrIndex.constFind(id.toString());
            return it != origStrIndex.cend() ? it.value() : -1;
        }
        return -1;
    };

    const auto consumeOrig = [&](const QVariant& id) {
        if (!indexValid)
            return;
        if (currentAllInt) {
            const auto it = origIntIndex.find(id.toLongLong());
            if (it != origIntIndex.end()) {
                positions.add(it.value(), -1);
                origIntIndex.erase(it);
            }
        } else if (currentAllStr) {
            const auto it = origStrIndex.find(id.toString());
            if (it != origStrIndex.end()) {
                positions.add(it.value(), -1);
                origStrIndex.erase(it);
            }
        }
    };

    const auto findCurrent = [&](int fromRow, const QVariant& id) -> int {
        if (currentAllInt || currentAllStr) {
            if (!indexValid)
                rebuildPositions(fromRow);
            const int orig = findOrig(id);
            return orig >= 0 ? fromRow + positions.prefixSum(orig - 1) : -1;
        }
        for (int row = fromRow; row < m_rows.size(); ++row) {
            if (m_rows.at(row).id == id)
                return row;
        }
        return -1;
    };

    for (int i = 0; i < target.size();) {
        const QVariant& id = target.at(i).id;
        const int current = (i < m_rows.size() && m_rows.at(i).id == id) ? i : findCurrent(i, id);
        if (current < 0) {
            int end = i;
            if (currentAllInt || currentAllStr) {
                while (end + 1 < target.size() && findCurrent(i, target.at(end + 1).id) < 0) ++end;
            }
            beginInsertRows({}, i, end);
            if (i == m_rows.size()) {
                m_rows.reserve(m_rows.size() + (end - i + 1));
                for (int k = i; k <= end; ++k) m_rows.append(target.at(k));
            } else if (end == i) {
                m_rows.insert(i, target.at(i));
            } else {
                QList<Row> updated;
                updated.reserve(m_rows.size() + (end - i + 1));
                for (int k = 0; k < i; ++k) updated.append(std::move(m_rows[k]));
                for (int k = i; k <= end; ++k) updated.append(target.at(k));
                for (int k = i; k < m_rows.size(); ++k) updated.append(std::move(m_rows[k]));
                m_rows = std::move(updated);
            }
            m_idIndexState = IdIndexState::Dirty;
            endInsertRows();
            changed = true;
            if (!alive || m_pendingRecords)
                return changed;
            i = end + 1;
            continue;
        }

        if (current != i) {
            int deferred = -1;
            if (current == i + 1 && m_rows.size() == target.size()) {
                const QVariant& movedId = m_rows.at(i).id;
                if (currentAllInt) {
                    const auto it = targetIntIndex.constFind(movedId.toLongLong());
                    if (it != targetIntIndex.cend() && it.value() >= i + 1)
                        deferred = it.value();
                } else if (currentAllStr) {
                    const auto it = targetStrIndex.constFind(movedId.toString());
                    if (it != targetStrIndex.cend() && it.value() >= i + 1)
                        deferred = it.value();
                } else {
                    for (int k = i + 1; k < target.size(); ++k) {
                        if (target.at(k).id == movedId) {
                            deferred = k;
                            break;
                        }
                    }
                }
            }

            if (deferred >= 0) {
                const QVariant movedId = m_rows.at(i).id;
                beginMoveRows({}, i, i, {}, deferred + 1);
                m_rows.move(i, deferred);
                m_idIndexState = IdIndexState::Dirty;
                endMoveRows();
                changed = true;
                if (!alive || m_pendingRecords)
                    return changed;
                if (indexValid) {
                    if (deferred == m_rows.size() - 1) {
                        const int oldOrig = findOrig(movedId);
                        if (oldOrig >= 0)
                            positions.add(oldOrig, -1);
                        const int newOrig = positions.pushOne();
                        if (currentAllInt)
                            origIntIndex.insert(movedId.toLongLong(), newOrig);
                        else if (currentAllStr)
                            origStrIndex.insert(movedId.toString(), newOrig);
                    } else {
                        indexValid = false;
                    }
                }
            } else {
                beginMoveRows({}, current, current, {}, i);
                m_rows.move(current, i);
                m_idIndexState = IdIndexState::Dirty;
                endMoveRows();
                changed = true;
                if (!alive || m_pendingRecords)
                    return changed;
            }
        }

        if (m_rows.at(i) != target.at(i)) {
            QList<int> changedRoles;
            const auto& existing = m_rows.at(i);
            const auto& replacement = target.at(i);
            const bool idChanged = existing.id != replacement.id || existing.id.metaType() != replacement.id.metaType();
            for (int r = 0; r < m_roleKeys.size(); ++r) {
                if (existing.values.at(r) != replacement.values.at(r))
                    changedRoles.append(Qt::UserRole + 1 + r);
            }
            m_rows[i] = replacement;
            if (idChanged)
                m_idIndexState = IdIndexState::Dirty;
            if (!changedRoles.isEmpty())
                emit dataChanged(index(i), index(i), changedRoles);
            changed = true;
            if (!alive || m_pendingRecords)
                return changed;
        }

        consumeOrig(id);
        ++i;
    }

    if (m_rows.size() > target.size()) {
        beginRemoveRows({}, target.size(), m_rows.size() - 1);
        m_rows.erase(m_rows.begin() + target.size(), m_rows.end());
        m_idIndexState = IdIndexState::Dirty;
        endRemoveRows();
        changed = true;
    }

    return changed;
}

int RecordModel::count() const { return m_rows.size(); }
