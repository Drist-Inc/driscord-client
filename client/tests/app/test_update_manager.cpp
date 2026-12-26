#include "update/UpdateManager.h"

#include "update/FilesystemPath.h"
#include "update/install_layout.hpp"
#include "update/minisign.hpp"
#include "update/platform.hpp"
#include "update/recovery.hpp"
#include "update/staging.hpp"

#include "minisign_signer.hpp"
#include "support/fs_helpers.h"
#include "support/http_fixture.h"

#include <QCryptographicHash>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include <chrono>
#include <optional>

using test_support::HttpFixture;
using test_support::HttpResponse;
using test_support::MinisignKeyPair;
using test_support::writeFile;
using InstallLayout = driscord::update::InstallLayout;
using State = QmlUpdateState::Value;

namespace {

    QString updateDirectory() {
        const auto name = driscord::update::kUpdateDirName;
        return QString::fromUtf8(name.data(), qsizetype(name.size()));
    }

    QString clientExecutable() {
        const auto path = driscord::update::kClientExecutable;
        return QString::fromUtf8(path.data(), qsizetype(path.size()));
    }

    bool buildInstallTree(const QString& root, const QByteArray& stamp) {
        return test_support::buildInstallTree(root, stamp) &&
               writeFile(root + '/' + clientExecutable(), "client " + stamp);
    }

    struct TestChannel {
        QByteArray manifest;
        QByteArray signature;
        QByteArray archive;
        QString archiveName;
    };

    void signChannel(TestChannel& channel,
                     const MinisignKeyPair& key,
                     const QString& version,
                     const QString& channelName = QStringLiteral("stable"),
                     bool servedFromVersionDir = false) {
        channel.manifest = QByteArray::fromStdString(test_support::update_manifest(version.toStdString(),
                                                                                   channel.archiveName.toStdString(),
                                                                                   channel.archive.toStdString(),
                                                                                   channelName.toStdString(),
                                                                                   servedFromVersionDir));
        channel.signature = QByteArray::fromStdString(key.sign_content(channel.manifest.toStdString()));
    }

    TestChannel makeChannel(const QString& workDir,
                            const MinisignKeyPair& key,
                            const QString& version,
                            const QByteArray& corruptArchiveWith = {}) {
        TestChannel channel;
        const QString tree = workDir + "/tree";
        if (!buildInstallTree(tree, "new")) {
            return channel;
        }
        channel.archiveName = QStringLiteral("driscord-client-%1-linux-x86_64.tar.gz").arg(version);
        const QString archivePath = workDir + '/' + channel.archiveName;
        QProcess tar;
        tar.setWorkingDirectory(tree);
        tar.start(QStandardPaths::findExecutable(QStringLiteral("tar")),
                  {QStringLiteral("-czf"), archivePath, QStringLiteral(".")});
        if (!tar.waitForFinished(10000) || tar.exitCode() != 0) {
            return channel;
        }
        QFile archive(archivePath);
        if (!archive.open(QFile::ReadOnly)) {
            return channel;
        }
        channel.archive = archive.readAll();
        signChannel(channel, key, version);
        if (!corruptArchiveWith.isEmpty()) {
            channel.archive.replace(0, corruptArchiveWith.size(), corruptArchiveWith);
        }
        return channel;
    }

    TestChannel
    makeSingleFileChannel(const MinisignKeyPair& key, const QString& version, const QByteArray& imageBytes) {
        TestChannel channel;
        channel.archive = imageBytes;
        channel.archiveName = QStringLiteral("driscord-client-%1-linux-x86_64.AppImage").arg(version);
        signChannel(channel, key, version);
        return channel;
    }

    TestChannel makeManifest(const MinisignKeyPair& key,
                             const QString& version,
                             const QString& channelName = QStringLiteral("stable"),
                             bool servedFromVersionDir = false) {
        TestChannel channel;
        channel.archive = "archive " + version.toUtf8();
        channel.archiveName = QStringLiteral("driscord-client-%1-linux-x86_64.tar.gz").arg(version);
        signChannel(channel, key, version, channelName, servedFromVersionDir);
        return channel;
    }

    void enqueueChannel(HttpFixture& fixture, const TestChannel& channel, bool withArchive = true) {
        fixture.enqueue({200, channel.manifest, "application/json"});
        fixture.enqueue({200, channel.signature, "text/plain"});
        if (withArchive) {
            fixture.enqueue({200, channel.archive, "application/octet-stream"});
        }
    }

    struct SignedCompatibility {
        QByteArray document;
        QByteArray signature;
    };

    SignedCompatibility makeCompatibilityPolicy(const MinisignKeyPair& key,
                                                const QString& apiOrigin,
                                                std::int64_t revision,
                                                std::int64_t expiresAtUnix,
                                                const QString& minimumVersion,
                                                const QString& project = QStringLiteral("driscord")) {
        const QByteArray document =
            QStringLiteral(
                R"({"schema":1,"project":"%1","api_origin":"%2","revision":%3,"expires_at":%4,"minimum_version":"%5"})")
                .arg(project, apiOrigin)
                .arg(revision)
                .arg(expiresAtUnix)
                .arg(minimumVersion)
                .toUtf8();
        const QByteArray signature = QByteArray::fromStdString(key.sign_content(document.toStdString()));
        return {.document = document, .signature = signature};
    }

    std::int64_t unixSecondsNow() {
        return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
            .count();
    }

    QString policySettingsGroup(const QString& apiOrigin) {
        return QStringLiteral("updates/policy/") +
               QString::fromLatin1(QCryptographicHash::hash(apiOrigin.toUtf8(), QCryptographicHash::Sha256).toHex());
    }

    struct CompatibilityOutcome {
        bool finished = false;
        std::optional<QString> minimum;
    };

    CompatibilityOutcome fetchCompatibilitySync(UpdateManager& manager, const QString& apiOrigin) {
        CompatibilityOutcome outcome;
        manager.fetchCompatibility(apiOrigin, [&outcome](std::optional<QString> minimum) {
            outcome.minimum = std::move(minimum);
            outcome.finished = true;
        });
        outcome.finished = QTest::qWaitFor([&outcome] { return outcome.finished; }, 5000);
        return outcome;
    }

    void drainEvents() {
        QEventLoop loop;
        QTimer::singleShot(0, &loop, &QEventLoop::quit);
        loop.exec();
    }

    HttpResponse redirectResponse(int status, const QString& location) {
        return {
            .status = status,
            .body = "redirected",
            .contentType = "text/plain",
            .headers = {{"Location", location.toUtf8()}},
        };
    }

} // namespace

class TestUpdateManager : public QObject {
    Q_OBJECT

    QString tarPath() const { return QStandardPaths::findExecutable(QStringLiteral("tar")); }

    driscord::update::UpdateService::Config baseConfig(const HttpFixture& fixture,
                                                       const MinisignKeyPair& key,
                                                       const QString& rootDir,
                                                       const QString& fallbackDir) const {
        driscord::update::UpdateService::Config config;
        auto& update = config;
        update.base_url = fixture.baseUrl().toStdString();
        update.channel = "stable";
        update.target = {"linux-amd64", "linux/amd64", ".tar.gz", driscord::update::Artifact::Archive};
        update.current_version = "1.0.0";
        update.current_display = "1.0.0";
        update.trusted_keys = {*driscord::update::minisign::parse_public_key(key.public_key_line())};
        update.automatic_checks = false;
        if (QFileInfo(rootDir).isDir()) {
            update.layout = {
                .kind = InstallLayout::Kind::WindowsFlat,
                .root_dir = toFilesystemPath(QFileInfo(rootDir).absoluteFilePath()),
                .relaunch_path = toFilesystemPath(rootDir + '/' + clientExecutable()),
                .appimage_path = {},
            };
        }
        update.fallback_staging_dir = toFilesystemPath(fallbackDir);
        return config;
    }

    driscord::update::UpdateService::Config appImageConfig(const HttpFixture& fixture,
                                                           const MinisignKeyPair& key,
                                                           const QString& imagePath,
                                                           const QString& fallbackDir) const {
        auto config = baseConfig(fixture, key, {}, fallbackDir);
        config.target.archive_suffix = ".AppImage";
        config.target.artifact = driscord::update::Artifact::Image;
        config.layout = driscord::update::detect_install_layout("/irrelevant/exe", toFilesystemPath(imagePath));
        return config;
    }

    static QByteArray fakeAppImageBytes() {
        QByteArray bytes = QByteArrayLiteral("\x7f"
                                             "ELF\x02\x01\x01\x00"
                                             "AI\x02\x00");
        bytes.append(2048, 'x');
        return bytes;
    }

private slots:
    void initTestCase() {
        QCoreApplication::setOrganizationName(QStringLiteral("driscord-test"));
        QCoreApplication::setApplicationName(QStringLiteral("DriscordUpdateTest"));
    }

    void init() { QSettings().clear(); }

