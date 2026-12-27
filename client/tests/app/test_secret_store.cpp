#include "storage/SecretStore.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QMutex>
#include <QMutexLocker>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <atomic>
#include <memory>

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
#include <QtDBus>
#include <sys/stat.h>
#endif

namespace {
    using Session = driscord::account::StoredSession;
    const QString origin = QStringLiteral("https://example.test");

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    struct Secret {
        QDBusObjectPath session;
        QByteArray parameters;
        QByteArray password;
        QString contentType;
    };

    QDBusArgument& operator<<(QDBusArgument& arg, const Secret& value) {
        arg.beginStructure();
        arg << value.session << value.parameters << value.password << value.contentType;
        arg.endStructure();
        return arg;
    }

    const QDBusArgument& operator>>(const QDBusArgument& arg, Secret& value) {
        arg.beginStructure();
        arg >> value.session >> value.parameters >> value.password >> value.contentType;
        arg.endStructure();
        return arg;
    }

    // The test owns the service name only on its private, activation-free bus.
    class SecretService final : public QDBusVirtualObject {
    public:
        using Attributes = QMap<QString, QString>;
        struct Item {
            Attributes attributes;
            QByteArray password;
        };
        QMap<QString, Item> items;
        QString walletKey;
        QByteArray walletRecord;

        QString introspect(const QString&) const override { return {}; }

        bool handleMessage(const QDBusMessage& message, const QDBusConnection& bus) override {
            const auto method = message.member();
            const auto args = message.arguments();
            const QDBusObjectPath noPrompt("/");
            const QDBusObjectPath sessionPath("/org/freedesktop/secrets/session/test");
            QVariantList reply;
            if (method == "networkWallet") {
                reply << "default";
            } else if (method == "open") {
                reply << 1;
            } else if (method == "hasEntry") {
                reply << (args == QVariantList{1, "Driscord", walletKey, "Driscord"} && !walletRecord.isEmpty());
            } else if (method == "readEntry") {
                reply << walletRecord;
            } else if (method == "removeEntry") {
                walletRecord.clear();
                reply << 0;
            } else if (method == "close") {
                reply << 0;
            } else if (method == "GetAll") {
                reply << QVariantMap{};
            } else if (method == "OpenSession") {
                if (args.first().toString() != "plain")
                    return bus.send(message.createErrorReply(QDBusError::NotSupported, "Only plain sessions"));
                reply << QVariant::fromValue(QDBusVariant(QString{})) << QVariant::fromValue(sessionPath);
            } else if (method == "SearchItems") {
                const auto query = qdbus_cast<Attributes>(args.first());
                QList<QDBusObjectPath> matches;
                for (const auto& [path, item] : items.asKeyValueRange()) {
                    auto attributes = item.attributes;
                    attributes.insert(query);
                    if (attributes == item.attributes)
                        matches.append(QDBusObjectPath(path));
                }
                reply << QVariant::fromValue(matches) << QVariant::fromValue(QList<QDBusObjectPath>{});
            } else if (method == "GetSecrets") {
                QMap<QDBusObjectPath, Secret> values;
                for (const auto& path : qdbus_cast<QList<QDBusObjectPath>>(args.first()))
                    values.insert(path, Secret{sessionPath, {}, items.value(path.path()).password, "text/plain"});
                QDBusArgument result;
                result << values;
                reply << QVariant::fromValue(result);
            } else if (method == "CreateItem") {
                const auto properties = qdbus_cast<QVariantMap>(args.first());
                const auto attributes =
                    qdbus_cast<Attributes>(properties.value("org.freedesktop.Secret.Item.Attributes"));
                const auto path = QStringLiteral("/org/freedesktop/secrets/collection/default/master");
                const auto secret = qdbus_cast<Secret>(args.at(1));
                items.insert(path, Item{attributes, secret.password});
                reply << QVariant::fromValue(QDBusObjectPath(path)) << QVariant::fromValue(noPrompt);
            } else if (method == "Delete") {
                items.remove(message.path());
                reply << QVariant::fromValue(noPrompt);
            } else {
                return false;
            }
            return bus.send(message.createReply(reply));
        }
    };
#endif

