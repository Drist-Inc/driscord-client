#include "settings/SettingsSearchModel.h"

#include <QScopedValueRollback>
#include <QSet>

#include <algorithm>
#include <utility>

namespace {
    bool sameHitKeys(const QList<SettingsSearchHit>& first, const QList<SettingsSearchHit>& second) {
        return first.size() == second.size() &&
               std::equal(first.cbegin(), first.cend(), second.cbegin(), [](const auto& left, const auto& right) {
                   return left.key == right.key;
               });
    }
} // namespace

SettingsSearchModel::SettingsSearchModel(QObject* parent)
    : QAbstractListModel(parent) {
    if (!m_russian.load(QStringLiteral(":/translations/driscord_ru.qm")))
        qFatal("The bundled Russian translation is missing");
    m_rebuildTimer.setSingleShot(true);
    m_rebuildTimer.setInterval(0);
    connect(&m_rebuildTimer, &QTimer::timeout, this, &SettingsSearchModel::rebuildSnapshot);
}

SettingsSearchModel::~SettingsSearchModel() {
    m_rebuildTimer.stop();
    for (const auto& connection : std::as_const(m_connections)) disconnect(connection);
    for (const auto& connection : std::as_const(m_languageConnections)) disconnect(connection);
}

void SettingsSearchModel::classBegin() { m_complete = false; }

void SettingsSearchModel::componentComplete() {
    m_complete = true;
    rebuildSnapshot();
}

LanguageSettings* SettingsSearchModel::languageSettings() const { return m_languageSettings; }

void SettingsSearchModel::setLanguageSettings(LanguageSettings* settings) {
    if (m_languageSettings == settings)
        return;

    for (const auto& connection : std::as_const(m_languageConnections)) disconnect(connection);
    m_languageConnections.clear();
    m_languageSettings = settings;
    if (settings) {
        m_languageConnections.append(
            connect(settings, &LanguageSettings::languageChanged, this, &SettingsSearchModel::retranslate));
        m_languageConnections.append(connect(settings, &QObject::destroyed, this, [this] {
            retranslate();
            emit languageSettingsChanged();
        }));
    }
    retranslate();
    emit languageSettingsChanged();
}

QString SettingsSearchModel::contextKey() const { return m_contextKey; }

void SettingsSearchModel::setContextKey(const QString& key) {
    if (m_contextKey == key)
        return;

    m_contextKey = key;
    if (m_complete)
        setQuery({});
    emit contextKeyChanged();
}

QString SettingsSearchModel::query() const { return m_query; }

void SettingsSearchModel::setQuery(const QString& query) {
    if (m_query == query)
        return;

    ensureSnapshot();
    m_query = query;
    updateResults();
    emit queryChanged();
}

QQmlListProperty<SettingsSearchSection> SettingsSearchModel::sections() {
    return {this, this, &append, &count, &at, &clear};
}

void SettingsSearchModel::append(QQmlListProperty<SettingsSearchSection>* list, SettingsSearchSection* section) {
    auto* model = static_cast<SettingsSearchModel*>(list->data);
    if (!section || model->m_sections.contains(section))
        return;

    model->m_sections.append(section);
    model->rebuildSnapshot();
    emit model->sectionsChanged();
}

qsizetype SettingsSearchModel::count(QQmlListProperty<SettingsSearchSection>* list) {
    return static_cast<SettingsSearchModel*>(list->data)->m_sections.size();
}

SettingsSearchSection* SettingsSearchModel::at(QQmlListProperty<SettingsSearchSection>* list, qsizetype index) {
    return static_cast<SettingsSearchModel*>(list->data)->m_sections.value(index);
}

void SettingsSearchModel::clear(QQmlListProperty<SettingsSearchSection>* list) {
    auto* model = static_cast<SettingsSearchModel*>(list->data);
    if (model->m_sections.isEmpty())
        return;

    model->m_sections.clear();
    model->rebuildSnapshot();
    emit model->sectionsChanged();
}

int SettingsSearchModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(m_hits.size());
}

QVariant SettingsSearchModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.model() != this || index.column() != 0 || index.row() < 0 ||
        index.row() >= m_hits.size())
        return {};

    const auto& hit = m_hits[index.row()];
    const auto record = m_records.constFind(hit.key);
    if (record == m_records.cend())
        return {};

    switch (role) {
        case KeyRole:
            return hit.key;
        case SectionIdRole:
            return record->sectionId;
        case TitleRole:
            return record->title;
        case HintRole:
            return record->hint;
        case PathRole:
            return record->path;
        case AvailabilityRole:
            return record->availability;
        case DisabledReasonRole:
            return record->disabledReason;
        case TargetLabelRole:
            return record->targetLabel;
        case FuzzyRole:
            return hit.fuzzy;
        case LayoutCorrectedRole:
            return hit.layoutCorrected;
    }
    return {};
}

