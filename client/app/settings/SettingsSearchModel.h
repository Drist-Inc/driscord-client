#pragma once

#include "app/LanguageSettings.h"
#include "settings/SettingsSearchEntry.h"
#include "settings/SettingsSearchMatcher.h"

#include <QAbstractListModel>
#include <QHash>
#include <QPointer>
#include <QQmlListProperty>
#include <QQmlParserStatus>
#include <QTimer>
#include <QTranslator>
#include <QtQml/qqmlregistration.h>

class SettingsSearchModel
    : public QAbstractListModel
    , public QQmlParserStatus {
    Q_OBJECT
    QML_ELEMENT
    Q_INTERFACES(QQmlParserStatus)
    Q_PROPERTY(LanguageSettings* languageSettings READ languageSettings WRITE setLanguageSettings NOTIFY
                   languageSettingsChanged REQUIRED)
    Q_PROPERTY(QString contextKey READ contextKey WRITE setContextKey NOTIFY contextKeyChanged REQUIRED)
    Q_PROPERTY(QQmlListProperty<SettingsSearchSection> sections READ sections NOTIFY sectionsChanged REQUIRED)
    Q_PROPERTY(QString query READ query WRITE setQuery NOTIFY queryChanged)

public:
    enum Role
    {
        KeyRole = Qt::UserRole + 1,
        SectionIdRole,
        TitleRole,
        HintRole,
        PathRole,
        AvailabilityRole,
        DisabledReasonRole,
        TargetLabelRole,
        FuzzyRole,
        LayoutCorrectedRole,
    };

    explicit SettingsSearchModel(QObject* parent = nullptr);
    ~SettingsSearchModel() override;
    void classBegin() override;
    void componentComplete() override;
    LanguageSettings* languageSettings() const;
    void setLanguageSettings(LanguageSettings* settings);
    QString contextKey() const;
    void setContextKey(const QString& key);
    QQmlListProperty<SettingsSearchSection> sections();
    QString query() const;
    void setQuery(const QString& query);
    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    Q_INVOKABLE SettingsSearchEntry* entry(const QString& key) const;
    Q_INVOKABLE QStringList includedKeys() const;

signals:
    void languageSettingsChanged();
    void contextKeyChanged();
    void sectionsChanged();
    void queryChanged();

private:
    struct Record {
        QPointer<SettingsSearchEntry> entry;
        QPointer<SettingsSearchSection> section;
        QString sectionId;
        QString title;
        QString hint;
        QString path;
        SettingsSearchEntry::Availability availability = SettingsSearchEntry::Available;
        QString disabledReason;
        QString targetLabel;
    };
    static void append(QQmlListProperty<SettingsSearchSection>* list, SettingsSearchSection* section);
    static qsizetype count(QQmlListProperty<SettingsSearchSection>* list);
    static SettingsSearchSection* at(QQmlListProperty<SettingsSearchSection>* list, qsizetype index);
    static void clear(QQmlListProperty<SettingsSearchSection>* list);
    void scheduleRebuild();
    void ensureSnapshot() const;
    void rebuildSnapshot();
    void applyHits(QList<SettingsSearchHit> hits);
    void updateResults();
    void updateDisplayText();
    void retranslate();
    QString russian(const QString& context, const QString& source) const;
    QString display(const QString& context, const QString& source) const;

    QPointer<LanguageSettings> m_languageSettings;
    QList<QMetaObject::Connection> m_languageConnections;
    QString m_contextKey;
    QString m_query;
    QList<QPointer<SettingsSearchSection>> m_sections;
    QList<QMetaObject::Connection> m_connections;
    QTimer m_rebuildTimer{this};
    QTranslator m_russian;
    QList<SettingsSearchDocument> m_documents;
    QHash<QString, Record> m_records;
    QStringList m_includedKeys;
    QList<SettingsSearchHit> m_hits;
    bool m_complete = true;
    bool m_snapshotDirty = false;
    bool m_rebuilding = false;
};