    struct BackendState {
        QMutex mutex;
        std::atomic<int> reads = 0, writes = 0;
        QMap<QString, QByteArray> records;
        std::atomic<bool> failWrite = false;
        std::atomic<bool> failDelete = false;
        std::atomic<bool> unavailable = false;
        std::atomic<bool> ranOnMain = false;
        std::atomic<bool> corruptRead = false;
    };

    class MemoryBackend final : public SecretBackend {
    public:
        explicit MemoryBackend(std::shared_ptr<BackendState> state)
            : m_state(std::move(state)) {}
        void read(const QString& key, ReadDone done) override {
            checkThread();
            ++m_state->reads;
            if (m_state->unavailable) {
                done({.status = Status::Unavailable, .error = QStringLiteral("locked")});
                return;
            }
            QByteArray bytes;
            bool found;
            {
                QMutexLocker lock(&m_state->mutex);
                found = m_state->records.contains(key);
                bytes = m_state->records.value(key);
            }
            if (found && m_state->corruptRead)
                bytes.append('!');
            done({.status = found ? Status::Found : Status::Missing, .bytes = bytes});
        }
        void write(const QString& key, const QByteArray& bytes, Done done) override {
            checkThread();
            ++m_state->writes;
            if (m_state->failWrite || m_state->unavailable) {
                done(false, QStringLiteral("write refused"));
                return;
            }
            {
                QMutexLocker lock(&m_state->mutex);
                m_state->records[key] = bytes;
            }
            done(true, {});
        }
        void remove(const QString& key, Done done) override {
            checkThread();
            if (m_state->failDelete || m_state->unavailable) {
                done(false, QStringLiteral("delete refused"));
                return;
            }
            {
                QMutexLocker lock(&m_state->mutex);
                m_state->records.remove(key);
            }
            done(true, {});
        }

    private:
        void checkThread() {
            if (QThread::currentThread() == QCoreApplication::instance()->thread())
                m_state->ranOnMain = true;
        }
        std::shared_ptr<BackendState> m_state;
    };

    Session session(const char* token = "refresh-one", qint64 id = 42) {
        return {.refresh_token = token, .username = handlers::Username{"alice"}, .user_id = handlers::UserId{id}};
    }
} // namespace

class TestSecretStore : public QObject {
    Q_OBJECT
private:
    std::unique_ptr<QTemporaryDir> m_root;
    std::shared_ptr<BackendState> m_backend;

