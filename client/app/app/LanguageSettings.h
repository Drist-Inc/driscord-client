#pragma once

#include <QObject>
#include <QString>
#include <QTranslator>
#include <QtQml/qqmlregistration.h>

class LanguageSettings : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by Application")
    Q_PROPERTY(QString language READ language WRITE setLanguage NOTIFY languageChanged)

public:
    explicit LanguageSettings(QObject* parent = nullptr);

    QString language() const;
    void setLanguage(const QString& language);

signals:
    void languageChanged();

private:
    void apply();

    QTranslator m_russian;
    QString m_language;
};