QHash<int, QByteArray> SettingsSearchModel::roleNames() const {
    return {
        {KeyRole, "key"},
        {SectionIdRole, "sectionId"},
        {TitleRole, "title"},
        {HintRole, "hint"},
        {PathRole, "path"},
        {AvailabilityRole, "availability"},
        {DisabledReasonRole, "disabledReason"},
        {TargetLabelRole, "targetLabel"},
        {FuzzyRole, "fuzzy"},
        {LayoutCorrectedRole, "layoutCorrected"},
    };
}

SettingsSearchEntry* SettingsSearchModel::entry(const QString& key) const {
    ensureSnapshot();
    return m_records.value(key).entry;
}

QStringList SettingsSearchModel::includedKeys() const {
    ensureSnapshot();
    return m_includedKeys;
}

QString SettingsSearchModel::russian(const QString& context, const QString& source) const {
    if (source.isEmpty())
        return {};

    const auto translated = m_russian.translate(context.toUtf8().constData(), source.toUtf8().constData());
    return translated.isEmpty() ? source : translated;
}

QString SettingsSearchModel::display(const QString& context, const QString& source) const {
    return m_languageSettings && m_languageSettings->language() == QLatin1StringView("ru") ? russian(context, source)
                                                                                           : source;
}

void SettingsSearchModel::updateDisplayText() {
    for (const auto& section : std::as_const(m_sections)) {
        if (!section)
            continue;

        section->setDisplayTitle(display(section->translationContext(), section->titleSource()));
        for (const auto& entry : std::as_const(section->m_entries))
            if (entry)
                entry->setDisplayText(display(entry->translationContext(), entry->titleSource()),
                                      display(entry->translationContext(), entry->hintSource()));
    }

    for (auto& record : m_records) {
        if (!record.entry || !record.section)
            continue;

        record.title = record.entry->title();
        record.hint = record.entry->hint();
        record.path = record.section->title();
    }
}

void SettingsSearchModel::retranslate() {
    ensureSnapshot();
    updateDisplayText();
    if (!m_hits.isEmpty())
        emit dataChanged(index(0, 0), index(static_cast<int>(m_hits.size()) - 1, 0), {TitleRole, HintRole, PathRole});
}

void SettingsSearchModel::scheduleRebuild() {
    if (!m_complete)
        return;

    m_snapshotDirty = true;
    if (!m_rebuildTimer.isActive())
        m_rebuildTimer.start();
}

void SettingsSearchModel::ensureSnapshot() const {
    if (m_complete && m_snapshotDirty && !m_rebuilding)
        const_cast<SettingsSearchModel*>(this)->rebuildSnapshot();
}

void SettingsSearchModel::rebuildSnapshot() {
    if (!m_complete)
        return;

    m_snapshotDirty = false;
    m_rebuildTimer.stop();
    const QScopedValueRollback rebuilding(m_rebuilding, true);

    for (const auto& connection : std::as_const(m_connections)) disconnect(connection);
    m_connections.clear();
    m_sections.removeIf([](const auto& section) { return section.isNull(); });
    QList<SettingsSearchDocument> documents;
    QHash<QString, Record> records;
    QStringList includedKeys;
    QSet<QString> seenKeys;
    int order = 0;
    for (const auto& section : std::as_const(m_sections)) {
        m_connections.append(
            connect(section, &SettingsSearchSection::metadataChanged, this, &SettingsSearchModel::scheduleRebuild));
        m_connections.append(
            connect(section, &SettingsSearchSection::entriesChanged, this, &SettingsSearchModel::scheduleRebuild));
        m_connections.append(connect(section, &QObject::destroyed, this, [this] {
            scheduleRebuild();
            emit sectionsChanged();
        }));
        for (const auto& entry : std::as_const(section->m_entries)) {
            if (!entry)
                continue;

            m_connections.append(
                connect(entry, &SettingsSearchEntry::metadataChanged, this, &SettingsSearchModel::scheduleRebuild));
            const auto key = entry->key();
            if (key.isEmpty())
                continue;
            if (seenKeys.contains(key)) {
                qWarning("SettingsSearchModel: duplicate key '%s'", qPrintable(key));
                continue;
            }
            seenKeys.insert(key);
            if (!entry->included())
                continue;

            const auto context = entry->translationContext();
            documents.append({
                .key = key,
                .titles = {entry->titleSource(), russian(context, entry->titleSource())},
                .aliases = {entry->aliasesSource(), russian(context, entry->aliasesSource())},
                .hints = {entry->hintSource(), russian(context, entry->hintSource())},
                .order = order++,
            });
            records.insert(key,
                           {
                               .entry = entry,
                               .section = section,
                               .sectionId = section->sectionId(),
                               .title = display(context, entry->titleSource()),
                               .hint = display(context, entry->hintSource()),
                               .path = display(section->translationContext(), section->titleSource()),
                               .availability = entry->availability(),
                               .disabledReason = entry->availability() == SettingsSearchEntry::Disabled
                                                     ? entry->disabledReason()
                                                     : QString(),
                               .targetLabel = entry->targetLabel(),
                           });
            includedKeys.append(key);
        }
    }

    auto hits = matchSettings(
        m_query,
        std::span<const SettingsSearchDocument>(documents.constData(), static_cast<std::size_t>(documents.size())));
    const bool sameKeys = sameHitKeys(m_hits, hits);
    if (!sameKeys)
        beginResetModel();

    m_documents = std::move(documents);
    m_records = std::move(records);
    m_includedKeys = std::move(includedKeys);
    m_hits = std::move(hits);
    updateDisplayText();
    if (!sameKeys)
        endResetModel();
    else if (!m_hits.isEmpty())
        emit dataChanged(index(0, 0), index(static_cast<int>(m_hits.size()) - 1, 0));
}

