#include "app/LanguageSettings.h"
#include "settings/SettingsSearchEntry.h"
#include "settings/SettingsSearchModel.h"
#include "support/test_suites.h"

#include <QAbstractItemModelTester>
#include <QCoreApplication>
#include <QItemSelectionModel>
#include <QLocale>
#include <QPixmap>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

namespace {
    void appendSection(SettingsSearchModel& model, SettingsSearchSection& section) {
        auto sections = model.sections();
        sections.append(&sections, &section);
    }

    void
    configure(SettingsSearchEntry& entry, const QString& key, const QString& title = QStringLiteral("Microphone")) {
        entry.setKey(key);
        entry.setTranslationContext(QStringLiteral("AudioSettingsPage"));
        entry.setTitleSource(title);
    }

    QVariant role(const SettingsSearchModel& model, int row, const QByteArray& name) {
        const auto roles = model.roleNames();
        return model.data(model.index(row, 0), roles.key(name, -1));
    }

    QStringList keys(const SettingsSearchModel& model) {
        QStringList result;
        for (int row = 0; row < model.rowCount(); ++row) result.append(role(model, row, "key").toString());
        return result;
    }
} // namespace

class TestSettingsSearchModel : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QVERIFY(m_settingsDirectory.isValid());
        QCoreApplication::setOrganizationName("driscord-test");
        QCoreApplication::setApplicationName("settings-search-model-test");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDirectory.path());
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, m_settingsDirectory.path());
        // Qt's model tester probes decoration conversions even for a nonvisual model.
        qRegisterMetaType<QPixmap>();
        qmlRegisterType<SettingsSearchEntry>("SearchModelTest", 1, 0, "SettingsSearchEntry");
        qmlRegisterType<SettingsSearchSection>("SearchModelTest", 1, 0, "SettingsSearchSection");
        qmlRegisterType<SettingsSearchModel>("SearchModelTest", 1, 0, "SettingsSearchModel");
        qmlRegisterUncreatableType<LanguageSettings>("SearchModelTest",
                                                     1,
                                                     0,
                                                     "LanguageSettings",
                                                     "Provided explicitly");
    }

    void init() {
        QTest::failOnWarning();
        QSettings().clear();
        QSettings().setValue("interface/language", "en");
    }

    void realBundledAliasesWorkInBothInterfaceLanguages() {
        LanguageSettings language;
        SettingsSearchModel model;
        model.setLanguageSettings(&language);
        SettingsSearchSection section;
        section.setSectionId("audio");
        SettingsSearchEntry entry;
        configure(entry, "user.audio.input-device", "Input device");
        entry.setAliasesSource("microphone mic input device");
        section.addEntry(&entry);
        appendSection(model, section);
        for (const auto& locale : {QStringLiteral("en"), QStringLiteral("ru")}) {
            language.setLanguage(locale);
            for (const auto& query : {QStringLiteral("microphone"),
                                      QStringLiteral("микрофон"),
                                      QStringLiteral("микор"),
                                      QStringLiteral("vbrjh")}) {
                model.setQuery(query);
                QCOMPARE(keys(model), QStringList{"user.audio.input-device"});
            }
        }
    }

    void hintArgumentFormatsDisplayWithoutIndexingTheValue() {
        LanguageSettings language;
        SettingsSearchModel model;
        model.setLanguageSettings(&language);
        model.setContextKey("user");
        SettingsSearchSection section;
        section.setSectionId("general");
        SettingsSearchEntry entry;
        entry.setKey("user.general.autoplay");
        entry.setTranslationContext("GeneralSettingsPage");
        entry.setTitleSource("Automatically play GIFs and videos");
        const QString source = QStringLiteral("Load GIFs up to %1 MB and play one video at a time without sound while "
                                              "they are visible in the active window.");
        entry.setHintArgument("8");
        entry.setHintSource(source);
        section.addEntry(&entry);
        appendSection(model, section);
        model.setQuery("Load GIFs");
        QCOMPARE(model.rowCount(), 1);
        const QString englishEight = QStringLiteral("Load GIFs up to 8 MB and play one video at a time without sound "
                                                    "while they are visible in the active window.");
        QCOMPARE(entry.hint(), englishEight);
        QCOMPARE(role(model, 0, "hint").toString(), englishEight);
        QCOMPARE(entry.hintSource(), source);

        entry.setHintArgument("16");
        QCoreApplication::processEvents();
        const QString englishSixteen = QStringLiteral("Load GIFs up to 16 MB and play one video at a time without "
                                                      "sound while they are visible in the active window.");
        QCOMPARE(entry.hint(), englishSixteen);
        QCOMPARE(role(model, 0, "hint").toString(), englishSixteen);
        model.setQuery("16");
        QCOMPARE(model.rowCount(), 0);
        model.setQuery(QStringLiteral("Загружать GIF"));
        QCOMPARE(model.rowCount(), 1);
        language.setLanguage("ru");
        const QString russianSixteen = QStringLiteral("Загружать GIF размером до 16 МБ и воспроизводить одно видео за "
                                                      "раз без звука, пока они видны в активном окне.");
        QCOMPARE(entry.hint(), russianSixteen);
        QCOMPARE(role(model, 0, "hint").toString(), russianSixteen);
        entry.setHintArgument("8");
        QCOMPARE(entry.hint(),
                 QStringLiteral("Загружать GIF размером до 8 МБ и воспроизводить одно видео за раз без звука, пока они "
                                "видны в активном окне."));
        QCOMPARE(entry.hintSource(), source);
        model.setQuery("Load GIFs");
        QCOMPARE(model.rowCount(), 1);

        SettingsSearchEntry ordinary;
        ordinary.setHintSource("Ordinary hint");
        QCOMPARE(ordinary.hint(), QStringLiteral("Ordinary hint"));
        ordinary.setHintArgument("8");
        QCOMPARE(ordinary.hint(), QStringLiteral("Ordinary hint"));
        ordinary.setHintArgument({});
        QCOMPARE(ordinary.hint(), QStringLiteral("Ordinary hint"));
    }

    void registrationWithoutVisualItems() {
        LanguageSettings language;
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQml
            import SearchModelTest
            SettingsSearchModel {
                contextKey: "user"
                query: "microphone"
                sections: [
                    SettingsSearchSection {
                        sectionId: "audio"
                        translationContext: "SettingsDialog"
                        titleSource: QT_TRANSLATE_NOOP("SettingsDialog", "Audio")
                        SettingsSearchEntry {
                            key: "user.audio.input-device"
                            translationContext: "AudioSettingsPage"
                            titleSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "Microphone")
                        }
                    },
                    SettingsSearchSection {
                        sectionId: "audio"
                        SettingsSearchEntry { key: "user.audio.level"; titleSource: "Microphone level" }
                    }
                ]
            }
        )",
                          QUrl());
        QScopedPointer<QObject> object(
            component.createWithInitialProperties({{"languageSettings", QVariant::fromValue(&language)}}));
        QVERIFY2(object, qPrintable(component.errorString()));
        auto* model = qobject_cast<SettingsSearchModel*>(object.data());
        QVERIFY(model);
        QAbstractItemModelTester tester(model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QCOMPARE(model->query(), QStringLiteral("microphone"));
        QCOMPARE(keys(*model), (QStringList{"user.audio.input-device", "user.audio.level"}));
        QCOMPARE(model->includedKeys(), (QStringList{"user.audio.input-device", "user.audio.level"}));
        QCOMPARE(role(*model, 0, "sectionId").toString(), QStringLiteral("audio"));
        QCOMPARE(role(*model, 0, "path").toString(), QStringLiteral("Audio"));
        QCOMPARE(model->entry("user.audio.input-device")->title(), QStringLiteral("Microphone"));
        QVERIFY(!model->data(model->index(0, 0), -1).isValid());
        QCOMPARE(model->rowCount(model->index(0, 0)), 0);
    }

    void hiddenVersusDisabled() {
        LanguageSettings language;
        SettingsSearchModel model;
        model.setLanguageSettings(&language);
        model.setContextKey("server/a");
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        SettingsSearchSection section;
        section.setSectionId("roles");
        SettingsSearchEntry hidden, disabled, needsTarget;
        configure(hidden, "hidden");
        hidden.setIncluded(false);
        configure(disabled, "disabled");
        disabled.setAvailability(SettingsSearchEntry::Disabled);
        disabled.setDisabledReason("Requires administrator permission");
        configure(needsTarget, "needs-target");
        needsTarget.setAvailability(SettingsSearchEntry::NeedsTarget);
        needsTarget.setTargetKind(SettingsSearchEntry::ServerRole);
        needsTarget.setDisabledReason("Reason from an unrelated role");
        section.addEntry(&hidden);
        section.addEntry(&disabled);
        section.addEntry(&needsTarget);
        appendSection(model, section);
        model.setQuery("microphone");
        QCOMPARE(keys(model), (QStringList{"disabled", "needs-target"}));
        QCOMPARE(model.includedKeys(), (QStringList{"disabled", "needs-target"}));
        QVERIFY(!model.entry("hidden"));
        QCOMPARE(role(model, 0, "availability").toInt(), int(SettingsSearchEntry::Disabled));
        QCOMPARE(role(model, 0, "disabledReason").toString(), QStringLiteral("Requires administrator permission"));
        QCOMPARE(role(model, 1, "availability").toInt(), int(SettingsSearchEntry::NeedsTarget));
        QVERIFY(role(model, 1, "disabledReason").toString().isEmpty());
        disabled.setDisabledReason("Device is unavailable");
        disabled.setTargetLabel("Moderators");
        QCoreApplication::processEvents();
        QCOMPARE(role(model, 0, "disabledReason").toString(), QStringLiteral("Device is unavailable"));
        QCOMPARE(role(model, 0, "targetLabel").toString(), QStringLiteral("Moderators"));
        QCOMPARE(model.query(), QStringLiteral("microphone"));
        hidden.setIncluded(true);
        QCoreApplication::processEvents();
        QCOMPARE(keys(model), (QStringList{"hidden", "disabled", "needs-target"}));
        disabled.setIncluded(false);
        QCoreApplication::processEvents();
        QCOMPARE(keys(model), (QStringList{"hidden", "needs-target"}));
    }

    void snapshotRemainsReadableUntilReset_data() {
        QTest::addColumn<bool>("destroyEntry");
        QTest::newRow("hidden") << false;
        QTest::newRow("destroyed") << true;
    }

    void snapshotRemainsReadableUntilReset() {
        QFETCH(bool, destroyEntry);
        LanguageSettings language;
        SettingsSearchModel model;
        model.setLanguageSettings(&language);
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        SettingsSearchSection section;
        section.setSectionId("audio");
        section.setTitleSource("Audio");
        auto entry = std::make_unique<SettingsSearchEntry>();
        configure(*entry, "input");
        entry->setHintSource("Noise suppression");
        entry->setAvailability(SettingsSearchEntry::Disabled);
        entry->setDisabledReason("Device unavailable");
        entry->setTargetLabel("Microphone 1");
        section.addEntry(entry.get());
        appendSection(model, section);
        model.setQuery("microhpone");
        QCOMPARE(keys(model), (QStringList{"input"}));
        QSignalSpy reset(&model, &QAbstractItemModel::modelReset);
        int aboutToResetCount = 0;
        const auto connection = connect(&model, &QAbstractItemModel::modelAboutToBeReset, &model, [&] {
            ++aboutToResetCount;
            QCOMPARE(model.rowCount(), 1);
            QCOMPARE(role(model, 0, "key").toString(), QStringLiteral("input"));
            QCOMPARE(role(model, 0, "sectionId").toString(), QStringLiteral("audio"));
            QCOMPARE(role(model, 0, "title").toString(), QStringLiteral("Microphone"));
            QCOMPARE(role(model, 0, "hint").toString(), QStringLiteral("Noise suppression"));
            QCOMPARE(role(model, 0, "path").toString(), QStringLiteral("Audio"));
            QCOMPARE(role(model, 0, "availability").toInt(), int(SettingsSearchEntry::Disabled));
            QCOMPARE(role(model, 0, "disabledReason").toString(), QStringLiteral("Device unavailable"));
            QCOMPARE(role(model, 0, "targetLabel").toString(), QStringLiteral("Microphone 1"));
            QCOMPARE(role(model, 0, "fuzzy").toBool(), true);
            QCOMPARE(role(model, 0, "layoutCorrected").toBool(), false);
            QCOMPARE(model.includedKeys(), (QStringList{"input"}));
        });
        if (destroyEntry)
            entry.reset();
        else
            entry->setIncluded(false);
        QCoreApplication::processEvents();
        disconnect(connection);
        QCOMPARE(aboutToResetCount, 1);
        QCOMPARE(reset.count(), 1);
        QCOMPARE(model.rowCount(), 0);
        QVERIFY(model.includedKeys().isEmpty());
        QVERIFY(!model.entry("input"));
    }

    void duplicateKeyRejected() {
        LanguageSettings language;
        SettingsSearchModel model;
        model.setLanguageSettings(&language);
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        SettingsSearchSection section;
        SettingsSearchEntry first, duplicate;
        configure(first, "duplicate");
        configure(duplicate, "duplicate");
        section.addEntry(&first);
        section.addEntry(&duplicate);
        QTest::ignoreMessage(QtWarningMsg, "SettingsSearchModel: duplicate key 'duplicate'");
        appendSection(model, section);
        model.setQuery("microphone");
        QCOMPARE(keys(model), (QStringList{"duplicate"}));
        QCOMPARE(model.entry("duplicate"), &first);
    }

    void contextReplacement() {
        LanguageSettings language;
        SettingsSearchModel firstModel, otherWindow;
        firstModel.setLanguageSettings(&language);
        otherWindow.setLanguageSettings(&language);
        firstModel.setContextKey("server/a");
        otherWindow.setContextKey("server/b");
        QAbstractItemModelTester tester(&firstModel, QAbstractItemModelTester::FailureReportingMode::QtTest);
        SettingsSearchSection first, replacement;
        SettingsSearchEntry oldEntry, newEntry;
        configure(oldEntry, "server.old");
        configure(newEntry, "server.new");
        first.addEntry(&oldEntry);
        replacement.addEntry(&newEntry);
        appendSection(firstModel, first);
        appendSection(otherWindow, replacement);
        firstModel.setQuery("microphone");
        otherWindow.setQuery("microphone");
        QCOMPARE(keys(firstModel), (QStringList{"server.old"}));
        QCOMPARE(keys(otherWindow), (QStringList{"server.new"}));
        firstModel.setContextKey("server/c");
        QVERIFY(firstModel.query().isEmpty());
        auto sections = firstModel.sections();
        sections.clear(&sections);
        appendSection(firstModel, replacement);
        firstModel.setQuery("microphone");
        QCOMPARE(keys(firstModel), (QStringList{"server.new"}));
        QVERIFY(!firstModel.entry("server.old"));
        QCOMPARE(otherWindow.query(), QStringLiteral("microphone"));
    }

    void bothLanguagesWithoutGlobalTranslator() {
        LanguageSettings language;
        const auto locale = QLocale();
        const auto global = QCoreApplication::translate("AudioSettingsPage", "Input device");
        SettingsSearchModel model;
        model.setLanguageSettings(&language);
        SettingsSearchSection section;
        SettingsSearchEntry entry;
        configure(entry, "input", "Input device");
        entry.setHintSource("Noise suppression");
        entry.setAliasesSource("Input device");
        section.addEntry(&entry);
        appendSection(model, section);
        for (const auto& query :
             {QStringLiteral("input device"), QStringLiteral("устройство ввода"), QStringLiteral("шумоподавление")}) {
            model.setQuery(query);
            QCOMPARE(keys(model), (QStringList{"input"}));
            QCOMPARE(role(model, 0, "title").toString(), QStringLiteral("Input device"));
        }
        entry.setTitleSource("Untranslated parameter");
        entry.setHintSource({});
        model.setQuery("устройство ввода");
        QCOMPARE(keys(model), (QStringList{"input"}));
        entry.setAliasesSource("Fallback alias");
        model.setQuery("fallback");
        QCOMPARE(keys(model), (QStringList{"input"}));
        QCOMPARE(QLocale(), locale);
        QCOMPARE(QCoreApplication::translate("AudioSettingsPage", "Input device"), global);
    }

    void languageChangeKeepsMembership() {
        LanguageSettings language;
        SettingsSearchModel model;
        model.setLanguageSettings(&language);
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        SettingsSearchSection section;
        section.setTranslationContext("SettingsDialog");
        section.setTitleSource("Audio");
        SettingsSearchEntry entry;
        configure(entry, "input", "Input device");
        entry.setHintSource("Noise suppression");
        section.addEntry(&entry);
        appendSection(model, section);
        model.setQuery("устройство ввода");
        QCOMPARE(keys(model), (QStringList{"input"}));
        QPersistentModelIndex persistent(model.index(0, 0));
        QItemSelectionModel selection(&model);
        selection.setCurrentIndex(persistent, QItemSelectionModel::ClearAndSelect);
        QSignalSpy reset(&model, &QAbstractItemModel::modelReset);
        QSignalSpy entryTitle(&entry, &SettingsSearchEntry::titleChanged);
        QSignalSpy entryHint(&entry, &SettingsSearchEntry::hintChanged);
        QSignalSpy sectionTitle(&section, &SettingsSearchSection::titleChanged);
        language.setLanguage("ru");
        QCOMPARE(role(model, 0, "title").toString(), QStringLiteral("Устройство ввода"));
        QCOMPARE(role(model, 0, "hint").toString(), QStringLiteral("Шумоподавление"));
        QCOMPARE(role(model, 0, "path").toString(), QStringLiteral("Аудио"));
        QCOMPARE(entry.title(), QStringLiteral("Устройство ввода"));
        QCOMPARE(section.title(), QStringLiteral("Аудио"));
        QCOMPARE(model.query(), QStringLiteral("устройство ввода"));
        QCOMPARE(model.includedKeys(), (QStringList{"input"}));
        QCOMPARE(keys(model), (QStringList{"input"}));
        QCOMPARE(reset.count(), 0);
        QVERIFY(persistent.isValid());
        QCOMPARE(selection.currentIndex(), persistent);
        QCOMPARE(entryTitle.count(), 1);
        QCOMPARE(entryHint.count(), 1);
        QCOMPARE(sectionTitle.count(), 1);
        for (const auto& query : {QStringLiteral("input device"), QStringLiteral("устройство ввода")}) {
            model.setQuery(query);
            QCOMPARE(keys(model), (QStringList{"input"}));
        }
        language.setLanguage("en");
        QCOMPARE(role(model, 0, "title").toString(), QStringLiteral("Input device"));
        for (const auto& query : {QStringLiteral("input device"), QStringLiteral("устройство ввода")}) {
            model.setQuery(query);
            QCOMPARE(keys(model), (QStringList{"input"}));
        }
    }

    void destroyedEntryIsRemoved() {
        LanguageSettings language;
        SettingsSearchModel model;
        model.setLanguageSettings(&language);
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        auto section = std::make_unique<SettingsSearchSection>();
        appendSection(model, *section);
        model.setQuery("microphone");
        auto entry = std::make_unique<SettingsSearchEntry>();
        configure(*entry, "dynamic");
        section->addEntry(entry.get());
        QCoreApplication::processEvents();
        QCOMPARE(keys(model), (QStringList{"dynamic"}));
        section->removeEntry(entry.get());
        QCoreApplication::processEvents();
        QVERIFY(keys(model).isEmpty());
        section->addEntry(entry.get());
        entry.reset();
        QCoreApplication::processEvents();
        QVERIFY(keys(model).isEmpty());
        QVERIFY(model.includedKeys().isEmpty());
        QVERIFY(!model.entry("dynamic"));
        SettingsSearchEntry survivor;
        configure(survivor, "survivor");
        section->addEntry(&survivor);
        QCoreApplication::processEvents();
        QCOMPARE(keys(model), (QStringList{"survivor"}));
        section.reset();
        QCoreApplication::processEvents();
        QVERIFY(keys(model).isEmpty());
        survivor.setTitleSource("Changed after section destruction");
        QCoreApplication::processEvents();
        QVERIFY(model.includedKeys().isEmpty());
    }

    void metadataAndMatchFlagsStayCurrent() {
        LanguageSettings language;
        SettingsSearchModel model;
        model.setLanguageSettings(&language);
        SettingsSearchSection section;
        section.setSectionId("audio");
        section.setTitleSource("Audio");
        SettingsSearchEntry entry;
        configure(entry, "input", "Input device");
        section.addEntry(&entry);
        appendSection(model, section);
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        model.setQuery("inptu");
        QCOMPARE(keys(model), (QStringList{"input"}));
        QCOMPARE(role(model, 0, "fuzzy").toBool(), true);
        QCOMPARE(role(model, 0, "layoutCorrected").toBool(), false);
        model.setQuery("ecnhjqcndj");
        QCOMPARE(keys(model), (QStringList{"input"}));
        QCOMPARE(role(model, 0, "fuzzy").toBool(), false);
        QCOMPARE(role(model, 0, "layoutCorrected").toBool(), true);
        section.setSectionId("devices");
        section.setTitleSource("Devices");
        QCoreApplication::processEvents();
        QCOMPARE(role(model, 0, "sectionId").toString(), QStringLiteral("devices"));
        QCOMPARE(role(model, 0, "path").toString(), QStringLiteral("Devices"));
        entry.setTitleSource("Camera");
        QCoreApplication::processEvents();
        QVERIFY(keys(model).isEmpty());
        model.setQuery("camera");
        QCOMPARE(keys(model), (QStringList{"input"}));
        entry.setKey("camera");
        QCoreApplication::processEvents();
        QCOMPARE(keys(model), (QStringList{"camera"}));
        QVERIFY(!model.entry("input"));
        QCOMPARE(model.entry("camera"), &entry);
        auto entries = section.entries();
        entries.clear(&entries);
        QCoreApplication::processEvents();
        QVERIFY(model.includedKeys().isEmpty());
        QVERIFY(keys(model).isEmpty());
        entry.setTitleSource("Detached metadata");
        QCoreApplication::processEvents();
        QVERIFY(keys(model).isEmpty());
    }

    void queryChangesUpdateIncrementallyWithoutModelReset() {
        LanguageSettings language;
        SettingsSearchModel model;
        model.setLanguageSettings(&language);
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        SettingsSearchSection section;
        section.setSectionId("audio");
        SettingsSearchEntry mic, micLevel, speaker;
        configure(mic, "audio.mic", "Microphone");
        configure(micLevel, "audio.mic-level", "Microphone level");
        configure(speaker, "audio.speaker", "Speaker output");
        section.addEntry(&mic);
        section.addEntry(&micLevel);
        section.addEntry(&speaker);
        appendSection(model, section);

        QSignalSpy resetSpy(&model, &QAbstractItemModel::modelReset);
        QSignalSpy insertSpy(&model, &QAbstractItemModel::rowsInserted);
        QSignalSpy removeSpy(&model, &QAbstractItemModel::rowsRemoved);

        model.setQuery("micro");
        QCOMPARE(keys(model), (QStringList{"audio.mic", "audio.mic-level"}));
        QCOMPARE(resetSpy.count(), 0);
        QCOMPARE(insertSpy.count(), 1);

        const QPersistentModelIndex keptLevel(model.index(1, 0));
        model.setQuery("microphone level");
        QCOMPARE(keys(model), (QStringList{"audio.mic-level"}));
        QCOMPARE(resetSpy.count(), 0);
        QCOMPARE(removeSpy.count(), 1);
        QVERIFY(keptLevel.isValid());
        QCOMPARE(keptLevel.row(), 0);

        model.setQuery("speaker");
        QCOMPARE(keys(model), (QStringList{"audio.speaker"}));
        QCOMPARE(resetSpy.count(), 0);

        model.setQuery("");
        QVERIFY(keys(model).isEmpty());
        QCOMPARE(resetSpy.count(), 0);
    }

    void metadataBurstCoalescesIntoSingleRebuild() {
        LanguageSettings language;
        SettingsSearchModel model;
        model.setLanguageSettings(&language);
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        SettingsSearchSection section;
        section.setSectionId("audio");
        SettingsSearchEntry first, second;
        configure(first, "audio.first", "Microphone");
        configure(second, "audio.second", "Microphone level");
        section.addEntry(&first);
        section.addEntry(&second);
        appendSection(model, section);
        model.setQuery("microphone");
        QCOMPARE(keys(model), (QStringList{"audio.first", "audio.second"}));

        QSignalSpy resetSpy(&model, &QAbstractItemModel::modelReset);
        first.setDisabledReason("Reason 1");
        second.setDisabledReason("Reason 2");
        first.setIncluded(false);
        second.setIncluded(false);
        QCOMPARE(resetSpy.count(), 0);
        QCoreApplication::processEvents();
        QCOMPARE(resetSpy.count(), 1);
        QVERIFY(keys(model).isEmpty());
    }

private:
    QTemporaryDir m_settingsDirectory;
};

int runSettingsSearchMatcherTests(int argc, char** argv);

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    return test_support::runSuites(
        argc,
        argv,
        {{"matcher", runSettingsSearchMatcherTests}, {"model", test_support::runSuite<TestSettingsSearchModel>}});
}

#include "test_settings_search_model.moc"