    void fullPipelineReachesReadyToApply() {
        if (tarPath().isEmpty()) {
            QSKIP("no tar executable on this host");
        }
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString root = temp.filePath("install");
        QVERIFY(buildInstallTree(root, "old"));

        const auto key = MinisignKeyPair::generate();
        const auto channel = makeChannel(temp.filePath("channel"), key, "9.9.9");
        QVERIFY(!channel.archive.isEmpty());

        HttpFixture fixture;
        QVERIFY(fixture.listening());
        enqueueChannel(fixture, channel);

        UpdateManager manager(baseConfig(fixture, key, root, temp.filePath("fallback")));
        QCOMPARE(manager.state(), State::Idle);

        manager.setAutomaticUpdates(true);
        manager.deferUntilRestart();
        manager.checkInBackground();
        QCOMPARE(manager.state(), State::Checking);
        QTRY_COMPARE(manager.state(), State::UpdateAvailable);
        QCOMPARE(manager.latestVersion(), QStringLiteral("9.9.9"));
        QVERIFY(manager.noticeVisible());
        QVERIFY(manager.installOnRestart());

        manager.downloadUpdate();
        QTRY_COMPARE(manager.state(), State::ReadyToApply);
        QVERIFY(manager.canApply());
        QVERIFY(manager.installOnRestart());
        QVERIFY(manager.applyHint().isEmpty());

        QCOMPARE(fixture.requests().size(), 3);
        QCOMPARE(fixture.requests()[0].path, QByteArrayLiteral("/stable/linux-amd64/latest.json"));
        QCOMPARE(fixture.requests()[1].path, QByteArrayLiteral("/stable/linux-amd64/latest.json.minisig"));
        QCOMPARE(fixture.requests()[2].path, "/stable/linux-amd64/9.9.9/" + channel.archiveName.toUtf8());

        QVERIFY(QFileInfo(root + '/' + updateDirectory() + "/payload/" + clientExecutable()).isFile());
    }

    void releaseNotesRemainVisibleDuringChecksAndAfterErrors() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto key = MinisignKeyPair::generate();
        auto channel = makeManifest(key, QStringLiteral("1.0.0"));
        channel.manifest.insert(1, R"("notes":"- faster calls\n- fewer bugs",)");
        channel.signature = QByteArray::fromStdString(key.sign_content(channel.manifest.toStdString()));

        HttpFixture fixture;
        QVERIFY(fixture.listening());
        enqueueChannel(fixture, channel, false);

        UpdateManager manager(baseConfig(fixture, key, {}, temp.filePath("fallback")));
        QVERIFY(manager.latestNotes().isEmpty());
        QVERIFY(manager.notesVersion().isEmpty());
        manager.checkForUpdates();
        QTRY_COMPARE(manager.state(), State::UpToDate);
        const QString notes = QStringLiteral("- faster calls\n- fewer bugs");
        QCOMPARE(manager.latestNotes(), notes);
        QCOMPARE(manager.notesVersion(), QStringLiteral("1.0.0"));

        fixture.enqueue({503, "unavailable", "text/plain"});
        manager.checkForUpdates();
        QCOMPARE(manager.state(), State::Checking);
        QCOMPARE(manager.latestNotes(), notes);
        QCOMPARE(manager.notesVersion(), QStringLiteral("1.0.0"));
        QVERIFY(manager.latestVersion().isEmpty());
        QTRY_COMPARE(manager.state(), State::Error);
        QCOMPARE(manager.latestNotes(), notes);
        QCOMPARE(manager.notesVersion(), QStringLiteral("1.0.0"));

        auto newer = makeManifest(key, QStringLiteral("1.1.0"));
        newer.manifest.insert(1, R"("notes":"- updated notes",)");
        newer.signature = QByteArray::fromStdString(key.sign_content(newer.manifest.toStdString()));
        enqueueChannel(fixture, newer, false);
        manager.checkForUpdates();
        QCOMPARE(manager.latestNotes(), notes);
        QCOMPARE(manager.notesVersion(), QStringLiteral("1.0.0"));
        QTRY_COMPARE(manager.state(), State::UpdateAvailable);
        QCOMPARE(manager.latestNotes(), QStringLiteral("- updated notes"));
        QCOMPARE(manager.notesVersion(), QStringLiteral("1.1.0"));