    std::unique_ptr<SecretStore> store(const QString& apiOrigin = origin) {
        return std::make_unique<SecretStore>(
            apiOrigin,
            origin,
            [state = m_backend] { return std::make_unique<MemoryBackend>(state); },
            m_root->filePath("auth"));
    }
    bool save(SecretStore& store, const Session& value = session()) {
        std::optional<bool> result;
        store.storage().save(value, [&](bool ok) { result = ok; });
        if (!QTest::qWaitFor([&] { return result.has_value(); }))
            return false;
        return *result;
    }
    std::optional<Session> load(SecretStore& store) {
        std::optional<std::optional<Session>> result;
        store.storage().load([&](auto value) { result = std::move(value); });
        if (!QTest::qWaitFor([&] { return result.has_value(); }))
            return std::nullopt;
        return *result;
    }
    QString keyName(const QString& suffix) {
        const auto scope =
            QCryptographicHash::hash("driscord-test/secret-store-test\n" + origin.toUtf8(), QCryptographicHash::Sha256)
                .toHex();
        return QString::fromLatin1(scope) + "/" + suffix;
    }
    QByteArray legacyRecord(const QString& id = "42") {
        QByteArray key(32, 'k');
        return QJsonDocument(QJsonObject{{"schema", 1},
                                         {"origin", origin},
                                         {"user_id", id},
                                         {"username", "alice"},
                                         {"refresh_token", "older"},
                                         {"cache_key", QString::fromLatin1(key.toBase64())}})
            .toJson();
    }
    QString path(const QString& name) {
        auto scope = QCryptographicHash::hash(origin.toUtf8(), QCryptographicHash::Sha256).toHex();
        return m_root->filePath("auth/" + QString::fromLatin1(scope) + "/" + name);
    }
    QByteArray bytes(const QString& name) {
        QFile f(path(name));
        if (!f.open(QIODevice::ReadOnly))
            return {};
        return f.readAll();
    }
    void write(const QString& name, const QJsonObject& value) {
        QVERIFY(QDir().mkpath(QFileInfo(path(name)).absolutePath()));
        QFile f(path(name));
        QVERIFY(f.open(QIODevice::WriteOnly));
        QVERIFY(f.write(QJsonDocument(value).toJson()) > 0);
    }
private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName(QStringLiteral("driscord-test"));
        QCoreApplication::setApplicationName(QStringLiteral("secret-store-test"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
    }
    void init() {
        m_root = std::make_unique<QTemporaryDir>();
        QVERIFY(m_root->isValid());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_root->filePath("settings"));
        m_backend = std::make_shared<BackendState>();
    }
    void onlyMasterKeyTouchesBackendAndAnswersOnOwnerThread() {
        auto secrets = store();
        QSignalSpy keys(secrets.get(), &SecretStore::cacheKeyAvailable);
        QVERIFY(save(*secrets));
        QCOMPARE(load(*secrets), std::optional(session()));
        QVERIFY(!QSettings().contains(QStringLiteral("secrets/refresh_token")));
        QVERIFY(!QSettings().contains(QStringLiteral("session/refresh_token")));
        QCOMPARE(keys.first().at(1).toByteArray().size(), 32);
        QVERIFY(!m_backend->ranOnMain);
        std::optional<bool> result;
        const int reads = m_backend->reads;
        secrets->storage().renew(session("updated-token"), [&](bool ok) {
            QCOMPARE(QThread::currentThread(), thread());
            result = ok;
        });
        QTRY_VERIFY(result.has_value());
        QVERIFY(*result);
        QCOMPARE(load(*secrets), std::optional(session("updated-token")));
        QCOMPARE(m_backend->reads.load(), reads);
        QCOMPARE(m_backend->writes.load(), 1);
        QCOMPARE(m_backend->records.first().size(), 32);
        QVERIFY(m_backend->records.firstKey().endsWith("/master-key"));
        QVERIFY(!bytes("sessions.json").contains("updated-token"));
        QVERIFY(!bytes("sessions.json").contains(keys.first().at(1).toByteArray().toBase64()));
    }
    void migratesPlaintextOnlyAfterVerifiedSecureWrite() {
        QSettings settings;
        settings.setValue("secrets/refresh_token", "legacy-token");
        settings.setValue("session/user_id", 42);
        settings.setValue("session/username", "alice");
        settings.sync();
        auto secrets = store();
        QCOMPARE(load(*secrets), std::optional(session("legacy-token")));
        QVERIFY(!settings.contains("secrets/refresh_token"));
        QVERIFY(!m_backend->records.isEmpty());
    }
    void fallbackPromotesSameKey() {
        m_backend->unavailable = true;
        auto secrets = store();
        QSignalSpy keys(secrets.get(), &SecretStore::cacheKeyAvailable);
        QSignalSpy notices(secrets.get(), &SecretStore::storageNotice);
        QVERIFY(save(*secrets));
        const auto cache = keys.first().at(1).toByteArray();
        QCOMPARE(cache.size(), 32);
        QVERIFY(notices.isEmpty());
        QVERIFY(bytes("local_state.json").contains("basic_text"));
        const auto sessions = bytes("sessions.json");
        secrets.reset();
        m_backend->unavailable = false;
        secrets = store();
        QSignalSpy restored(secrets.get(), &SecretStore::cacheKeyAvailable);
        QCOMPARE(load(*secrets), std::optional(session()));
        QCOMPARE(restored.first().at(1).toByteArray(), cache);
        QCOMPARE(bytes("sessions.json"), sessions);
        QVERIFY(bytes("local_state.json").contains("keychain"));
        QVERIFY(!bytes("local_state.json").contains("encrypted_key"));
    }
    void lockedKeychainPreservesAllFiles() {
        {
            auto secrets = store();
            QVERIFY(save(*secrets));
        }
        const auto state = bytes("local_state.json");
        const auto sessions = bytes("sessions.json");
        m_backend->unavailable = true;
        auto secrets = store();
        QVERIFY(!load(*secrets));
        QVERIFY(!save(*secrets, session("other", 7)));
        QCOMPARE(bytes("sessions.json"), sessions);
        QCOMPARE(bytes("local_state.json"), state);
    }
    void migrationCombinesNewerFallbackWithOldCacheKey() {
        const auto old = keyName("42");
        const QByteArray key(32, 'k');
        m_backend->records[old] = legacyRecord();
        write("session.json", {{"schema", 1}, {"user_id", "42"}, {"username", "alice"}});
        QSettings ini(path("session-42.ini"), QSettings::IniFormat);
        ini.setValue("session/user_id", 42);
        ini.setValue("session/username", "alice");
        ini.setValue("session/refresh_token", "newer");
        ini.sync();
        auto secrets = store();
        QSignalSpy keys(secrets.get(), &SecretStore::cacheKeyAvailable);
        QCOMPARE(load(*secrets), std::optional(session("newer")));
        QCOMPARE(keys.first().at(1).toByteArray(), key);
        QVERIFY(!m_backend->records.contains(old));
        QVERIFY(!QFileInfo::exists(path("session-42.ini")));
        QVERIFY(!QFileInfo::exists(path("session.json")));
    }
    void logoutTombstonePreventsLegacyRestore() {
        write("session.json", {{"schema", 1}, {"user_id", "42"}, {"logged_out", true}});
        QSettings settings;
        settings.setValue("session/user_id", 42);
        settings.setValue("secrets/refresh_token", "stale");
        settings.sync();
        auto secrets = store();
        QVERIFY(!load(*secrets));
        secrets = store();
        QVERIFY(!load(*secrets));
        QVERIFY(!settings.contains("secrets/refresh_token"));
    }
    void savedAccountsCanBeSelectedAfterRestart_data() {
        QTest::addColumn<bool>("fallback");
        QTest::newRow("keychain") << false;
        QTest::newRow("fallback") << true;
    }

