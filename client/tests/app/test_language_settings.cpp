#include "app/LanguageSettings.h"

#include <QFile>
#include <QLocale>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QRegularExpression>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTranslator>
#include <QXmlStreamReader>

class TestLanguageSettings : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QVERIFY(m_settingsDirectory.isValid());
        QCoreApplication::setOrganizationName("driscord-test");
        QCoreApplication::setApplicationName("language-test");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDirectory.path());
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, m_settingsDirectory.path());
    }

    void init() { QSettings().clear(); }

    void russianIsTheDefaultAndInvalidPreferencesFallBack() {
        {
            LanguageSettings settings;
            QCOMPARE(settings.language(), QStringLiteral("ru"));
            QCOMPARE(QLocale().language(), QLocale::Russian);
            QCOMPARE(QCoreApplication::translate("GeneralSettingsPage", "General"), QStringLiteral("Общие"));
            QVERIFY(!QSettings().contains("interface/language"));
        }
        QSettings().setValue("interface/language", "unknown");
        LanguageSettings settings;
        QCOMPARE(settings.language(), QStringLiteral("ru"));
    }

    void switchingRetranslatesExistingQmlAndPersists() {
        {
            LanguageSettings settings;
            QQmlEngine engine;
            connect(&settings, &LanguageSettings::languageChanged, &engine, &QQmlEngine::retranslate);
            QQmlComponent component(&engine);
            component.setData("import QtQml\nQtObject { property string caption: "
                              "qsTranslate(\"GeneralSettingsPage\", \"General\") }",
                              QUrl());
            QScopedPointer<QObject> object(component.create());
            QVERIFY2(object, qPrintable(component.errorString()));
            QCOMPARE(object->property("caption").toString(), QStringLiteral("Общие"));
            QSignalSpy changed(&settings, &LanguageSettings::languageChanged);
            settings.setLanguage("en");
            QCOMPARE(object->property("caption").toString(), QStringLiteral("General"));
            QCOMPARE(QLocale().language(), QLocale::English);
            QCOMPARE(QSettings().value("interface/language").toString(), QStringLiteral("en"));
            settings.setLanguage("en");
            settings.setLanguage("../invalid");
            QCOMPARE(changed.count(), 1);
            settings.setLanguage("ru");
            QCOMPARE(object->property("caption").toString(), QStringLiteral("Общие"));
            settings.setLanguage("en");
        }
        LanguageSettings restored;
        QCOMPARE(restored.language(), QStringLiteral("en"));
    }

    void bundledCatalogIsCompleteAndMatchesItsSource() {
        QFile file(QStringLiteral(DRISCORD_RUSSIAN_CATALOG));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QTranslator translator;
        QVERIFY(translator.load(QStringLiteral(":/translations/driscord_ru.qm")));
        QXmlStreamReader xml(&file);
        QString context;
        int messages = 0;
        const auto placeholders = [](const QString& text) {
            QStringList tokens;
            const QRegularExpression pattern(QStringLiteral("%(?:L?[1-9][0-9]?|L?n)"));
            auto matches = pattern.globalMatch(text);
            while (matches.hasNext()) tokens.append(matches.next().captured());
            tokens.sort();
            return tokens;
        };
        while (!xml.atEnd()) {
            xml.readNext();
            if (!xml.isStartElement())
                continue;
            if (xml.name() == QLatin1StringView("name"))
                context = xml.readElementText();
            if (xml.name() != QLatin1StringView("message"))
                continue;
            const bool plural = xml.attributes().value("numerus") == QLatin1StringView("yes");
            QString source, comment;
            QStringList translations;
            bool inactive = false;
            while (xml.readNextStartElement()) {
                if (xml.name() == QLatin1StringView("source"))
                    source = xml.readElementText();
                else if (xml.name() == QLatin1StringView("comment"))
                    comment = xml.readElementText();
                else if (xml.name() == QLatin1StringView("translation")) {
                    const auto type = xml.attributes().value("type");
                    if (type == QLatin1StringView("vanished") || type == QLatin1StringView("obsolete")) {
                        inactive = true;
                        xml.skipCurrentElement();
                        continue;
                    }
                    QVERIFY2(xml.attributes().value("type").isEmpty(), qPrintable(source));
                    if (plural) {
                        while (xml.readNextStartElement()) translations.append(xml.readElementText());
                    } else
                        translations.append(xml.readElementText());
                } else
                    xml.skipCurrentElement();
            }
            if (inactive)
                continue;
            QCOMPARE(translations.size(), plural ? 3 : 1);
            constexpr int counts[]{1, 2, 5};
            for (qsizetype i = 0; i < translations.size(); ++i) {
                QVERIFY2(!translations[i].isEmpty(), qPrintable(context + ": " + source));
                QCOMPARE(placeholders(translations[i]), placeholders(source));
                const auto compiled = translator.translate(context.toUtf8().constData(),
                                                           source.toUtf8().constData(),
                                                           comment.isEmpty() ? nullptr : comment.toUtf8().constData(),
                                                           plural ? counts[i] : -1);
                QCOMPARE(compiled, translations[i]);
            }
            ++messages;
        }
        QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
        QVERIFY(messages > 1000);
    }

private:
    QTemporaryDir m_settingsDirectory;
};

QTEST_GUILESS_MAIN(TestLanguageSettings)
#include "test_language_settings.moc"