        enqueueChannel(fixture, makeManifest(key, QStringLiteral("1.0.0")), false);
        manager.checkForUpdates();
        QCOMPARE(manager.state(), State::Checking);
        QCOMPARE(manager.latestNotes(), QStringLiteral("- updated notes"));
        QCOMPARE(manager.notesVersion(), QStringLiteral("1.1.0"));
        QTRY_COMPARE(manager.state(), State::UpToDate);
        QVERIFY(manager.latestNotes().isEmpty());
        QVERIFY(manager.notesVersion().isEmpty());
    }

    void loadingReleasesAlsoLoadsSignedReleaseNotes() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto key = MinisignKeyPair::generate();
        const auto withNotes = [&key](const QString& version, const QString& channelName, bool versionDir) {
            auto channel = makeManifest(key, version, channelName, versionDir);
            channel.manifest.insert(1, "\"notes\":\"- changes in " + version.toUtf8() + "\",");
            channel.signature = QByteArray::fromStdString(key.sign_content(channel.manifest.toStdString()));
            return channel;
        };
        const auto latest = withNotes(QStringLiteral("1.1.0"), QStringLiteral("stable"), false);
        const auto stable = withNotes(QStringLiteral("1.1.0"), QStringLiteral("stable"), true);
        const auto installed = withNotes(QStringLiteral("1.0.0"), QStringLiteral("stable"), true);
        const auto beta = withNotes(QStringLiteral("1.1.0-rc.1"), QStringLiteral("beta"), true);

        HttpFixture fixture;
        QVERIFY(fixture.listening());
        fixture.setHandler([latest, stable, installed, beta](const test_support::HttpRequest& request) -> HttpResponse {
            if (request.path == "/stable/linux-amd64/") {
                return {200, R"(<a href="1.0.0/">1.0.0</a><a href="1.1.0/">1.1.0</a>)", "text/html"};
            }
            if (request.path == "/beta/linux-amd64/") {
                return {200, R"(<a href="1.1.0-rc.1/">1.1.0-rc.1</a>)", "text/html"};
            }
            if (request.path == "/stable/linux-amd64/latest.json") {
                return {200, latest.manifest, "application/json"};
            }
            if (request.path == "/stable/linux-amd64/latest.json.minisig") {
                return {200, latest.signature, "text/plain"};
            }
            const auto respond = [&request](const QByteArray& path, const TestChannel& channel) -> HttpResponse {
                if (request.path == path) {
                    return {200, channel.manifest, "application/json"};
                }
                return {200, channel.signature, "text/plain"};
            };
            if (request.path.startsWith("/stable/linux-amd64/1.1.0/manifest.json")) {
                return respond("/stable/linux-amd64/1.1.0/manifest.json", stable);
            }
            if (request.path.startsWith("/stable/linux-amd64/1.0.0/manifest.json")) {
                return respond("/stable/linux-amd64/1.0.0/manifest.json", installed);
            }
            if (request.path.startsWith("/beta/linux-amd64/1.1.0-rc.1/manifest.json")) {
                return respond("/beta/linux-amd64/1.1.0-rc.1/manifest.json", beta);
            }
            return {404, {}, "text/plain"};
        });

        UpdateManager manager(baseConfig(fixture, key, {}, temp.filePath("fallback")));
        QSignalSpy historyChanged(&manager, &UpdateManager::releaseNotesChanged);
        QSignalSpy releasesChanged(&manager, &UpdateManager::releasesChanged);
        QVERIFY(manager.releaseNotes().isEmpty());
        manager.loadReleases();
        QTRY_COMPARE(manager.releases().size(), 2);
        QTRY_COMPARE(manager.releaseNotes().size(), 2);
        const auto history = manager.releaseNotes();
        QCOMPARE(history[0].toMap().value("version").toString(), QStringLiteral("1.1.0"));
        QCOMPARE(history[0].toMap().value("channel").toString(), QStringLiteral("stable"));
        QCOMPARE(history[0].toMap().value("notes").toString(), QStringLiteral("- changes in 1.1.0"));
        QCOMPARE(history[1].toMap().value("version").toString(), QStringLiteral("1.0.0"));
        QCOMPARE(history[1].toMap().value("notes").toString(), QStringLiteral("- changes in 1.0.0"));
        QVERIFY(!historyChanged.isEmpty());
        QCOMPARE(releasesChanged.size(), 1);
        QTRY_COMPARE(manager.latestNotes(), QStringLiteral("- changes in 1.1.0"));
        QCOMPARE(manager.latestVersion(), QStringLiteral("1.1.0"));
        QCOMPARE(manager.state(), State::UpdateAvailable);
        QVERIFY(!manager.noticeVisible());
        QCOMPARE(fixture.requests().size(), 7);
        for (const auto& request : fixture.requests()) QVERIFY(!request.path.startsWith("/beta/"));

        fixture.setHandler([](const test_support::HttpRequest&) -> HttpResponse { return {503, {}, "text/plain"}; });
        manager.checkForUpdates();
        QTRY_COMPARE(manager.state(), State::Error);
        QCOMPARE(manager.releaseNotes(), history);
        QCOMPARE(releasesChanged.size(), 1);
    }

    void viewingAnOlderReleaseOnlyFetchesItsSignedNotes() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto key = MinisignKeyPair::generate();
        auto latest = makeManifest(key, QStringLiteral("1.1.0"));
        latest.manifest.insert(1, R"("notes":"- latest changes",)");
        latest.signature = QByteArray::fromStdString(key.sign_content(latest.manifest.toStdString()));
        auto older = makeManifest(key, QStringLiteral("0.9.0"));
        signChannel(older, key, QStringLiteral("0.9.0"), QStringLiteral("stable"), true);
        older.manifest.insert(1, R"("notes":"- older changes",)");
        older.signature = QByteArray::fromStdString(key.sign_content(older.manifest.toStdString()));

        HttpFixture fixture;
        QVERIFY(fixture.listening());
        fixture.setHandler([latest, older](const test_support::HttpRequest& request) -> HttpResponse {
            if (request.path == "/stable/linux-amd64/latest.json") {
                return {200, latest.manifest, "application/json"};
            }
            if (request.path == "/stable/linux-amd64/latest.json.minisig") {
                return {200, latest.signature, "text/plain"};
            }
            if (request.path == "/stable/linux-amd64/0.9.0/manifest.json") {
                return {200, older.manifest, "application/json"};
            }
            if (request.path == "/stable/linux-amd64/0.9.0/manifest.json.minisig") {
                return {200, older.signature, "text/plain"};
            }
            return {404, {}, "text/plain"};
        });

        UpdateManager manager(baseConfig(fixture, key, {}, temp.filePath("fallback")));
        manager.checkForUpdates();
        QTRY_COMPARE(manager.state(), State::UpdateAvailable);
        QCOMPARE(manager.latestVersion(), QStringLiteral("1.1.0"));
        QCOMPARE(manager.latestNotes(), QStringLiteral("- latest changes"));

        manager.showReleaseNotes(QStringLiteral("0.9.0"), QStringLiteral("stable"));
        QCOMPARE(manager.state(), State::UpdateAvailable);
        QCOMPARE(manager.latestVersion(), QStringLiteral("1.1.0"));
        QTRY_COMPARE(manager.releaseNotes().size(), 1);
        const auto chosen = manager.releaseNotes();
        QCOMPARE(chosen[0].toMap().value("version").toString(), QStringLiteral("0.9.0"));
        QCOMPARE(chosen[0].toMap().value("notes").toString(), QStringLiteral("- older changes"));
        QCOMPARE(manager.latestNotes(), QStringLiteral("- latest changes"));
        QCOMPARE(manager.notesVersion(), QStringLiteral("1.1.0"));
        QCOMPARE(manager.state(), State::UpdateAvailable);
        QCOMPARE(manager.latestVersion(), QStringLiteral("1.1.0"));
        QVERIFY(!manager.busy());
        QVERIFY(!manager.canApply());
        QVERIFY(manager.errorText().isEmpty());
        QCOMPARE(fixture.requests().size(), 4);
        QCOMPARE(fixture.requests()[2].path, QByteArrayLiteral("/stable/linux-amd64/0.9.0/manifest.json"));
        QCOMPARE(fixture.requests()[3].path, QByteArrayLiteral("/stable/linux-amd64/0.9.0/manifest.json.minisig"));

        // Reopening the page rechecks, so let that settle before reading what
        // it left behind; the notes are already in place and cannot be waited on.
        manager.loadReleases();
        QTRY_COMPARE(manager.state(), State::UpdateAvailable);
        QCOMPARE(manager.latestNotes(), QStringLiteral("- latest changes"));
        QCOMPARE(manager.notesVersion(), QStringLiteral("1.1.0"));
        QCOMPARE(manager.latestVersion(), QStringLiteral("1.1.0"));
        QVERIFY(!manager.busy());
        QCOMPARE(fixture.requests().size(), 7);
    }

    void sideBySideUpdatesLeaveForeignStateAlone() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto expected = std::string_view(driscord::kClientEnvironment) == "testing"
                                  ? QStringLiteral(".update-testing")
                                  : QStringLiteral(".update");
        QCOMPARE(updateDirectory(), expected);
        const auto foreign = updateDirectory() == QStringLiteral(".update") ? QStringLiteral(".update-testing")
                                                                            : QStringLiteral(".update");
        QVERIFY(writeFile(temp.filePath(foreign + "/pending"), "swapping 42\n"));
        QVERIFY(writeFile(temp.filePath(foreign + "/download/image.AppImage"), "foreign image"));
        QVERIFY(writeFile(temp.filePath(updateDirectory() + "/download/image.AppImage"), "own image"));
        const auto root = toFilesystemPath(temp.path());
        const InstallLayout layout{.kind = InstallLayout::Kind::WindowsFlat,
                                   .root_dir = root,
                                   .relaunch_path = root / "driscord_client.exe",
                                   .appimage_path = {}};
        QVERIFY(!driscord::update::read_pending(root));
        QCOMPARE(driscord::update::begin_launch(layout, [](std::int64_t) { return false; }),
                 driscord::update::Launch::Settled);
        driscord::update::cleanup_update_dir(root);
        QVERIFY(!QFileInfo::exists(temp.filePath(updateDirectory())));
        QVERIFY(QFileInfo::exists(temp.filePath(foreign + "/pending")));
        QFile image(temp.filePath(foreign + "/download/image.AppImage"));
        QVERIFY(image.open(QFile::ReadOnly));
        QCOMPARE(image.readAll(), QByteArray("foreign image"));
    }

    void sha256MismatchDiscardsTheDownload() {
        if (tarPath().isEmpty()) {
            QSKIP("no tar executable on this host");
        }
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString root = temp.filePath("install");
        QVERIFY(buildInstallTree(root, "old"));

        const auto key = MinisignKeyPair::generate();
        const auto channel = makeChannel(temp.filePath("channel"), key, "9.9.9", QByteArrayLiteral("XXXX"));
        QVERIFY(!channel.archive.isEmpty());

        HttpFixture fixture;
        enqueueChannel(fixture, channel);

        UpdateManager manager(baseConfig(fixture, key, root, temp.filePath("fallback")));
        manager.checkForUpdates();
        QTRY_COMPARE(manager.state(), State::UpdateAvailable);
        manager.downloadUpdate();
        QTRY_COMPARE(manager.state(), State::Error);
        QVERIFY(manager.errorText().contains(QStringLiteral("sha256")));
        QTRY_VERIFY(!QFileInfo::exists(root + '/' + updateDirectory() + "/download/" + channel.archiveName +
                                       QStringLiteral(".part")));
    }

    void aDownloadLargerThanItsManifestIsCancelled() {
        if (tarPath().isEmpty()) {
            QSKIP("no tar executable on this host");
        }
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString root = temp.filePath("install");
        QVERIFY(buildInstallTree(root, "old"));

        const auto key = MinisignKeyPair::generate();
        const auto channel = makeChannel(temp.filePath("channel"), key, "9.9.9");
        QVERIFY(!channel.archive.isEmpty());

        HttpFixture fixture;
        enqueueChannel(fixture, channel, false);
        fixture.enqueue({200, channel.archive + QByteArray(4096, 'x'), "application/octet-stream"});

        UpdateManager manager(baseConfig(fixture, key, root, temp.filePath("fallback")));
        manager.checkForUpdates();
        QTRY_COMPARE(manager.state(), State::UpdateAvailable);
        manager.downloadUpdate();
        QTRY_COMPARE(manager.state(), State::Error);
        QCOMPARE(manager.errorText(), QStringLiteral("download size mismatch"));
        QTRY_VERIFY(!QFileInfo::exists(root + '/' + updateDirectory() + "/download/" + channel.archiveName +
                                       QStringLiteral(".part")));
    }

    void aDownloadThatCannotBeStagedFails() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto key = MinisignKeyPair::generate();
        const auto channel = makeManifest(key, QStringLiteral("9.9.9"));
        HttpFixture fixture;
        enqueueChannel(fixture, channel, false);
        QVERIFY(writeFile(temp.filePath("fallback"), "a file where the staging directory goes"));

        UpdateManager manager(baseConfig(fixture, key, {}, temp.filePath("fallback")));
        manager.checkForUpdates();
        QTRY_COMPARE(manager.state(), State::UpdateAvailable);
        QList<State> states;
        connect(&manager, &UpdateManager::stateChanged, this, [&] { states << manager.state(); });
        manager.downloadUpdate();
        QCOMPARE(manager.state(), State::Downloading);
        QTRY_COMPARE(manager.state(), State::Error);
        QCOMPARE(states, (QList<State>{State::Downloading, State::Error}));
        QVERIFY2(manager.errorText().startsWith("download failed: cannot create"), qPrintable(manager.errorText()));
        QCOMPARE(fixture.requests().size(), 2);
    }

    void nonPortableLayoutDownloadsButCannotApply() {
        if (tarPath().isEmpty()) {
            QSKIP("no tar executable on this host");
        }
        QTemporaryDir temp;
        QVERIFY(temp.isValid());

        const auto key = MinisignKeyPair::generate();
        const auto channel = makeChannel(temp.filePath("channel"), key, "9.9.9");
        QVERIFY(!channel.archive.isEmpty());

        HttpFixture fixture;
        enqueueChannel(fixture, channel);

        auto config = baseConfig(fixture, key, temp.filePath("nowhere"), temp.filePath("fallback"));
        QVERIFY(!config.layout.portable());

        UpdateManager manager(config);
        manager.checkForUpdates();
        QTRY_COMPARE(manager.state(), State::UpdateAvailable);
        manager.downloadUpdate();
        QTRY_COMPARE(manager.state(), State::ReadyToApply);
        QVERIFY(!manager.canApply());
        QVERIFY(manager.applyHint().contains(temp.filePath("fallback")));

        QSignalSpy restarting(&manager, &UpdateManager::aboutToRestart);
        manager.applyAndRestart();
        QCOMPARE(manager.state(), State::ReadyToApply);
        // Nothing will be installed, so nothing has to make way for it.
        QCOMPARE(restarting.count(), 0);
    }

    void theChosenTrackIsStored() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString root = temp.filePath("install");
        QVERIFY(buildInstallTree(root, "old"));
        const auto key = MinisignKeyPair::generate();

        HttpFixture fixture;
        enqueueChannel(fixture, makeManifest(key, QStringLiteral("1.1.0")), false);
        enqueueChannel(fixture, makeManifest(key, QStringLiteral("1.2.0-rc.1"), QStringLiteral("beta")), false);

        UpdateManager manager(baseConfig(fixture, key, root, temp.filePath("fallback")));
        QCOMPARE(manager.track(), QStringLiteral("stable"));
        manager.setTrack(QStringLiteral("beta"));
        QTRY_COMPARE(manager.state(), State::UpdateAvailable);
        QCOMPARE(QSettings().value("updates/track").toString(), QStringLiteral("beta"));
    }

    void anOlderSignedBuildCanBeInstalled() {
        if (tarPath().isEmpty()) {
            QSKIP("no tar executable on this host");
        }
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString root = temp.filePath("install");
        QVERIFY(buildInstallTree(root, "old"));
        const auto key = MinisignKeyPair::generate();
        auto older = makeChannel(temp.filePath("channel"), key, "0.9.0");
        QVERIFY(!older.archive.isEmpty());
        signChannel(older, key, QStringLiteral("0.9.0"), QStringLiteral("stable"), true);
        HttpFixture fixture;
        enqueueChannel(fixture, older);

        UpdateManager manager(baseConfig(fixture, key, root, temp.filePath("fallback")));
        manager.installVersion(QStringLiteral("0.9.0"), QStringLiteral("stable"));
        QTRY_COMPARE(manager.state(), State::ReadyToApply);
        QCOMPARE(manager.latestVersion(), QStringLiteral("0.9.0"));
        QCOMPARE(fixture.requests().at(0).path, QByteArray("/stable/linux-amd64/0.9.0/manifest.json"));
        QCOMPARE(fixture.requests().at(1).path, QByteArray("/stable/linux-amd64/0.9.0/manifest.json.minisig"));
        QCOMPARE(fixture.requests().at(2).path, "/stable/linux-amd64/0.9.0/" + older.archiveName.toUtf8());
    }

    void apkIsVerifiedAndStagedWithoutAnArchiveExtractor() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto key = MinisignKeyPair::generate();
        auto channel = makeSingleFileChannel(key, QStringLiteral("9.9.9"), QByteArray("APK payload"));
        channel.archiveName = QStringLiteral("driscord-9.9.9.apk");
        signChannel(channel, key, QStringLiteral("9.9.9"));
        HttpFixture fixture;
        enqueueChannel(fixture, channel);
        auto config = baseConfig(fixture, key, {}, temp.filePath("updates"));
        config.target.artifact = driscord::update::Artifact::Apk;
        config.target.archive_suffix = ".apk";
        UpdateManager manager(config, nullptr, QStringLiteral("/does/not/exist/tar"));
        manager.checkForUpdates();
        QTRY_COMPARE(manager.state(), State::UpdateAvailable);
        manager.downloadUpdate();
        QTRY_COMPARE(manager.state(), State::ReadyToApply);
        QVERIFY(manager.canApply());
        QFile apk(temp.filePath("updates/download/" + channel.archiveName));
        QVERIFY(apk.open(QIODevice::ReadOnly));
        QCOMPARE(apk.readAll(), channel.archive);
    }

    void appImagePipelineReachesReadyToApply() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString image = temp.filePath("apps/Driscord.AppImage");
        QVERIFY(writeFile(image, "old image"));

        const auto key = MinisignKeyPair::generate();
        const auto channel = makeSingleFileChannel(key, QStringLiteral("9.9.9"), fakeAppImageBytes());

        HttpFixture fixture;
        enqueueChannel(fixture, channel);

        UpdateManager manager(appImageConfig(fixture, key, image, temp.filePath("fallback")));
        manager.checkForUpdates();
        QTRY_COMPARE(manager.state(), State::UpdateAvailable);
        manager.downloadUpdate();
        QTRY_COMPARE(manager.state(), State::ReadyToApply);
        QVERIFY(manager.canApply());
        QVERIFY(manager.applyHint().isEmpty());

        const QString downloaded = temp.filePath("apps/" + updateDirectory() + "/download/" + channel.archiveName);
        QFile staged(downloaded);
        QVERIFY(staged.open(QIODevice::ReadOnly));
        QCOMPARE(staged.readAll(), channel.archive);