    void savedAccountsCanBeSelectedAfterRestart() {
        QFETCH(bool, fallback);
        m_backend->unavailable = fallback;
        {
            auto secrets = store();
            QVERIFY(save(*secrets, session("first-token", 42)));
            QVERIFY(save(*secrets, session("second-token", 7)));
        }
        auto secrets = store();
        QSignalSpy accounts(secrets.get(), &SecretStore::accountsChanged);
        QCOMPARE(load(*secrets), std::optional(session("second-token", 7)));
        QCOMPARE(accounts.last().first().toList().size(), 2);

        std::optional<bool> result;
        secrets->selectAccount(42, [&](bool ok) { result = ok; });
        QTRY_COMPARE(result, std::optional(true));
        QCOMPARE(load(*secrets), std::optional(session("first-token", 42)));

        result.reset();
        secrets->storage().clear([&](bool ok) { result = ok; });
        QTRY_COMPARE(result, std::optional(true));
        QCOMPARE(accounts.last().first().toList().size(), 1);
        result.reset();
        secrets->selectAccount(7, [&](bool ok) { result = ok; });
        QTRY_COMPARE(result, std::optional(true));
        QCOMPARE(load(*secrets), std::optional(session("second-token", 7)));
    }

    void failedSaveDoesNotLogThePreviousAccountOut() {
        auto secrets = store();
        QVERIFY(save(*secrets, session("first-token", 42)));
        QVERIFY(!save(*secrets, session("", 7)));

        std::optional<bool> result;
        secrets->storage().clear([&](bool ok) { result = ok; });
        QTRY_COMPARE(result, std::optional(true));
        result.reset();
        secrets->selectAccount(42, [&](bool ok) { result = ok; });
        QTRY_COMPARE(result, std::optional(true));
        QCOMPARE(load(*secrets), std::optional(session("first-token", 42)));
    }

