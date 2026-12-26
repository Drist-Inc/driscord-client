#include "activities/runtime/ActivityRuntimeBroker.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

namespace {
    bool bundle(const QString& root, bool wrongHash = false, bool extraFile = false) {
        const auto directory = root + QStringLiteral("/board");
        if (!QDir().mkpath(directory))
            return false;
        const auto entry = QFileInfo(QStringLiteral(DRISCORD_ACTIVITY_RUNTIME_FIXTURE)).fileName();
        const auto fixturePath = QDir(QCoreApplication::applicationDirPath()).filePath(entry);
        const auto path = directory + QLatin1Char('/') + entry;
        if (!QFile::copy(fixturePath, path))
            return false;
        QFile executable(path);
        if (!executable.open(QIODevice::ReadOnly))
            return false;
        auto hash =
            QString::fromLatin1(QCryptographicHash::hash(executable.readAll(), QCryptographicHash::Sha256).toHex());
        if (wrongHash)
            hash = QString(64, QLatin1Char('0'));
        const QJsonObject manifest{{QStringLiteral("version"), 1},
                                   {QStringLiteral("appId"), QStringLiteral("board")},
                                   {QStringLiteral("entry"), entry},
                                   {QStringLiteral("files"), QJsonObject{{entry, hash}}}};
        QFile output(directory + QStringLiteral("/manifest.json"));
        if (!output.open(QIODevice::WriteOnly) ||
            output.write(QJsonDocument(manifest).toJson(QJsonDocument::Compact)) <= 0)
            return false;
        output.close();
        if (extraFile) {
            QFile extra(directory + QStringLiteral("/unlisted.bin"));
            if (!extra.open(QIODevice::WriteOnly) || extra.write("unlisted") <= 0)
                return false;
        }
        return true;
    }

    QJsonObject context(const QString& root) {
        return {{QStringLiteral("contextId"), QStringLiteral("context-one")},
                {QStringLiteral("userId"), 7},
                {QStringLiteral("apiOrigin"), QStringLiteral("https://api.example.test")},
                {QStringLiteral("appId"), QStringLiteral("board")},
                {QStringLiteral("activityId"), QStringLiteral("activity-one")},
                {QStringLiteral("stateDirectory"), root + QStringLiteral("/state")}};
    }

    QJsonObject call(const QString& method, const QJsonObject& params = {}) {
        return {{QStringLiteral("method"), method}, {QStringLiteral("params"), params}};
    }
} // namespace

class ActivityRuntimeBrokerTest final : public QObject {
    Q_OBJECT
private slots:
    void preservesStandardUserDirectoriesWithoutForwardingPrivateEnvironment() {
        const auto previousAppData = qgetenv("APPDATA");
        const auto previousLocalAppData = qgetenv("LOCALAPPDATA");
        const auto previousUserProfile = qgetenv("USERPROFILE");
        const auto previousSecret = qgetenv("DRISCORD_RUNTIME_TEST_SECRET");
        const auto restore = qScopeGuard([&] {
            const auto restoreVariable = [](const char* name, const QByteArray& value) {
                if (value.isNull())
                    qunsetenv(name);
                else
                    qputenv(name, value);
            };
            restoreVariable("APPDATA", previousAppData);
            restoreVariable("LOCALAPPDATA", previousLocalAppData);
            restoreVariable("USERPROFILE", previousUserProfile);
            restoreVariable("DRISCORD_RUNTIME_TEST_SECRET", previousSecret);
        });
        qputenv("APPDATA", "fixture-roaming");
        qputenv("LOCALAPPDATA", "fixture-local");
        qputenv("USERPROFILE", "fixture-profile");
        qputenv("DRISCORD_RUNTIME_TEST_SECRET", "must-not-be-forwarded");
        QTemporaryDir temporary;
        QVERIFY(bundle(temporary.path()));
        ActivityRuntimeBroker broker;
        broker.configure(temporary.path(), true);
        QSignalSpy replies(&broker, &ActivityRuntimeBroker::reply);
        broker.request(QStringLiteral("init"), call(QStringLiteral("initialize")), context(temporary.path()));
        QTRY_COMPARE(replies.size(), 1);
        QVERIFY(replies[0][2].toString().isEmpty());
        broker.request(QStringLiteral("environment"),
                       call(QStringLiteral("test.environment")),
                       context(temporary.path()));
        QTRY_COMPARE(replies.size(), 2);
        const auto result = replies[1][1].toJsonObject();
        QVERIFY(result.value(QStringLiteral("standardDirectories")).toBool());
        QVERIFY(!result.value(QStringLiteral("privateVariable")).toBool());
        broker.stop();
    }