#ifndef Q_OS_WIN
        QVERIFY(QFileInfo(downloaded).isExecutable());
#endif
    }

    void appImageWithABadHeaderIsRejected() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString image = temp.filePath("apps/Driscord.AppImage");
        QVERIFY(writeFile(image, "old image"));

        const auto key = MinisignKeyPair::generate();
        const auto channel =
            makeSingleFileChannel(key, QStringLiteral("9.9.9"), QByteArray("definitely not an ELF").append(2048, 'x'));

        HttpFixture fixture;
        enqueueChannel(fixture, channel);

        UpdateManager manager(appImageConfig(fixture, key, image, temp.filePath("fallback")));
        manager.checkForUpdates();
        QTRY_COMPARE(manager.state(), State::UpdateAvailable);
        manager.downloadUpdate();
        QTRY_COMPARE(manager.state(), State::Error);
        QVERIFY(manager.errorText().contains(QStringLiteral("AppImage")));
    }

    void nonAppImageRunDownloadsButCannotApply() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());

        const auto key = MinisignKeyPair::generate();
        const auto channel = makeSingleFileChannel(key, QStringLiteral("9.9.9"), fakeAppImageBytes());

        HttpFixture fixture;
        enqueueChannel(fixture, channel);

        auto config = appImageConfig(fixture, key, {}, temp.filePath("fallback"));
        QCOMPARE(config.layout.kind, InstallLayout::Kind::None);

        UpdateManager manager(config);
        manager.checkForUpdates();
        QTRY_COMPARE(manager.state(), State::UpdateAvailable);
        manager.downloadUpdate();
        QTRY_COMPARE(manager.state(), State::ReadyToApply);
        QVERIFY(!manager.canApply());
        QVERIFY(manager.applyHint().contains(temp.filePath("fallback")));
        QSignalSpy restarting(&manager, &UpdateManager::aboutToRestart);
        manager.applyAndRestart();
        QCOMPARE(manager.state(), State::ReadyToApply);
        // Nothing will be installed, so nothing has to make way for it.
        QCOMPARE(restarting.count(), 0);
    }

    void extractorFailureIsReportedOnce() {
        if (tarPath().isEmpty()) {
            QSKIP("no tar executable on this host");
        }
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString root = temp.filePath("install");
        QVERIFY(buildInstallTree(root, "old"));
#ifdef Q_OS_WIN
        const QString failingTar = temp.filePath("missing-tar.exe");
#else
        const QString failingTar = temp.filePath("tar");
        QVERIFY(writeFile(failingTar, "#!/bin/sh\nkill -9 $$\n"));
        QVERIFY(QFile::setPermissions(failingTar, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
#endif

        const auto key = MinisignKeyPair::generate();
        const auto channel = makeChannel(temp.filePath("channel"), key, "9.9.9");
        QVERIFY(!channel.archive.isEmpty());
        HttpFixture fixture;
        enqueueChannel(fixture, channel);

        auto config = baseConfig(fixture, key, root, temp.filePath("fallback"));
        UpdateManager manager(config, nullptr, failingTar);
        int errors = 0;
        connect(&manager, &UpdateManager::stateChanged, this, [&] { errors += manager.state() == State::Error; });

        manager.checkForUpdates();
        QTRY_COMPARE(manager.state(), State::UpdateAvailable);
        manager.downloadUpdate();
        QTRY_COMPARE(manager.state(), State::Error);
        QTest::qWait(200);
        QCOMPARE(manager.state(), State::Error);
        QCOMPARE(errors, 1);
        QVERIFY2(manager.errorText().startsWith("extraction failed"), qPrintable(manager.errorText()));
    }

    void oversizedManifestIsRejected() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto key = MinisignKeyPair::generate();
        HttpFixture fixture;
        fixture.enqueue({200, QByteArray(128 * 1024, ' '), "application/json"});

        UpdateManager manager(baseConfig(fixture, key, {}, temp.filePath("fallback")));
        manager.checkForUpdates();
        QTRY_COMPARE(manager.state(), State::Error);
        QVERIFY2(manager.errorText().contains("oversized"), qPrintable(manager.errorText()));
        QCOMPARE(fixture.requests().size(), 1);
    }

    void windowsInstallerPipelineVerifiesMzHeaderAndStages() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString root = temp.filePath("install");
        QVERIFY(buildInstallTree(root, "old"));

        const auto key = MinisignKeyPair::generate();
        const QByteArray payload = QByteArrayLiteral("MZ") + QByteArray(2048, 'x');
        const QString name = QStringLiteral("driscord-client-9.9.9-windows-x86_64-setup.exe");
        const auto manifest = QByteArray::fromStdString(test_support::update_manifest("9.9.9",
                                                                                      name.toStdString(),
                                                                                      payload.toStdString(),
                                                                                      "stable",
                                                                                      false,
                                                                                      "windows/amd64",
                                                                                      "driscord-windows-setup"));
        const auto signature = QByteArray::fromStdString(key.sign_content(manifest.toStdString()));

        HttpFixture fixture;
        QVERIFY(fixture.listening());
        fixture.enqueue({200, manifest, "application/json"});
        fixture.enqueue({200, signature, "text/plain"});
        fixture.enqueue({200, payload, "application/octet-stream"});

        auto config = baseConfig(fixture, key, root, temp.filePath("fallback"));
        config.project = "driscord-windows-setup";
        config.compatibility_base_url = fixture.baseUrl().toStdString();
        config.compatibility_project = "driscord";
        config.target = {"windows-amd64", "windows/amd64", "-setup.exe", driscord::update::Artifact::Installer};

        UpdateManager manager(config);
        manager.checkForUpdates();
        QTRY_COMPARE(manager.state(), State::UpdateAvailable);
        QCOMPARE(manager.latestVersion(), QStringLiteral("9.9.9"));

        manager.downloadUpdate();
        QTRY_COMPARE(manager.state(), State::ReadyToApply);
        QVERIFY(manager.canApply());
        QVERIFY(manager.applyHint().isEmpty());
        QVERIFY(QFileInfo(root + '/' + updateDirectory() + "/download/" + name).isFile());
    }

    void windowsInstallerRejectsNonPeBinary() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString root = temp.filePath("install");
        QVERIFY(buildInstallTree(root, "old"));

        const auto key = MinisignKeyPair::generate();
        const QByteArray notExe = QByteArrayLiteral("NOT_A_PE_BINARY");
        const QString name = QStringLiteral("driscord-client-9.9.9-windows-x86_64-setup.exe");
        const auto manifest = QByteArray::fromStdString(test_support::update_manifest("9.9.9",
                                                                                      name.toStdString(),
                                                                                      notExe.toStdString(),
                                                                                      "stable",
                                                                                      false,
                                                                                      "windows/amd64",
                                                                                      "driscord-windows-setup"));
        const auto signature = QByteArray::fromStdString(key.sign_content(manifest.toStdString()));

        HttpFixture fixture;
        QVERIFY(fixture.listening());
        fixture.enqueue({200, manifest, "application/json"});
        fixture.enqueue({200, signature, "text/plain"});
        fixture.enqueue({200, notExe, "application/octet-stream"});

        auto config = baseConfig(fixture, key, root, temp.filePath("fallback"));
        config.project = "driscord-windows-setup";
        config.target = {"windows-amd64", "windows/amd64", "-setup.exe", driscord::update::Artifact::Installer};

        UpdateManager manager(config);
        manager.checkForUpdates();
        QTRY_COMPARE(manager.state(), State::UpdateAvailable);
        manager.downloadUpdate();
        QTRY_COMPARE(manager.state(), State::Error);
        QCOMPARE(manager.errorText(), QStringLiteral("downloaded file is not a Windows installer"));
        QVERIFY(!QFileInfo(root + '/' + updateDirectory() + "/download/" + name).exists());
    }

    void manifestAndSignatureRedirectsAreRejected_data() {
        QTest::addColumn<int>("status");
        QTest::newRow("301 Moved Permanently") << 301;
        QTest::newRow("302 Found") << 302;
        QTest::newRow("307 Temporary Redirect") << 307;
    }

    void manifestAndSignatureRedirectsAreRejected() {
        if (tarPath().isEmpty()) {
            QSKIP("no tar executable on this host");
        }
        QFETCH(int, status);

        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString root = temp.filePath("install");
        QVERIFY(buildInstallTree(root, "old"));

        const auto key = MinisignKeyPair::generate();
        const auto channel = makeChannel(temp.filePath("channel"), key, QStringLiteral("9.9.9"));
        QVERIFY(!channel.archive.isEmpty());

        HttpFixture target;
        QVERIFY(target.listening());
        target.setHandler([channel](const test_support::HttpRequest& request) -> HttpResponse {
            if (request.path == "/stable/linux-amd64/latest.json")
                return {200, channel.manifest, "application/json"};
            if (request.path == "/stable/linux-amd64/latest.json.minisig")
                return {200, channel.signature, "text/plain"};
            if (request.path == "/stable/linux-amd64/9.9.9/" + channel.archiveName.toUtf8())
                return {200, channel.archive, "application/octet-stream"};
            return {404, {}, "text/plain"};
        });

        HttpFixture source;
        QVERIFY(source.listening());
        source.enqueue(redirectResponse(status, target.baseUrl() + QStringLiteral("/stable/linux-amd64/latest.json")));

        UpdateManager manager(baseConfig(source, key, root, temp.filePath("fallback")));
        manager.checkForUpdates();
        QTRY_COMPARE(manager.state(), State::Error);
        QVERIFY2(manager.errorText().contains(QString::number(status)), qPrintable(manager.errorText()));
        QVERIFY(target.requests().isEmpty());
        QCOMPARE(source.requests().size(), 1);
        QCOMPARE(source.requests()[0].path, QByteArrayLiteral("/stable/linux-amd64/latest.json"));
        QVERIFY(manager.latestVersion().isEmpty());

        source.enqueue({200, channel.manifest, "application/json"});
        source.enqueue(
            redirectResponse(status, target.baseUrl() + QStringLiteral("/stable/linux-amd64/latest.json.minisig")));
        manager.checkForUpdates();
        QTRY_COMPARE(manager.state(), State::Error);
        QVERIFY2(manager.errorText().contains(QString::number(status)), qPrintable(manager.errorText()));
        QVERIFY(target.requests().isEmpty());
        QCOMPARE(source.requests().size(), 3);
        QCOMPARE(source.requests()[2].path, QByteArrayLiteral("/stable/linux-amd64/latest.json.minisig"));

        enqueueChannel(source, channel, false);
        manager.checkForUpdates();
        QTRY_COMPARE(manager.state(), State::UpdateAvailable);
        QCOMPARE(manager.latestVersion(), QStringLiteral("9.9.9"));
        QVERIFY(manager.errorText().isEmpty());
        QVERIFY(target.requests().isEmpty());
    }

    void payloadDownloadRedirectsAreRejected_data() {
        QTest::addColumn<int>("status");
        QTest::newRow("301 Moved Permanently") << 301;
        QTest::newRow("302 Found") << 302;
        QTest::newRow("307 Temporary Redirect") << 307;
    }

    void payloadDownloadRedirectsAreRejected() {
        if (tarPath().isEmpty()) {
            QSKIP("no tar executable on this host");
        }
        QFETCH(int, status);

        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString root = temp.filePath("install");
        QVERIFY(buildInstallTree(root, "old"));

        const auto key = MinisignKeyPair::generate();
        const auto channel = makeChannel(temp.filePath("channel"), key, QStringLiteral("9.9.9"));
        QVERIFY(!channel.archive.isEmpty());

        HttpFixture target;
        QVERIFY(target.listening());
        target.setHandler([channel](const test_support::HttpRequest& request) -> HttpResponse {
            if (request.path == "/stable/linux-amd64/9.9.9/" + channel.archiveName.toUtf8())
                return {200, channel.archive, "application/octet-stream"};
            return {404, {}, "text/plain"};
        });

        HttpFixture source;
        QVERIFY(source.listening());
        enqueueChannel(source, channel, false);
        source.enqueue(
            redirectResponse(status,
                             target.baseUrl() + QStringLiteral("/stable/linux-amd64/9.9.9/") + channel.archiveName));

        UpdateManager manager(baseConfig(source, key, root, temp.filePath("fallback")));
        manager.checkForUpdates();
        QTRY_COMPARE(manager.state(), State::UpdateAvailable);

        manager.downloadUpdate();
        QTRY_COMPARE(manager.state(), State::Error);
        QVERIFY2(manager.errorText().contains(QString::number(status)), qPrintable(manager.errorText()));
        QVERIFY(target.requests().isEmpty());
        QCOMPARE(source.requests().size(), 3);
        QVERIFY(!QFileInfo::exists(root + '/' + updateDirectory() + "/download/" + channel.archiveName +
                                   QStringLiteral(".part")));
        QVERIFY(!QFileInfo::exists(root + '/' + updateDirectory() + "/payload/" + clientExecutable()));

        // Redirect failure also releases the install lock so a second manager can recover cleanly.
        {
            HttpFixture peerSource;
            QVERIFY(peerSource.listening());
            enqueueChannel(peerSource, channel);
            UpdateManager peer(baseConfig(peerSource, key, root, temp.filePath("fallback-peer")));
            peer.checkForUpdates();
            QTRY_COMPARE(peer.state(), State::UpdateAvailable);
            peer.downloadUpdate();
            QTRY_COMPARE(peer.state(), State::ReadyToApply);
            QVERIFY(peer.canApply());
        }

        enqueueChannel(source, channel);
        manager.checkForUpdates();
        QTRY_COMPARE(manager.state(), State::UpdateAvailable);
        manager.downloadUpdate();
        QTRY_COMPARE(manager.state(), State::ReadyToApply);
        QVERIFY(manager.canApply());
        QVERIFY(target.requests().isEmpty());
    }

    void compatibilityPolicyRedirectsAreRejected_data() {
        QTest::addColumn<int>("status");
        QTest::newRow("301 Moved Permanently") << 301;
        QTest::newRow("302 Found") << 302;
        QTest::newRow("307 Temporary Redirect") << 307;
    }

    void compatibilityPolicyRedirectsAreRejected() {
        QFETCH(int, status);

        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto key = MinisignKeyPair::generate();
        const auto origin = QStringLiteral("https://redirect-policy.test");
        const auto policy = makeCompatibilityPolicy(key, origin, 1, unixSecondsNow() + 3600, QStringLiteral("2.0.0"));

        HttpFixture target;
        QVERIFY(target.listening());
        target.setHandler([policy](const test_support::HttpRequest& request) -> HttpResponse {
            if (request.path == "/compatibility.json")
                return {200, policy.document, "application/json"};
            if (request.path == "/compatibility.json.minisig")
                return {200, policy.signature, "text/plain"};
            return {404, {}, "text/plain"};
        });

        HttpFixture source;
        QVERIFY(source.listening());
        UpdateManager manager(baseConfig(source, key, {}, temp.filePath("fallback")));
        const auto group = policySettingsGroup(origin);

        source.enqueue(redirectResponse(status, target.baseUrl() + QStringLiteral("/compatibility.json")));
        const auto docRedirect = fetchCompatibilitySync(manager, origin);
        QVERIFY(docRedirect.finished);
        QVERIFY(!docRedirect.minimum.has_value());
        QCOMPARE(source.requests().size(), 1);
        QCOMPARE(source.requests()[0].path, QByteArrayLiteral("/compatibility.json"));
        QVERIFY(target.requests().isEmpty());
        QVERIFY(!QSettings().contains(group + QStringLiteral("/document")));

        source.enqueue({200, policy.document, "application/json"});
        source.enqueue(redirectResponse(status, target.baseUrl() + QStringLiteral("/compatibility.json.minisig")));
        const auto sigRedirect = fetchCompatibilitySync(manager, origin);
        QVERIFY(sigRedirect.finished);
        QVERIFY(!sigRedirect.minimum.has_value());
        QCOMPARE(source.requests().size(), 3);
        QCOMPARE(source.requests()[1].path, QByteArrayLiteral("/compatibility.json"));
        QCOMPARE(source.requests()[2].path, QByteArrayLiteral("/compatibility.json.minisig"));
        QVERIFY(target.requests().isEmpty());
        QVERIFY(!QSettings().contains(group + QStringLiteral("/document")));

        // Subsequent clean fetch succeeds and caches the verified policy without touching target.
        source.enqueue({200, policy.document, "application/json"});
        source.enqueue({200, policy.signature, "text/plain"});
        const auto recovered = fetchCompatibilitySync(manager, origin);
        QVERIFY(recovered.finished);
        QCOMPARE(recovered.minimum, std::optional(QStringLiteral("2.0.0")));
        QCOMPARE(source.requests().size(), 5);
        QVERIFY(target.requests().isEmpty());
        QVERIFY(QSettings().contains(group + QStringLiteral("/document")));
    }

    void compatibilityPolicyCacheEnforcesOriginExpiryAndMonotonicRevision() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto key = MinisignKeyPair::generate();
        const auto originA = QStringLiteral("https://origin-a.test");
        const auto originB = QStringLiteral("https://origin-b.test");
        const auto originC = QStringLiteral("https://origin-c.test");
        const auto now = unixSecondsNow();

        const auto rev10A = makeCompatibilityPolicy(key, originA, 10, now + 3600, QStringLiteral("2.0.0"));
        const auto rev9A = makeCompatibilityPolicy(key, originA, 9, now + 3600, QStringLiteral("1.0.0"));
        const auto rev10SameA = makeCompatibilityPolicy(key, originA, 10, now + 7200, QString{});
        const auto rev11A = makeCompatibilityPolicy(key, originA, 11, now + 3600, QStringLiteral("3.0.0"));
        const auto rev12WithdrawA = makeCompatibilityPolicy(key, originA, 12, now + 3600, QString{});
        const auto expiredC = makeCompatibilityPolicy(key, originC, 5, now - 60, QStringLiteral("9.0.0"));
        const auto freshRev1C = makeCompatibilityPolicy(key, originC, 1, now + 3600, QStringLiteral("2.5.0"));

        HttpFixture fixture;
        QVERIFY(fixture.listening());

        // Fetch and cache revision 10 for origin A.
        fixture.enqueue({200, rev10A.document, "application/json"});
        fixture.enqueue({200, rev10A.signature, "text/plain"});
        {
            UpdateManager manager(baseConfig(fixture, key, {}, temp.filePath("fallback")));
            const auto fetched = fetchCompatibilitySync(manager, originA);
            QVERIFY(fetched.finished);
            QCOMPARE(fetched.minimum, std::optional(QStringLiteral("2.0.0")));
        }

        // Fresh instance uses cached policy for origin A when offline, and never applies it to origin B.
        fixture.enqueue({503, {}, "text/plain"});
        fixture.enqueue({503, {}, "text/plain"});
        {
            UpdateManager manager(baseConfig(fixture, key, {}, temp.filePath("fallback")));
            const auto cachedA = fetchCompatibilitySync(manager, originA);
            QVERIFY(cachedA.finished);
            QCOMPARE(cachedA.minimum, std::optional(QStringLiteral("2.0.0")));

            const auto uncachedB = fetchCompatibilitySync(manager, originB);
            QVERIFY(uncachedB.finished);
            QVERIFY(!uncachedB.minimum.has_value());
        }

        // Cross-origin policy served for origin B or copied into origin B's cache slot is rejected.
        fixture.enqueue({200, rev10A.document, "application/json"});
        fixture.enqueue({200, rev10A.signature, "text/plain"});
        {
            QSettings settings;
            const auto groupB = policySettingsGroup(originB);
            settings.setValue(groupB + QStringLiteral("/document"), rev10A.document);
            settings.setValue(groupB + QStringLiteral("/signature"), rev10A.signature);

            UpdateManager manager(baseConfig(fixture, key, {}, temp.filePath("fallback")));
            const auto crossOrigin = fetchCompatibilitySync(manager, originB);
            QVERIFY(crossOrigin.finished);
            QVERIFY(!crossOrigin.minimum.has_value());
        }

        // Lower revision (9) and equal revision (10) cannot downgrade cached revision 10.
        fixture.enqueue({200, rev9A.document, "application/json"});
        fixture.enqueue({200, rev9A.signature, "text/plain"});
        fixture.enqueue({200, rev10SameA.document, "application/json"});
        fixture.enqueue({200, rev10SameA.signature, "text/plain"});
        fixture.enqueue({200, rev11A.document, "application/json"});
        fixture.enqueue({200, rev11A.signature, "text/plain"});
        fixture.enqueue({503, {}, "text/plain"});
        fixture.enqueue({200, rev12WithdrawA.document, "application/json"});
        fixture.enqueue({200, rev12WithdrawA.signature, "text/plain"});
        {
            UpdateManager manager(baseConfig(fixture, key, {}, temp.filePath("fallback")));
            const auto lower = fetchCompatibilitySync(manager, originA);
            QVERIFY(lower.finished);
            QCOMPARE(lower.minimum, std::optional(QStringLiteral("2.0.0")));

            const auto equal = fetchCompatibilitySync(manager, originA);
            QVERIFY(equal.finished);
            QCOMPARE(equal.minimum, std::optional(QStringLiteral("2.0.0")));

            const auto higher = fetchCompatibilitySync(manager, originA);
            QVERIFY(higher.finished);
            QCOMPARE(higher.minimum, std::optional(QStringLiteral("3.0.0")));

            const auto cachedHigher = fetchCompatibilitySync(manager, originA);
            QVERIFY(cachedHigher.finished);
            QCOMPARE(cachedHigher.minimum, std::optional(QStringLiteral("3.0.0")));

            const auto withdrawn = fetchCompatibilitySync(manager, originA);
            QVERIFY(withdrawn.finished);
            QCOMPARE(withdrawn.minimum, std::optional(QString{}));
        }

        // Expired policy is rejected both from network and from cache, allowing a fresh lower revision.
        fixture.enqueue({200, expiredC.document, "application/json"});
        fixture.enqueue({200, expiredC.signature, "text/plain"});
        fixture.enqueue({503, {}, "text/plain"});
        fixture.enqueue({200, freshRev1C.document, "application/json"});
        fixture.enqueue({200, freshRev1C.signature, "text/plain"});
        {
            UpdateManager manager(baseConfig(fixture, key, {}, temp.filePath("fallback")));
            const auto fromNetwork = fetchCompatibilitySync(manager, originC);
            QVERIFY(fromNetwork.finished);
            QVERIFY(!fromNetwork.minimum.has_value());

            QSettings settings;
            const auto groupC = policySettingsGroup(originC);
            settings.setValue(groupC + QStringLiteral("/document"), expiredC.document);
            settings.setValue(groupC + QStringLiteral("/signature"), expiredC.signature);

            const auto fromExpiredCache = fetchCompatibilitySync(manager, originC);
            QVERIFY(fromExpiredCache.finished);
            QVERIFY(!fromExpiredCache.minimum.has_value());

            const auto replaced = fetchCompatibilitySync(manager, originC);
            QVERIFY(replaced.finished);
            QCOMPARE(replaced.minimum, std::optional(QStringLiteral("2.5.0")));
        }
    }

    void requiredUpdateApplyEmitsAboutToRestartOnce() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto key = MinisignKeyPair::generate();
        const auto channel = makeSingleFileChannel(key, QStringLiteral("9.9.9"), fakeAppImageBytes());