    void fallbackIsScopedByOrigin() {
        m_backend->unavailable = true;
        auto first = store();
        auto second = store(QStringLiteral("https://other.test"));
        QVERIFY(save(*first));
        QVERIFY(!load(*second));
        QVERIFY(save(*second, session("other-origin")));
        QCOMPARE(load(*first), std::optional(session()));
        QCOMPARE(load(*second), std::optional(session("other-origin")));
    }
    void fallbackLogoutDoesNotDeletePreviousAccountsSecureRecord() {
        auto secrets = store();
        QVERIFY(save(*secrets));
        m_backend->unavailable = true;
        QVERIFY(save(*secrets, session("other-account", 7)));
        m_backend->unavailable = false;
        QSignalSpy cleared(secrets.get(), &SecretStore::cacheCleared);
        std::optional<bool> removed;
        secrets->storage().clear([&](bool ok) { removed = ok; });
        QTRY_VERIFY(removed.has_value());
        QVERIFY(*removed);
        QCOMPARE(cleared.first().at(0).toLongLong(), 7);
        QMutexLocker lock(&m_backend->mutex);
        QCOMPARE(m_backend->records.size(), 1);
    }
    void nativeBackendMigratesSessions() {
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
        if (!qEnvironmentVariableIsSet("DRISCORD_TEST_ISOLATED_KEYCHAIN"))
            QSKIP("Run through test_secret_store_migration with its isolated D-Bus session");
        qDBusRegisterMetaType<Secret>();
        SecretService service;
        auto bus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, "mock");
        QVERIFY(bus.registerVirtualObject("/modules/kwalletd6", &service));
        QVERIFY(bus.registerService("org.kde.kwalletd6"));
        service.walletKey = keyName("8");
        service.walletRecord = legacyRecord("8");
        QVERIFY(bus.registerVirtualObject("/org/freedesktop/secrets", &service, QDBusConnection::SubPath));
        QVERIFY(bus.registerService("org.freedesktop.secrets"));
        service.items.insert(
            "/org/freedesktop/secrets/collection/default/legacy",
            {{{"user", keyName("42")}, {"server", "Driscord"}, {"type", "base64"}}, legacyRecord().toBase64()});
        service.items.insert(
            "/org/freedesktop/secrets/collection/default/text",
            {{{"user", keyName("7")}, {"server", "Driscord"}, {"type", "plaintext"}}, legacyRecord("7")});
        const QJsonObject accounts{{"42", QJsonObject {}}, {"7", QJsonObject {}}, { "8", QJsonObject {} }};
        write("session.json", {{"schema", 1}, {"user_id", "42"}, { "accounts", accounts }});
        {
            SecretStore secrets(origin, origin, SecretStore::BackendFactory{}, m_root->filePath("auth"));
            QSignalSpy keys(&secrets, &SecretStore::cacheKeyAvailable);
            QCOMPARE(load(secrets), std::optional(session("older")));
            QCOMPARE(keys.first().at(1).toByteArray(), QByteArray(32, 'k'));
            QVERIFY(save(secrets, session("rotated-token")));
        }
        QVERIFY(service.walletRecord.isEmpty());
        QCOMPARE(service.items.size(), 1);
        const auto& item = service.items.first();
        QCOMPARE(item.attributes.value("user"), keyName("master-key"));
        QCOMPARE(item.attributes.value("server"), "Driscord");
        QCOMPARE(item.attributes.value("type"), "base64");
        QCOMPARE(QByteArray::fromBase64(item.password, QByteArray::AbortOnBase64DecodingErrors).size(), 32);
        QVERIFY(bytes("local_state.json").contains("keychain"));
        QVERIFY(!bytes("sessions.json").contains("legacy_cleanup"));
        QVERIFY(!QFileInfo::exists(path("session.json")));
        SecretStore restarted(origin, origin, SecretStore::BackendFactory{}, m_root->filePath("auth"));
        QCOMPARE(load(restarted), std::optional(session("rotated-token")));
        for (const int id : {7, 8}) {
            std::optional<bool> selected;
            restarted.selectAccount(id, [&](bool ok) { selected = ok; });
            QTRY_COMPARE(selected, std::optional(true));
            QCOMPARE(load(restarted), std::optional(session("older", id)));
        }
        bool removed = false;
        const auto master = keyName("master-key");
        std::unique_ptr<QThread> worker(QThread::create([&] {
            auto backend = SecretBackend::native();
            backend->remove(master, [&](bool ok, QString) { removed = ok; });
        }));
        worker->start();
        QTRY_VERIFY(worker->isFinished());
        QVERIFY(worker->wait());
        QVERIFY(removed);
        QVERIFY(service.items.isEmpty());
#else
        QSKIP("Linux Secret Service regression test");
#endif
    }
    void nativeBackendWithoutSecretService() {
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
        if (!qEnvironmentVariableIsSet("DRISCORD_TEST_ISOLATED_KEYCHAIN"))
            QSKIP("Run through test_secret_store_native with its isolated D-Bus session");
        // A service error must not look like a missing v1 record and commit an empty v2 store.
        write("session.json", {{"schema", 1}, {"user_id", "42"}});
        const auto journal = bytes("session.json");
        {
            SecretStore unavailable(origin, origin, SecretStore::BackendFactory{}, m_root->filePath("auth"));
            QVERIFY(!load(unavailable));
            QCOMPARE(bytes("session.json"), journal);
            QVERIFY(!QFileInfo::exists(path("sessions.json")));
        }
        QVERIFY(QFile::remove(path("session.json")));
        QSettings settings;
        settings.setValue("secrets/refresh_token", "legacy-token");
        settings.setValue("session/user_id", 42);
        settings.setValue("session/username", "alice");
        settings.sync();
        SecretStore secrets(origin, origin, SecretStore::BackendFactory{}, m_root->filePath("auth"));
        QSignalSpy keys(&secrets, &SecretStore::cacheKeyAvailable);
        QSignalSpy notices(&secrets, &SecretStore::storageNotice);
        QCOMPARE(load(secrets), std::optional(session("legacy-token")));
        QVERIFY(notices.isEmpty());
        QVERIFY(bytes("local_state.json").contains("basic_text"));
        for (const auto& name : {"local_state.json", "sessions.json"}) {
            struct stat info{};
            QCOMPARE(stat(QFile::encodeName(path(name)).constData(), &info), 0);
            QCOMPARE(info.st_mode & 0777, 0600);
        }
        QVERIFY(save(secrets, session("rotated-token")));
        QCOMPARE(load(secrets), std::optional(session("rotated-token")));
        QVERIFY(!keys.isEmpty());
        QCOMPARE(keys.last().at(1).toByteArray().size(), 32);
#else
        QSKIP("Linux Secret Service regression test");
#endif
    }
    void readbackMismatchPreservesLegacyAndDoesNotRestore() {
        QSettings settings;
        settings.setValue("secrets/refresh_token", "legacy-token");
        settings.setValue("session/user_id", 42);
        settings.setValue("session/username", "alice");
        settings.sync();
        m_backend->corruptRead = true;
        auto secrets = store();
        QVERIFY(!load(*secrets));
        QVERIFY(settings.contains("secrets/refresh_token"));
    }
    void canceledRestoreDoesNotUnlockThePreviousAccount() {
        auto secrets = store();
        QVERIFY(save(*secrets));
        QSignalSpy keys(secrets.get(), &SecretStore::cacheKeyAvailable);
        std::optional<std::optional<Session>> loaded;
        auto port = secrets->storage();
        port.load([&](auto value) { loaded = std::move(value); });
        port.cancel_load();
        QTRY_VERIFY(loaded.has_value());
        QCOMPARE(keys.count(), 0);
    }
    void logoutSuppressesKeysFromEarlierQueuedSaves() {
        auto secrets = store();
        QSignalSpy keys(secrets.get(), &SecretStore::cacheKeyAvailable);
        QSignalSpy cleared(secrets.get(), &SecretStore::cacheCleared);
        std::optional<bool> saved;
        std::optional<bool> removed;
        secrets->storage().save(session(), [&](bool ok) { saved = ok; });
        secrets->storage().clear([&](bool ok) { removed = ok; });
        QTRY_VERIFY(saved.has_value() && removed.has_value());
        QVERIFY(*saved);
        QVERIFY(*removed);
        QCOMPARE(keys.count(), 0);
        QCOMPARE(cleared.count(), 1);
        QVERIFY(!load(*secrets));
    }
    void customOriginNeverReceivesLegacyCredentials() {
        QSettings settings;
        settings.setValue("secrets/refresh_token", "production-token");
        settings.setValue("session/user_id", 42);
        settings.sync();
        auto secrets = store(QStringLiteral("https://other.test"));
        QVERIFY(!load(*secrets));
        QCOMPARE(m_backend->records.size(), 1);
        QVERIFY(settings.contains("secrets/refresh_token"));
    }
    void simultaneousFirstLaunchPreservesBothAccounts() {
        auto first = store();
        auto second = store();
        std::optional<bool> a, b;
        first->storage().save(session("a", 42), [&](bool ok) { a = ok; });
        second->storage().save(session("b", 7), [&](bool ok) { b = ok; });
        QTRY_VERIFY(a.has_value() && b.has_value());
        QVERIFY(*a && *b);
        QCOMPARE(m_backend->writes.load(), 1);
        QCOMPARE(QJsonDocument::fromJson(bytes("sessions.json")).object()["accounts"].toObject().size(), 2);
        QVERIFY(!QFileInfo::exists(path("credentials.lock")));
        QVERIFY(!QFileInfo::exists(path("sessions.lock")));
    }
    void migrationCleanupRetriesWithoutRestoringLoggedOutUser() {
        write("session.json", {{"schema", 1}, {"user_id", "42"}, {"logged_out", true}});
        m_backend->failDelete = true;
        {
            auto secrets = store();
            QVERIFY(!load(*secrets));
        }
        QVERIFY(bytes("sessions.json").contains("legacy_cleanup"));
        m_backend->failDelete = false;
        auto secrets = store();
        QVERIFY(!load(*secrets));
        QVERIFY(!bytes("sessions.json").contains("legacy_cleanup"));
    }
    void refusedKeychainWriteFallsBackSilently() {
        m_backend->failWrite = true;
        auto secrets = store();
        QSignalSpy notices(secrets.get(), &SecretStore::storageNotice);
        QVERIFY(save(*secrets));
        QCOMPARE(load(*secrets), std::optional(session()));
        QVERIFY(notices.isEmpty());
        QVERIFY(bytes("local_state.json").contains("basic_text"));
#ifndef Q_OS_WIN
        for (const auto& name : {"local_state.json", "sessions.json"}) {
            const auto permissions = QFileInfo(path(name)).permissions();
            QVERIFY(!(permissions & (QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ReadOther |
                                     QFileDevice::WriteOther)));
        }
#endif
    }
    void concurrentStoresNeverOverwriteReplacementOrResurrectLogout() {
        auto first = store();
        auto other = store();
        QVERIFY(save(*first));
        QCOMPARE(load(*other), std::optional(session()));
        QVERIFY(save(*first, session("replacement")));
        std::optional<bool> result;
        other->storage().renew(session("late"), [&](bool ok) { result = ok; });
        QTRY_COMPARE(result, std::optional(false));
        result.reset();
        other->storage().clear([&](bool ok) { result = ok; });
        QTRY_COMPARE(result, std::optional(true));
        QCOMPARE(load(*other), std::optional(session("replacement")));
        result.reset();
        first->storage().clear([&](bool ok) { result = ok; });
        QTRY_COMPARE(result, std::optional(true));
        result.reset();
        other->storage().renew(session("late"), [&](bool ok) { result = ok; });
        QTRY_COMPARE(result, std::optional(false));
        QVERIFY(!load(*first));
    }
    void ciphertextBoundToAccount() {
        auto secrets = store();
        QVERIFY(save(*secrets));
        auto doc = QJsonDocument::fromJson(bytes("sessions.json")).object();
        auto accounts = doc["accounts"].toObject();
        accounts.insert("7", accounts.take("42"));
        doc["active_user_id"] = "7";
        doc["accounts"] = accounts;
        write("sessions.json", doc);
        const auto original = bytes("sessions.json");
        QVERIFY(!load(*secrets));
        QCOMPARE(bytes("sessions.json"), original);
    }
    void originsAndAccountsHaveIndependentKeys() {
        auto first = store();
        QVERIFY(save(*first));
        auto second = store(QStringLiteral("https://other.test"));
        QVERIFY(save(*second, session("other-origin")));
        QCOMPARE(load(*first), std::optional(session()));
        QCOMPARE(load(*second), std::optional(session("other-origin")));
        QVERIFY(save(*first, session("other-account", 7)));
        QCOMPARE(load(*first), std::optional(session("other-account", 7)));
        QMutexLocker lock(&m_backend->mutex);
        QCOMPARE(m_backend->records.size(), 2);
    }
};

QTEST_GUILESS_MAIN(TestSecretStore)
#include "test_secret_store.moc"
