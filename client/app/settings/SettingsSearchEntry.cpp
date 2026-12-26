#include "settings/SettingsSearchEntry.h"

#include <utility>

SettingsSearchEntry::SettingsSearchEntry(QObject* parent)
    : QObject(parent) {}

QString SettingsSearchEntry::key() const { return m_key; }

void SettingsSearchEntry::setKey(const QString& value) {
    if (m_key == value)
        return;
    m_key = value;
    emit metadataChanged();
}

QString SettingsSearchEntry::translationContext() const { return m_translationContext; }

void SettingsSearchEntry::setTranslationContext(const QString& value) {
    if (m_translationContext == value)
        return;
    m_translationContext = value;
    emit metadataChanged();
}

QString SettingsSearchEntry::titleSource() const { return m_titleSource; }

void SettingsSearchEntry::setTitleSource(const QString& value) {
    if (m_titleSource == value)
        return;
    m_titleSource = value;
    setDisplayText(value, m_unformattedHint);
    emit metadataChanged();
}

QString SettingsSearchEntry::hintSource() const { return m_hintSource; }

void SettingsSearchEntry::setHintSource(const QString& value) {
    if (m_hintSource == value)
        return;
    m_hintSource = value;
    setDisplayText(m_title, value);
    emit metadataChanged();
}

QString SettingsSearchEntry::hintArgument() const { return m_hintArgument; }

void SettingsSearchEntry::setHintArgument(const QString& value) {
    if (m_hintArgument == value)
        return;

    m_hintArgument = value;
    setDisplayText(m_title, m_unformattedHint);
    emit hintArgumentChanged();
    emit metadataChanged();
}

QString SettingsSearchEntry::aliasesSource() const { return m_aliasesSource; }

void SettingsSearchEntry::setAliasesSource(const QString& value) {
    if (m_aliasesSource == value)
        return;
    m_aliasesSource = value;
    emit metadataChanged();
}

bool SettingsSearchEntry::included() const { return m_included; }

void SettingsSearchEntry::setIncluded(bool value) {
    if (m_included == value)
        return;
    m_included = value;
    emit metadataChanged();
}

SettingsSearchEntry::Availability SettingsSearchEntry::availability() const { return m_availability; }

void SettingsSearchEntry::setAvailability(Availability value) {
    if (m_availability == value)
        return;
    m_availability = value;
    emit metadataChanged();
}

QString SettingsSearchEntry::disabledReason() const { return m_disabledReason; }

void SettingsSearchEntry::setDisabledReason(const QString& value) {
    if (m_disabledReason == value)
        return;
    m_disabledReason = value;
    emit metadataChanged();
}

SettingsSearchEntry::TargetKind SettingsSearchEntry::targetKind() const { return m_targetKind; }

void SettingsSearchEntry::setTargetKind(TargetKind value) {
    if (m_targetKind == value)
        return;
    m_targetKind = value;
    emit metadataChanged();
}

QString SettingsSearchEntry::targetLabel() const { return m_targetLabel; }

void SettingsSearchEntry::setTargetLabel(const QString& value) {
    if (m_targetLabel == value)
        return;
    m_targetLabel = value;
    emit metadataChanged();
}

QString SettingsSearchEntry::title() const { return m_title; }
QString SettingsSearchEntry::hint() const { return m_hint; }

void SettingsSearchEntry::setDisplayText(const QString& title, const QString& hint) {
    m_unformattedHint = hint;
    const auto displayHint =
        m_hintArgument.isEmpty() || !hint.contains(QLatin1StringView("%1")) ? hint : hint.arg(m_hintArgument);
    if (m_title != title) {
        m_title = title;
        emit titleChanged();
    }
    if (m_hint != displayHint) {
        m_hint = displayHint;
        emit hintChanged();
    }
}

SettingsSearchSection::SettingsSearchSection(QObject* parent)
    : QObject(parent) {}

QString SettingsSearchSection::sectionId() const { return m_sectionId; }

void SettingsSearchSection::setSectionId(const QString& value) {
    if (m_sectionId == value)
        return;
    m_sectionId = value;
    emit metadataChanged();
}

QString SettingsSearchSection::translationContext() const { return m_translationContext; }

void SettingsSearchSection::setTranslationContext(const QString& value) {
    if (m_translationContext == value)
        return;
    m_translationContext = value;
    emit metadataChanged();
}

QString SettingsSearchSection::titleSource() const { return m_titleSource; }

void SettingsSearchSection::setTitleSource(const QString& value) {
    if (m_titleSource == value)
        return;
    m_titleSource = value;
    setDisplayTitle(value);
    emit metadataChanged();
}

QString SettingsSearchSection::title() const { return m_title; }

void SettingsSearchSection::setDisplayTitle(const QString& title) {
    if (m_title == title)
        return;
    m_title = title;
    emit titleChanged();
}

QQmlListProperty<SettingsSearchEntry> SettingsSearchSection::entries() {
    return {this, this, &append, &count, &at, &clear};
}

void SettingsSearchSection::addEntry(SettingsSearchEntry* entry) {
    if (!entry || m_entries.contains(entry))
        return;

    m_entries.append(entry);
    connect(entry, &QObject::destroyed, this, [this] {
        m_entries.removeIf([](const auto& value) { return value.isNull(); });
        emit entriesChanged();
    });
    emit entriesChanged();
}

void SettingsSearchSection::removeEntry(SettingsSearchEntry* entry) {
    if (!entry || !m_entries.removeOne(entry))
        return;

    disconnect(entry, nullptr, this, nullptr);
    emit entriesChanged();
}

void SettingsSearchSection::append(QQmlListProperty<SettingsSearchEntry>* list, SettingsSearchEntry* entry) {
    static_cast<SettingsSearchSection*>(list->data)->addEntry(entry);
}

qsizetype SettingsSearchSection::count(QQmlListProperty<SettingsSearchEntry>* list) {
    return static_cast<SettingsSearchSection*>(list->data)->m_entries.size();
}

SettingsSearchEntry* SettingsSearchSection::at(QQmlListProperty<SettingsSearchEntry>* list, qsizetype index) {
    return static_cast<SettingsSearchSection*>(list->data)->m_entries.value(index);
}

void SettingsSearchSection::clear(QQmlListProperty<SettingsSearchEntry>* list) {
    auto* section = static_cast<SettingsSearchSection*>(list->data);
    if (section->m_entries.isEmpty())
        return;

    for (const auto& entry : std::as_const(section->m_entries))
        if (entry)
            disconnect(entry, nullptr, section, nullptr);
    section->m_entries.clear();
    emit section->entriesChanged();
}