#ifndef Q_OS_WIN
        // Path 4: Windows installer apply branch (ports_.run_installer) emits aboutToRestart() once.
        {
            const QString root = temp.filePath("win-install");
            QVERIFY(buildInstallTree(root, "old"));
            const QByteArray payload = QByteArrayLiteral("MZ") + QByteArray(2048, 'x');
            const QString name = QStringLiteral("driscord-client-9.9.9-windows-x86_64-setup.exe");
            const auto manifest = QByteArray::fromStdString(test_support::update_manifest("9.9.9",
                                                                                          name.toStdString(),
                                                                                          payload.toStdString(),
                                                                                          "stable",
                                                                                          false,
                                                                                          "windows/amd64",
                                                                                          "driscord-windows-setup"));
            const auto signature = QByteArray::fromStdString(key.sign_content(manifest.toStdString()));

            HttpFixture fixture;
            QVERIFY(fixture.listening());
            fixture.enqueue({200, manifest, "application/json"});
            fixture.enqueue({200, signature, "text/plain"});
            fixture.enqueue({200, payload, "application/octet-stream"});

            auto config = baseConfig(fixture, key, root, temp.filePath("fallback-win"));
            config.project = "driscord-windows-setup";
            config.target = {"windows-amd64", "windows/amd64", "-setup.exe", driscord::update::Artifact::Installer};

            UpdateManager manager(config);
            manager.setMinimumVersion(QStringLiteral("9.9.9"));
            QSignalSpy restarting(&manager, &UpdateManager::aboutToRestart);
            manager.startRequiredUpdate();
            QTRY_COMPARE(restarting.count(), 1);
            QTRY_COMPARE(manager.state(), State::Error);
            QCOMPARE(manager.errorText(), QStringLiteral("Windows installer updates require Windows"));
            QCOMPARE(restarting.count(), 1);
        }
