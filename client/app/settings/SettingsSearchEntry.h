#pragma once

#include <QList>
#include <QObject>
#include <QPointer>
#include <QQmlListProperty>
#include <QString>
#include <QtQml/qqmlregistration.h>

class SettingsSearchModel;

class SettingsSearchEntry : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString key READ key WRITE setKey NOTIFY metadataChanged)
    Q_PROPERTY(QString translationContext READ translationContext WRITE setTranslationContext NOTIFY metadataChanged)
    Q_PROPERTY(QString titleSource READ titleSource WRITE setTitleSource NOTIFY metadataChanged)
    Q_PROPERTY(QString hintSource READ hintSource WRITE setHintSource NOTIFY metadataChanged)
    Q_PROPERTY(QString hintArgument READ hintArgument WRITE setHintArgument NOTIFY hintArgumentChanged)
    Q_PROPERTY(QString aliasesSource READ aliasesSource WRITE setAliasesSource NOTIFY metadataChanged)
    Q_PROPERTY(bool included READ included WRITE setIncluded NOTIFY metadataChanged)
    Q_PROPERTY(Availability availability READ availability WRITE setAvailability NOTIFY metadataChanged)
    Q_PROPERTY(QString disabledReason READ disabledReason WRITE setDisabledReason NOTIFY metadataChanged)
    Q_PROPERTY(TargetKind targetKind READ targetKind WRITE setTargetKind NOTIFY metadataChanged)
    Q_PROPERTY(QString targetLabel READ targetLabel WRITE setTargetLabel NOTIFY metadataChanged)
    Q_PROPERTY(QString title READ title NOTIFY titleChanged)
    Q_PROPERTY(QString hint READ hint NOTIFY hintChanged)

public:
    enum Availability
    {
        Available,
        Disabled,
        NeedsTarget
    };
    Q_ENUM(Availability)
    enum TargetKind
    {
        Direct,
        ServerRole,
        ChannelOverwrite
    };
    Q_ENUM(TargetKind)

    explicit SettingsSearchEntry(QObject* parent = nullptr);
    QString key() const;
    void setKey(const QString& value);
    QString translationContext() const;
    void setTranslationContext(const QString& value);
    QString titleSource() const;
    void setTitleSource(const QString& value);
    QString hintSource() const;
    void setHintSource(const QString& value);
    QString hintArgument() const;
    void setHintArgument(const QString& value);
    QString aliasesSource() const;
    void setAliasesSource(const QString& value);
    bool included() const;
    void setIncluded(bool value);
    Availability availability() const;
    void setAvailability(Availability value);
    QString disabledReason() const;
    void setDisabledReason(const QString& value);
    TargetKind targetKind() const;
    void setTargetKind(TargetKind value);
    QString targetLabel() const;
    void setTargetLabel(const QString& value);
    QString title() const;
    QString hint() const;

signals:
    void metadataChanged();
    void hintArgumentChanged();
    void titleChanged();
    void hintChanged();

private:
    friend class SettingsSearchModel;
    void setDisplayText(const QString& title, const QString& hint);

    QString m_key;
    QString m_translationContext;
    QString m_titleSource;
    QString m_hintSource;
    QString m_hintArgument;
    QString m_aliasesSource;
    bool m_included = true;
    Availability m_availability = Available;
    QString m_disabledReason;
    TargetKind m_targetKind = Direct;
    QString m_targetLabel;
    QString m_title;
    QString m_hint;
    QString m_unformattedHint;
};

class SettingsSearchSection : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_CLASSINFO("DefaultProperty", "entries")
    Q_PROPERTY(QString sectionId READ sectionId WRITE setSectionId NOTIFY metadataChanged)
    Q_PROPERTY(QString translationContext READ translationContext WRITE setTranslationContext NOTIFY metadataChanged)
    Q_PROPERTY(QString titleSource READ titleSource WRITE setTitleSource NOTIFY metadataChanged)
    Q_PROPERTY(QString title READ title NOTIFY titleChanged)
    Q_PROPERTY(QQmlListProperty<SettingsSearchEntry> entries READ entries NOTIFY entriesChanged)

public:
    explicit SettingsSearchSection(QObject* parent = nullptr);
    QString sectionId() const;
    void setSectionId(const QString& value);
    QString translationContext() const;
    void setTranslationContext(const QString& value);
    QString titleSource() const;
    void setTitleSource(const QString& value);
    QString title() const;
    QQmlListProperty<SettingsSearchEntry> entries();
    Q_INVOKABLE void addEntry(SettingsSearchEntry* entry);
    Q_INVOKABLE void removeEntry(SettingsSearchEntry* entry);

signals:
    void metadataChanged();
    void titleChanged();
    void entriesChanged();

private:
    friend class SettingsSearchModel;
    void setDisplayTitle(const QString& title);
    static void append(QQmlListProperty<SettingsSearchEntry>* list, SettingsSearchEntry* entry);
    static qsizetype count(QQmlListProperty<SettingsSearchEntry>* list);
    static SettingsSearchEntry* at(QQmlListProperty<SettingsSearchEntry>* list, qsizetype index);
    static void clear(QQmlListProperty<SettingsSearchEntry>* list);

    QString m_sectionId;
    QString m_translationContext;
    QString m_titleSource;
    QString m_title;
    QList<QPointer<SettingsSearchEntry>> m_entries;
};
