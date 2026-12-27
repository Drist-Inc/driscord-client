#include "settings/SettingsSearchMatcher.h"
#include <QElapsedTimer>
#include <QtTest>
#include <algorithm>
#include <array>
namespace {
    const std::array docs{
        SettingsSearchDocument{"input",
                               {"Input device", QString::fromUtf8("Устройство ввода")},
                               {QString::fromUtf8("microphone mic микрофон")},
                               {},
                               0},
        SettingsSearchDocument{"volume",
                               {QString::fromUtf8("Громкость ввода")},
                               {QString::fromUtf8("microphone volume микрофон громкость")},
                               {},
                               1},
    };
    const std::array inputOnly{docs[0]};
    QStringList keys(const QList<SettingsSearchHit>& hits) {
        QStringList result;
        for (const auto& hit : hits) result.append(hit.key);
        return result;
    }
} // namespace
class MatcherTest : public QObject {
    Q_OBJECT
private slots:
    void synonymsInBothLanguages();
    void fuzzyPrefix();
    void wrongLayoutAndTypo();
    void punctuationLayoutAndSeparators();
    void punctuationOnlyLayout();
    void distinctLayoutWordsAndOrder();
    void bestLayoutMatchRanking();
    void layoutDeduplicationIsOrderIndependent();
    void layoutDeduplicationRankingIsOrderIndependent();
    void allWordsAndDeduplication();
    void ranking();
    void negativeQueries();
    void limitsAndLongInput();
    void profileLargeInventory();
    void longTokensPreserveExactPrefixFuzzyAndEveryWord();
};
void MatcherTest::synonymsInBothLanguages() {
    for (const auto query :
         {u"input", u"устройство", u"mic", u"микрофон", u" МИКРОФОН  ", u"MICROPHONE", u"микро", u"micro"})
        QVERIFY2(keys(matchSettings(query, docs)).contains("input"), qPrintable(QString(query)));
    const std::array accent{SettingsSearchDocument{"a", {QString::fromUtf8("Ёлка")}, {}, {}, 0}};
    QCOMPARE(keys(matchSettings(u"елка", accent)), QStringList{"a"});
    QCOMPARE(keys(matchSettings(u"е\u0308лка", accent)), QStringList{"a"});
}
void MatcherTest::fuzzyPrefix() {
    for (const auto query : {u"микор", u"micor", u"microhpone", u"миккро", u"мкро", u"микрофн", u"микрафон"})
        QVERIFY2(keys(matchSettings(query, docs)).contains("input"), qPrintable(QString(query)));
}
void MatcherTest::wrongLayoutAndTypo() {
    for (const auto query : {u"vbrjh", u"vbrhjajy", u"ьшскщзрщту"}) {
        const auto hits = matchSettings(query, inputOnly);
        QCOMPARE(keys(hits), QStringList{"input"});
        QVERIFY(hits[0].layoutCorrected);
    }
    QVERIFY(matchSettings(u"vbrjh", inputOnly)[0].fuzzy);
}
void MatcherTest::punctuationLayoutAndSeparators() {
    const std::array examples{
        SettingsSearchDocument{"echo", {QString::fromUtf8("Эхо microphone")}, {"echo"}, {}, 0},
        SettingsSearchDocument{"ha", {QString::fromUtf8("ха")}, {}, {}, 1},
        SettingsSearchDocument{"hard", {QString::fromUtf8("ъект")}, {}, {}, 2},
        SettingsSearchDocument{"zha", {QString::fromUtf8("жак")}, {}, {}, 3},
        SettingsSearchDocument{"ba", {QString::fromUtf8("бак")}, {}, {}, 4},
        SettingsSearchDocument{"yu", {QString::fromUtf8("юга")}, {}, {}, 5},
    };
    const std::array queries{std::pair{u"'[j", "echo"},
                             std::pair{u"[f", "ha"},
                             std::pair{u"]trn", "hard"},
                             std::pair{u";fr", "zha"},
                             std::pair{u",fr", "ba"},
                             std::pair{u".uf", "yu"}};
    for (const auto& [query, key] : queries) {
        const auto hits = matchSettings(query, examples);
        QVERIFY2(keys(hits).contains(key), qPrintable(QString(query)));
        for (const auto& hit : hits)
            if (hit.key == key)
                QVERIFY(hit.layoutCorrected);
    }
    QCOMPARE(keys(matchSettings(u"microphone '[j", examples)), QStringList{"echo"});
    const std::array twoWords{SettingsSearchDocument{"both", {QString::fromUtf8("эхо блюк")}, {}, {}, 0}};
    QCOMPARE(keys(matchSettings(u"'[j ,k.r", twoWords)), QStringList{"both"});
    QCOMPARE(keys(matchSettings(u"microphone,volume", docs)), QStringList{"volume"});
    QVERIFY(matchSettings(u"microphone,volume", inputOnly).isEmpty());
}
void MatcherTest::punctuationOnlyLayout() {
    const std::array examples{
        SettingsSearchDocument{"ha", {QString::fromUtf8("ха")}, {}, {}, 0},
        SettingsSearchDocument{"echo", {QString::fromUtf8("Эхо")}, {}, {}, 1},
    };
    QCOMPARE(keys(matchSettings(u"[", examples)), QStringList{"ha"});
    QCOMPARE(keys(matchSettings(u"'[", examples)), QStringList{"echo"});
}
void MatcherTest::distinctLayoutWordsAndOrder() {
    const std::array examples{SettingsSearchDocument{"echo", {QString::fromUtf8("Эхо")}, {}, {}, 0}};
    QVERIFY(matchSettings(u"'[j [j", examples).isEmpty());
    QVERIFY(matchSettings(u"[j '[j", examples).isEmpty());
}
void MatcherTest::bestLayoutMatchRanking() {
    const std::array examples{
        SettingsSearchDocument{"a", {"jargon", QString::fromUtf8("Эхо")}, {}, {}, 0},
        SettingsSearchDocument{"b", {QString::fromUtf8("Эхо")}, {}, {}, 1},
    };
    QCOMPARE(keys(matchSettings(u"'[j", examples)), (QStringList{"a", "b"}));
}
void MatcherTest::layoutDeduplicationIsOrderIndependent() {
    const std::array one{SettingsSearchDocument{"a", {QString::fromUtf8("Эхо")}, {}, {}, 0}};
    const auto first = matchSettings(u"эхо '[j", one);
    const auto reversed = matchSettings(u"'[j эхо", one);
    QCOMPARE(keys(first), QStringList{"a"});
    QCOMPARE(keys(reversed), QStringList{"a"});
    QCOMPARE(first[0].layoutCorrected, reversed[0].layoutCorrected);
    QVERIFY(!first[0].layoutCorrected);
}
void MatcherTest::layoutDeduplicationRankingIsOrderIndependent() {
    const std::array two{
        SettingsSearchDocument{"a", {QString::fromUtf8("Эхо")}, {}, {}, 0},
        SettingsSearchDocument{"b", {"j", QString::fromUtf8("Эхо")}, {}, {}, 1},
    };
    QCOMPARE(keys(matchSettings(u"эхо '[j", two)), (QStringList{"a", "b"}));
    QCOMPARE(keys(matchSettings(u"'[j эхо", two)), (QStringList{"a", "b"}));
}
void MatcherTest::allWordsAndDeduplication() {
    QCOMPARE(keys(matchSettings(u"микрофон громкость", docs)), QStringList{"volume"});
    QCOMPARE(keys(matchSettings(u"громкость микрофон", docs)), QStringList{"volume"});
    QCOMPARE(keys(matchSettings(u"громкость microphone", docs)), QStringList{"volume"});
    QCOMPARE(keys(matchSettings(u"microphone громкость microphone", docs)), QStringList{"volume"});
    const std::array duplicate{docs[0], docs[0]};
    QCOMPARE(keys(matchSettings(u"input", duplicate)), QStringList{"input"});
    const auto hits = matchSettings(u"microphone", inputOnly);
    QVERIFY(!hits[0].fuzzy);
    QVERIFY(!hits[0].layoutCorrected);
}
void MatcherTest::ranking() {
    const std::array ranked{
        SettingsSearchDocument{"fuzzyTitle", {"microhpone"}, {}, {}, 0},
        SettingsSearchDocument{"exactAlias", {}, {"microphone"}, {}, 4},
        SettingsSearchDocument{"later", {"microphone"}, {}, {}, 8},
        SettingsSearchDocument{"earlier", {"microphone"}, {}, {}, 2},
    };
    QCOMPARE(keys(matchSettings(u"microphone", ranked)), (QStringList{"earlier", "later", "exactAlias", "fuzzyTitle"}));
    const std::array fields{
        SettingsSearchDocument{"hint", {}, {}, {"voice"}, 0},
        SettingsSearchDocument{"alias", {}, {"voice"}, {}, 1},
        SettingsSearchDocument{"title", {"voice"}, {}, {}, 2},
    };
    QCOMPARE(keys(matchSettings(u"voice", fields)), (QStringList{"title", "alias", "hint"}));
}
void MatcherTest::negativeQueries() {
    for (const auto query : {u"", u"   ", u"мк", u"zzz", u"microphone unknown"})
        QVERIFY2(matchSettings(query, inputOnly).isEmpty(), qPrintable(QString(query)));
}
void MatcherTest::limitsAndLongInput() {
    const std::array words{SettingsSearchDocument{"x", {"abcdefgh"}, {}, {}, 0}};
    QVERIFY(matchSettings(u"abx", words).isEmpty());
    QVERIFY(!matchSettings(u"abxd", words).isEmpty());
    QVERIFY(!matchSettings(u"abcxefg", words).isEmpty());
    QVERIFY(matchSettings(u"abxxefg", words).isEmpty());
    QVERIFY(!matchSettings(u"abxxefgh", words).isEmpty());
    const QString longWord(32768, u'a');
    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < 2; ++i) QVERIFY(matchSettings(longWord, docs).isEmpty());
    const QString repeated = longWord + u' ' + longWord;
    QVERIFY(matchSettings(repeated, docs).isEmpty());
    QVERIFY(timer.elapsed() < 5000);
}
void MatcherTest::longTokensPreserveExactPrefixFuzzyAndEveryWord() {
    const QString stem(32768, u'a');
    const std::array inventory{SettingsSearchDocument{"long", {stem + "xyz", "microphone"}, {}, {}, 0}};
    QCOMPARE(keys(matchSettings(stem + "xyz", inventory)), QStringList{"long"});
    QCOMPARE(keys(matchSettings(stem, inventory)), QStringList{"long"});
    QCOMPARE(keys(matchSettings(stem + "xyq", inventory)), QStringList{"long"});
    QVERIFY(matchSettings(stem + "uvw", inventory).isEmpty());
    QVERIFY(matchSettings(QStringLiteral("microphone ") + stem + "uvw", inventory).isEmpty());
    QCOMPARE(keys(matchSettings(stem + "xyz microphone " + stem + "xyz", inventory)), QStringList{"long"});
}
void MatcherTest::profileLargeInventory() {
    // At least twice the independently counted full settings search inventory (all scopes).
    QList<SettingsSearchDocument> inventory;
    for (int index = 0; index < 512; ++index)
        inventory.append(
            {QString::number(index),
             {"Input device microphone settings", QString::fromUtf8("Устройство ввода микрофон")},
             {"microphone mic input device sound volume noise", QString::fromUtf8("микрофон микро мик звук")},
             {"Choose an input device for voice and audio settings"},
             index});
    const QString longWord(32768, u'a');
    const std::array queries{QStringLiteral("microphone"),
                             QStringLiteral("vbrjh"),
                             longWord,
                             longWord + u' ' + longWord};
    for (const auto& query : queries) {
        const auto expected = query.size() < 20 ? 512 : 0;
        QCOMPARE(matchSettings(query, inventory).size(), expected); // warm-up, excluded
        QList<double> samples;
        for (int repeat = 0; repeat < 7; ++repeat) {
            QElapsedTimer timer;
            timer.start();
            const auto hits = matchSettings(query, inventory);
            const double milliseconds = static_cast<double>(timer.nsecsElapsed()) / 1000000.0;
            QCOMPARE(hits.size(), expected);
            samples.append(milliseconds);
        }
        std::sort(samples.begin(), samples.end());
        qInfo() << "SETTINGS_SEARCH_MATCHER_MS documents=512 query_utf16_units=" << query.size()
                << "warmups=1 repeats=7 min/median/max=" << samples.first() << samples[3] << samples.last();
    }
}
int runSettingsSearchMatcherTests(int argc, char** argv) {
    MatcherTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_settings_search_matcher.moc"