#endif

#ifdef Q_OS_MACOS
        QSKIP("macOS restart invokes /usr/bin/open and cannot be failed via relaunch_path");
#endif

        const auto makeAppImageNonLaunchingConfig =
            [&](const HttpFixture& fixture, const QString& image, const QString& fallback) {
                auto config = appImageConfig(fixture, key, image, fallback);
                config.layout.relaunch_path = toFilesystemPath(temp.filePath("missing-dir/driscord_client"));
                return config;
            };

        // Path 1: startRequiredUpdate() on an already staged build calls UpdateService::apply() directly.
        {
            const QString image = temp.filePath("staged/Driscord.AppImage");
            QVERIFY(writeFile(image, "old image"));
            HttpFixture fixture;
            QVERIFY(fixture.listening());
            enqueueChannel(fixture, channel);

            UpdateManager manager(makeAppImageNonLaunchingConfig(fixture, image, temp.filePath("fallback-staged")));
            manager.checkForUpdates();
            QTRY_COMPARE(manager.state(), State::UpdateAvailable);
            manager.downloadUpdate();
            QTRY_COMPARE(manager.state(), State::ReadyToApply);
            QVERIFY(manager.canApply());

            manager.setMinimumVersion(QStringLiteral("9.9.9"));
            QVERIFY(manager.updateRequired());
            QSignalSpy restarting(&manager, &UpdateManager::aboutToRestart);
            manager.startRequiredUpdate();
            QCOMPARE(restarting.count(), 1);
            QTRY_COMPARE(manager.state(), State::Error);
            QVERIFY2(manager.errorText().contains(QStringLiteral("could not be started")),
                     qPrintable(manager.errorText()));
            QCOMPARE(restarting.count(), 1);
        }

        // Path 2: startRequiredUpdate() from Idle downloads, verifies, and auto-applies while emitting once.
        {
            const QString image = temp.filePath("auto/Driscord.AppImage");
            QVERIFY(writeFile(image, "old image"));
            HttpFixture fixture;
            QVERIFY(fixture.listening());
            enqueueChannel(fixture, channel);

            UpdateManager manager(makeAppImageNonLaunchingConfig(fixture, image, temp.filePath("fallback-auto")));
            manager.setMinimumVersion(QStringLiteral("9.9.9"));
            QVERIFY(manager.updateRequired());
            QSignalSpy restarting(&manager, &UpdateManager::aboutToRestart);
            manager.startRequiredUpdate();
            QTRY_COMPARE(restarting.count(), 1);
            QTRY_COMPARE(manager.state(), State::Error);
            QVERIFY2(manager.errorText().contains(QStringLiteral("could not be started")),
                     qPrintable(manager.errorText()));
            QCOMPARE(restarting.count(), 1);
        }

        // Path 3: Rollback::Restored retry through Timer::Apply must not emit aboutToRestart() a second time.
        {
            const QString image = temp.filePath("retry/Driscord.AppImage");
            QVERIFY(writeFile(image, "old image"));
            HttpFixture fixture;
            QVERIFY(fixture.listening());
            enqueueChannel(fixture, channel);

            UpdateManager manager(makeAppImageNonLaunchingConfig(fixture, image, temp.filePath("fallback-retry")));
            manager.checkForUpdates();
            QTRY_COMPARE(manager.state(), State::UpdateAvailable);
            manager.downloadUpdate();
            QTRY_COMPARE(manager.state(), State::ReadyToApply);
            QVERIFY(manager.canApply());

            // Removing the target image makes attempt 1 return Rollback::Restored and arm Timer::Apply (500 ms).
            QVERIFY(QFile::remove(image));
            QSignalSpy restarting(&manager, &UpdateManager::aboutToRestart);
            manager.setMinimumVersion(QStringLiteral("9.9.9"));
            manager.startRequiredUpdate();
            QCOMPARE(restarting.count(), 1);
            QCOMPARE(manager.state(), State::Applying);

            // Drain attempt 1 so it fails with Rollback::Restored and arms Timer::Apply, then restore the image.
            drainEvents();
            QCOMPARE(manager.state(), State::Applying);
            QCOMPARE(restarting.count(), 1);
            QVERIFY(writeFile(image, "old image"));

            // Attempt 2 succeeds at swapping and enters restart without re-emitting aboutToRestart().
            QTRY_COMPARE(manager.state(), State::Error);
            QVERIFY2(manager.errorText().contains(QStringLiteral("could not be started")),
                     qPrintable(manager.errorText()));
            QCOMPARE(restarting.count(), 1);
        }
    }

    void relinquishedLockPreventsDiscardingAnotherManagersStagedUpdate() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString image = temp.filePath("shared/Driscord.AppImage");
        QVERIFY(writeFile(image, "old image"));

        const auto key = MinisignKeyPair::generate();
        TestChannel beta = makeSingleFileChannel(key, QStringLiteral("1.2.0-rc.1"), fakeAppImageBytes());
        signChannel(beta, key, QStringLiteral("1.2.0-rc.1"), QStringLiteral("beta"));
        const auto stable = makeSingleFileChannel(key, QStringLiteral("1.1.0"), fakeAppImageBytes());

        const auto serve = [beta, stable](const test_support::HttpRequest& request) -> HttpResponse {
            if (request.path == "/stable/linux-amd64/latest.json")
                return {200, stable.manifest, "application/json"};
            if (request.path == "/stable/linux-amd64/latest.json.minisig")
                return {200, stable.signature, "text/plain"};
            if (request.path == "/beta/linux-amd64/latest.json")
                return {200, beta.manifest, "application/json"};
            if (request.path == "/beta/linux-amd64/latest.json.minisig")
                return {200, beta.signature, "text/plain"};
            if (request.path == "/beta/linux-amd64/1.2.0-rc.1/" + beta.archiveName.toUtf8())
                return {200, beta.archive, "application/octet-stream"};
            return {404, {}, "text/plain"};
        };

        HttpFixture fixtureA;
        HttpFixture fixtureB;
        QVERIFY(fixtureA.listening());
        QVERIFY(fixtureB.listening());
        fixtureA.setHandler(serve);
        fixtureB.setHandler(serve);

        // Manager A stages the beta AppImage, then has its staged offer invalidated, relinquishing the lock.
        QSettings().setValue("updates/track", QStringLiteral("beta"));
        UpdateManager managerA(appImageConfig(fixtureA, key, image, temp.filePath("fallback-a")));
        managerA.checkForUpdates();
        QTRY_COMPARE(managerA.state(), State::UpdateAvailable);
        QCOMPARE(managerA.latestVersion(), QStringLiteral("1.2.0-rc.1"));
        managerA.downloadUpdate();
        QTRY_COMPARE(managerA.state(), State::ReadyToApply);
        QVERIFY(managerA.canApply());

        managerA.setMinimumVersion(QStringLiteral("2.0.0"));
        QCOMPARE(managerA.state(), State::Error);

        // Manager B acquires the lock and stages the same beta AppImage in the shared install directory.
        UpdateManager managerB(appImageConfig(fixtureB, key, image, temp.filePath("fallback-b")));
        managerB.checkForUpdates();
        QTRY_COMPARE(managerB.state(), State::UpdateAvailable);
        QCOMPARE(managerB.latestVersion(), QStringLiteral("1.2.0-rc.1"));
        managerB.downloadUpdate();
        QTRY_COMPARE(managerB.state(), State::ReadyToApply);
        QVERIFY(managerB.canApply());

        const QString stagedPath = temp.filePath("shared/" + updateDirectory() + "/download/" + beta.archiveName);
        QVERIFY(QFileInfo::exists(stagedPath));

        // Manager A switching to stable calls discard_offer(), which must not remove Manager B's staged file.
        managerA.setTrack(QStringLiteral("stable"));
        QTRY_COMPARE(managerA.state(), State::Error);
        QVERIFY(QFileInfo::exists(stagedPath));
        QFile stagedFile(stagedPath);
        QVERIFY(stagedFile.open(QIODevice::ReadOnly));
        QCOMPARE(stagedFile.readAll(), beta.archive);
        QCOMPARE(managerB.state(), State::ReadyToApply);
        QVERIFY(managerB.canApply());

