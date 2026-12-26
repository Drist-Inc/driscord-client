#include "app/LanguageSettings.h"

#include <QCoreApplication>
#include <QLocale>
#include <QSettings>

namespace {
    constexpr auto kLanguageKey = "interface/language";
}

LanguageSettings::LanguageSettings(QObject* parent)
    : QObject(parent)
    , m_language(QSettings().value(kLanguageKey, QStringLiteral("ru")).toString()) {
    if (!m_russian.load(QStringLiteral(":/translations/driscord_ru.qm")))
        qFatal("The bundled Russian translation is missing");
    if (m_language != QLatin1StringView("en"))
        m_language = QStringLiteral("ru");
    apply();
}

QString LanguageSettings::language() const { return m_language; }

void LanguageSettings::setLanguage(const QString& language) {
    if ((language != QLatin1StringView("ru") && language != QLatin1StringView("en")) || language == m_language)
        return;
    m_language = language;
    QSettings().setValue(kLanguageKey, language);
    apply();
    emit languageChanged();
}

void LanguageSettings::apply() {
    QCoreApplication::removeTranslator(&m_russian);
    if (m_language == QLatin1StringView("ru"))
        QCoreApplication::installTranslator(&m_russian);
    QLocale::setDefault(QLocale(m_language));
}