void SettingsSearchModel::applyHits(QList<SettingsSearchHit> hits) {
    QSet<QString> nextKeys;
    nextKeys.reserve(hits.size());
    for (const auto& hit : hits) nextKeys.insert(hit.key);

    for (qsizetype row = m_hits.size() - 1; row >= 0;) {
        if (nextKeys.contains(m_hits.at(row).key)) {
            --row;
            continue;
        }
        qsizetype first = row;
        while (first > 0 && !nextKeys.contains(m_hits.at(first - 1).key)) --first;
        beginRemoveRows({}, static_cast<int>(first), static_cast<int>(row));
        m_hits.erase(m_hits.begin() + first, m_hits.begin() + row + 1);
        endRemoveRows();
        row = first - 1;
    }

    QHash<QString, qsizetype> currentRow;
    currentRow.reserve(m_hits.size());
    for (qsizetype row = 0; row < m_hits.size(); ++row) currentRow.insert(m_hits.at(row).key, row);

    const auto reindexRange = [&](qsizetype firstRow, qsizetype lastRow) {
        for (qsizetype r = firstRow; r <= lastRow; ++r) currentRow.insert(m_hits.at(r).key, r);
    };

    for (qsizetype i = 0; i < hits.size();) {
        if (i < m_hits.size() && m_hits.at(i).key == hits.at(i).key) {
            QList<int> changedRoles;
            if (m_hits.at(i).fuzzy != hits.at(i).fuzzy)
                changedRoles.append(FuzzyRole);
            if (m_hits.at(i).layoutCorrected != hits.at(i).layoutCorrected)
                changedRoles.append(LayoutCorrectedRole);
            m_hits[i] = hits.at(i);
            if (!changedRoles.isEmpty())
                emit dataChanged(index(static_cast<int>(i), 0), index(static_cast<int>(i), 0), changedRoles);
            ++i;
            continue;
        }

        const qsizetype from = currentRow.value(hits.at(i).key, -1);
        if (from < i) {
            qsizetype end = i;
            while (end + 1 < hits.size() && currentRow.value(hits.at(end + 1).key, -1) < i) ++end;
            beginInsertRows({}, static_cast<int>(i), static_cast<int>(end));
            if (i == m_hits.size()) {
                m_hits.reserve(m_hits.size() + (end - i + 1));
                for (qsizetype k = i; k <= end; ++k) m_hits.append(hits.at(k));
            } else if (end == i) {
                m_hits.insert(i, hits.at(i));
            } else {
                QList<SettingsSearchHit> updated;
                updated.reserve(m_hits.size() + (end - i + 1));
                for (qsizetype k = 0; k < i; ++k) updated.append(std::move(m_hits[k]));
                for (qsizetype k = i; k <= end; ++k) updated.append(hits.at(k));
                for (qsizetype k = i; k < m_hits.size(); ++k) updated.append(std::move(m_hits[k]));
                m_hits = std::move(updated);
            }
            endInsertRows();
            reindexRange(i, m_hits.size() - 1);
            i = end + 1;
            continue;
        }

        beginMoveRows({}, static_cast<int>(from), static_cast<int>(from), {}, static_cast<int>(i));
        m_hits.move(from, i);
        endMoveRows();
        reindexRange(i, from);

        QList<int> changedRoles;
        if (m_hits.at(i).fuzzy != hits.at(i).fuzzy)
            changedRoles.append(FuzzyRole);
        if (m_hits.at(i).layoutCorrected != hits.at(i).layoutCorrected)
            changedRoles.append(LayoutCorrectedRole);
        m_hits[i] = hits.at(i);
        if (!changedRoles.isEmpty())
            emit dataChanged(index(static_cast<int>(i), 0), index(static_cast<int>(i), 0), changedRoles);
        ++i;
    }
}

void SettingsSearchModel::updateResults() {
    if (!m_complete)
        return;

    auto hits = matchSettings(
        m_query,
        std::span<const SettingsSearchDocument>(m_documents.constData(), static_cast<std::size_t>(m_documents.size())));
    applyHits(std::move(hits));
}