#ifndef Q_OS_WIN
        // Same ownership invariant when an unwritable install dir forces both managers onto a shared fallback dir.
        {
            const QString roDir = temp.filePath("readonly-shared");
            const QString roImage = roDir + QStringLiteral("/Driscord.AppImage");
            const QString sharedFallback = temp.filePath("shared-fallback");
            QVERIFY(writeFile(roImage, "old image"));
            QVERIFY(QFile::setPermissions(roDir, QFileDevice::ReadOwner | QFileDevice::ExeOwner));
            const auto restorePerms = qScopeGuard([&roDir] {
                QFile::setPermissions(roDir, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
            });
            if (!driscord::update::can_write_in(toFilesystemPath(roDir))) {
                QSettings().setValue("updates/track", QStringLiteral("beta"));
                UpdateManager fallbackA(appImageConfig(fixtureA, key, roImage, sharedFallback));
                fallbackA.checkForUpdates();
                QTRY_COMPARE(fallbackA.state(), State::UpdateAvailable);
                fallbackA.downloadUpdate();
                QTRY_COMPARE(fallbackA.state(), State::ReadyToApply);
                QVERIFY(!fallbackA.canApply());

                fallbackA.setMinimumVersion(QStringLiteral("2.0.0"));
                QCOMPARE(fallbackA.state(), State::Error);

                UpdateManager fallbackB(appImageConfig(fixtureB, key, roImage, sharedFallback));
                fallbackB.checkForUpdates();
                QTRY_COMPARE(fallbackB.state(), State::UpdateAvailable);
                fallbackB.downloadUpdate();
                QTRY_COMPARE(fallbackB.state(), State::ReadyToApply);
                QVERIFY(!fallbackB.canApply());

                const QString fallbackStaged = sharedFallback + QStringLiteral("/download/") + beta.archiveName;
                QVERIFY(QFileInfo::exists(fallbackStaged));

                fallbackA.setTrack(QStringLiteral("stable"));
                QTRY_COMPARE(fallbackA.state(), State::Error);
                QVERIFY(QFileInfo::exists(fallbackStaged));
                QFile fallbackFile(fallbackStaged);
                QVERIFY(fallbackFile.open(QIODevice::ReadOnly));
                QCOMPARE(fallbackFile.readAll(), beta.archive);
                QCOMPARE(fallbackB.state(), State::ReadyToApply);
            }
        }
#endif
    }

    void callBetweenStagingAndInstallerLaunchDefersOptionalBeta() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto root = temp.filePath("install");
        QVERIFY(buildInstallTree(root, "old"));
        HttpFixture fixture;
        QVERIFY(fixture.listening());
        const auto key = MinisignKeyPair::generate();
        const auto payload = QByteArrayLiteral("MZ") + QByteArray(2048, 'x');
        const auto release = [&](const std::string& version, const std::string& channel) {
            const auto manifest =
                test_support::update_manifest(version,
                                              "driscord-client-" + version + "-windows-x86_64-setup.exe",
                                              payload.toStdString(),
                                              channel,
                                              false,
                                              "windows/amd64",
                                              "driscord-windows-setup");
            fixture.enqueue({200, QByteArray::fromStdString(manifest), "application/json"});
            fixture.enqueue({200, QByteArray::fromStdString(key.sign_content(manifest)), "text/plain"});
        };
        release("0.1.50", "stable");
        release("0.1.51-rc.5", "beta");
        fixture.enqueue({200, payload, "application/octet-stream"});
        auto config = baseConfig(fixture, key, root, temp.filePath("fallback"));
        config.project = "driscord-windows-setup";
        config.target = {"windows-amd64", "windows/amd64", "-setup.exe", driscord::update::Artifact::Installer};
        config.current_version = config.current_display = "0.1.51-rc.4";
        config.automatic_checks = true;
        UpdateManager manager(config);
        manager.setMinimumVersion(QStringLiteral("0.1.50"));
        QSignalSpy restarting(&manager, &UpdateManager::aboutToRestart);
        bool joined = false;
        connect(&manager, &UpdateManager::stateChanged, &manager, [&] {
            if (manager.state() == State::Applying && !joined) {
                joined = true;
                manager.deferUntilRestart();
            }
        });
        manager.beginStartup();
        QTRY_VERIFY(joined);
        drainEvents();
        QCOMPARE(restarting.count(), 0);
        QCOMPARE(manager.state(), State::ReadyToApply);
        QCOMPARE(manager.latestVersion(), QStringLiteral("0.1.51-rc.5"));
        QVERIFY(!manager.startupPending());
        QVERIFY(manager.noticeVisible());
        QVERIFY(manager.installOnRestart());
        QVERIFY(manager.canApply());
    }

    void callDeferralPreventsAutoRestartAndStaysReadyForExplicitApply() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString image = temp.filePath("call/Driscord.AppImage");
        QVERIFY(writeFile(image, "old image"));

        const auto key = MinisignKeyPair::generate();
        const auto channel = makeSingleFileChannel(key, QStringLiteral("9.9.9"), fakeAppImageBytes());

        HttpFixture fixture;
        QVERIFY(fixture.listening());
        enqueueChannel(fixture, channel, false);
        fixture.enqueue({.status = 200, .body = {}, .contentType = "application/octet-stream", .hold = true});

        auto config = appImageConfig(fixture, key, image, temp.filePath("fallback"));
        config.layout.relaunch_path = toFilesystemPath(temp.filePath("missing-dir/driscord_client"));
        config.automatic_checks = true;
        UpdateManager manager(config);
        manager.setAutomaticUpdates(true);
        QSignalSpy restarting(&manager, &UpdateManager::aboutToRestart);

        // Wait until the queued payload download request reaches the server before deferring.
        manager.beginStartup();
        QTRY_COMPARE(manager.state(), State::Downloading);
        QTRY_COMPARE(fixture.requests().size(), 3);
        QCOMPARE(fixture.requests()[2].path, "/stable/linux-amd64/9.9.9/" + channel.archiveName.toUtf8());

        // Deferral cancels the automatic download and releases the install lock.
        manager.deferUntilRestart();
        QCOMPARE(manager.state(), State::UpdateAvailable);
        QVERIFY(!manager.startupPending());
        QVERIFY(manager.noticeVisible());
        QVERIFY(manager.installOnRestart());
        QCOMPARE(restarting.count(), 0);

        // Staging the update manually while deferred leaves it ready without restarting.
        fixture.enqueue({200, channel.archive, "application/octet-stream"});
        manager.downloadUpdate();
        QTRY_COMPARE(manager.state(), State::ReadyToApply);
        QVERIFY(manager.canApply());
        QVERIFY(manager.noticeVisible());
        QVERIFY(manager.installOnRestart());
        QCOMPARE(restarting.count(), 0);

        // Subsequent startup triggers in the same process never auto-restart after deferral.
        manager.beginStartup();
        drainEvents();
        QCOMPARE(manager.state(), State::ReadyToApply);
        QVERIFY(manager.canApply());
        QCOMPARE(restarting.count(), 0);

        // Explicit user apply still works on the staged build.