    void signedInstallationIsRequiredAndEveryFileMustMatch() {
        for (int scenario = 0; scenario < 3; ++scenario) {
            QTemporaryDir temporary;
            QVERIFY(temporary.isValid());
            QVERIFY(bundle(temporary.path(), scenario == 1, scenario == 2));
            ActivityRuntimeBroker broker;
            broker.configure(temporary.path(), scenario != 0);
            QSignalSpy replies(&broker, &ActivityRuntimeBroker::reply);
            broker.request(QStringLiteral("initialize"), call(QStringLiteral("initialize")), context(temporary.path()));
            QTRY_COMPARE(replies.size(), 1);
            QCOMPARE(replies[0][2].toString(),
                     scenario == 0   ? QStringLiteral("runtime_signature_required")
                     : scenario == 1 ? QStringLiteral("runtime_hash_mismatch")
                                     : QStringLiteral("runtime_unlisted_file"));
        }
    }

    void initializesOnlyTheInstalledEntryAndOverwritesProtectedContext() {
        QTemporaryDir temporary;
        QVERIFY(bundle(temporary.path()));
        ActivityRuntimeBroker broker;
        broker.configure(temporary.path(), true);
        QSignalSpy replies(&broker, &ActivityRuntimeBroker::reply);
        QSignalSpy events(&broker, &ActivityRuntimeBroker::runtimeEvent);
        QSignalSpy stopped(&broker, &ActivityRuntimeBroker::stopped);
        broker.request(QStringLiteral("init"),
                       call(QStringLiteral("initialize"),
                            {{QStringLiteral("userId"), 999},
                             {QStringLiteral("runtimeDirectory"), QStringLiteral("/untrusted")},
                             {QStringLiteral("ticket"), QStringLiteral("opaque-private-ticket")}}),
                       context(temporary.path()));
        broker.request(QStringLiteral("second"), call(QStringLiteral("test.emit")), context(temporary.path()));
        QTRY_COMPARE(replies.size(), 2);
        QTRY_COMPARE(events.size(), 1);
        const auto native = replies[0][1].toJsonObject().value(QStringLiteral("received")).toObject();
        QCOMPARE(native.value(QStringLiteral("userId")).toInt(), 7);
        QCOMPARE(native.value(QStringLiteral("activityId")).toString(), QStringLiteral("activity-one"));
        QCOMPARE(native.value(QStringLiteral("runtimeDirectory")).toString(),
                 QFileInfo(temporary.path() + QStringLiteral("/board")).canonicalFilePath());
        QCOMPARE(native.value(QStringLiteral("ticket")).toString(), QStringLiteral("opaque-private-ticket"));
        QVERIFY(!native.contains(QStringLiteral("contextId")));
        QCOMPARE(events[0][0].toString(), QStringLiteral("context-one"));
        QCOMPARE(events[0][1].toString(), QStringLiteral("fixture.changed"));
        stopped.clear();
        broker.stop();
        QTRY_VERIFY(!stopped.isEmpty());
    }

    void invalidOrOversizedOutputAndStopFailPendingRequests() {
        for (const auto& method :
             {QStringLiteral("test.invalid"), QStringLiteral("test.large"), QStringLiteral("test.wait")}) {
            QTemporaryDir temporary;
            QVERIFY(bundle(temporary.path()));
            ActivityRuntimeBroker broker;
            broker.configure(temporary.path(), true);
            QSignalSpy replies(&broker, &ActivityRuntimeBroker::reply);
            QSignalSpy stopped(&broker, &ActivityRuntimeBroker::stopped);
            broker.request(QStringLiteral("init"), call(QStringLiteral("initialize")), context(temporary.path()));
            QTRY_COMPARE(replies.size(), 1);
            stopped.clear();
            broker.request(QStringLiteral("operation"), call(method), context(temporary.path()));
            if (method == QLatin1StringView("test.wait"))
                broker.stop();
            QTRY_COMPARE(replies.size(), 2);
            QCOMPARE(replies[1][2].toString(),
                     method == QLatin1StringView("test.invalid") ? QStringLiteral("runtime_invalid_response")
                     : method == QLatin1StringView("test.large") ? QStringLiteral("runtime_output_too_large")
                                                                 : QStringLiteral("runtime_stopped"));
            QTRY_VERIFY(!stopped.isEmpty());
        }
    }
};

QTEST_GUILESS_MAIN(ActivityRuntimeBrokerTest)
#include "test_activity_runtime_broker.moc"