#ifndef Q_OS_MACOS
        manager.applyAndRestart();
        QCOMPARE(restarting.count(), 1);
        QTRY_COMPARE(manager.state(), State::Error);
        QVERIFY2(manager.errorText().contains(QStringLiteral("could not be started")), qPrintable(manager.errorText()));
        QCOMPARE(restarting.count(), 1);
#endif
    }

    void cancelAndRestartDownloadDoesNotUnlinkNewPartFile() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString image = temp.filePath("restart/Driscord.AppImage");
        QVERIFY(writeFile(image, "old image"));

        const auto key = MinisignKeyPair::generate();
        QByteArray payload = fakeAppImageBytes();
        payload.append(256 * 1024, 'z');
        const auto channel = makeSingleFileChannel(key, QStringLiteral("9.9.9"), payload);

        for (int iteration = 0; iteration < 3; ++iteration) {
            QSettings().clear();
            HttpFixture fixture;
            QVERIFY(fixture.listening());
            enqueueChannel(fixture, channel, false);
            fixture.enqueue({
                .status = 200,
                .body = channel.archive.left(64 * 1024),
                .contentType = "application/octet-stream",
                .unsentTail = 1,
                .headers = {{"Content-Length", QByteArray::number(channel.archive.size())}},
            });

            auto config =
                appImageConfig(fixture, key, image, temp.filePath(QStringLiteral("fallback-%1").arg(iteration)));
            config.automatic_checks = true;
            UpdateManager manager(config);
            manager.setAutomaticUpdates(true);

            manager.beginStartup();
            QTRY_COMPARE(manager.state(), State::Downloading);
            QTRY_VERIFY(manager.downloadProgress() > 0.0);

            fixture.enqueue({200, channel.archive, "application/octet-stream"});
            manager.deferUntilRestart();
            QCOMPARE(manager.state(), State::UpdateAvailable);
            manager.downloadUpdate();
            QTRY_COMPARE(manager.state(), State::ReadyToApply);
            QVERIFY(manager.canApply());

            const QString downloaded =
                temp.filePath("restart/" + updateDirectory() + "/download/" + channel.archiveName);
            QFile staged(downloaded);
            QVERIFY(staged.open(QIODevice::ReadOnly));
            QCOMPARE(staged.readAll(), channel.archive);
        }
    }

    void largeDownloadStreamsAcrossBackpressureWatermark() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString image = temp.filePath("large/Driscord.AppImage");
        QVERIFY(writeFile(image, "old image"));

        const auto key = MinisignKeyPair::generate();
        QByteArray payload = fakeAppImageBytes();
        payload.append(5 * 1024 * 1024, 'b');
        const auto channel = makeSingleFileChannel(key, QStringLiteral("9.9.9"), payload);

        HttpFixture fixture;
        QVERIFY(fixture.listening());
        enqueueChannel(fixture, channel);

        UpdateManager manager(appImageConfig(fixture, key, image, temp.filePath("fallback-large")));
        manager.checkForUpdates();
        QTRY_COMPARE(manager.state(), State::UpdateAvailable);
        manager.downloadUpdate();
        QTRY_COMPARE_WITH_TIMEOUT(manager.state(), State::ReadyToApply, 15000);
        QVERIFY(manager.canApply());

        const QString downloaded = temp.filePath("large/" + updateDirectory() + "/download/" + channel.archiveName);
        QFile staged(downloaded);
        QVERIFY(staged.open(QIODevice::ReadOnly));
        QCOMPARE(staged.readAll(), channel.archive);
    }
};

QTEST_GUILESS_MAIN(TestUpdateManager)
#include "test_update_manager.moc"
