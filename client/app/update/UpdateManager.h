#pragma once
#include "app/QmlEnums.h"
#include "update/policy.hpp"
#include <QtQml/qqmlregistration.h>

#include <QNetworkAccessManager>
#include <QObject>
#include <QString>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>

class QNetworkReply;
class QProcess;
class QLockFile;

class UpdateManager : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(UpdateManager)
    QML_UNCREATABLE("Owned by Application")
    Q_PROPERTY(QmlUpdateState::Value state READ state NOTIFY stateChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    Q_PROPERTY(QString currentVersion READ currentVersion CONSTANT)
    Q_PROPERTY(QString latestVersion READ latestVersion NOTIFY stateChanged)
    Q_PROPERTY(QString latestNotes READ latestNotes NOTIFY stateChanged)
    Q_PROPERTY(QString notesVersion READ notesVersion NOTIFY stateChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY stateChanged)
    Q_PROPERTY(double downloadProgress READ downloadProgress NOTIFY downloadProgressChanged)
    Q_PROPERTY(bool canApply READ canApply NOTIFY stateChanged)
    Q_PROPERTY(QString applyHint READ applyHint NOTIFY stateChanged)
    Q_PROPERTY(bool noticeVisible READ noticeVisible NOTIFY noticeVisibleChanged)
    Q_PROPERTY(bool installOnRestart READ installOnRestart NOTIFY noticeVisibleChanged)
    Q_PROPERTY(QString track READ track WRITE setTrack NOTIFY trackChanged)
    Q_PROPERTY(QVariantList releases READ releases NOTIFY releasesChanged)
    Q_PROPERTY(QVariantList releaseNotes READ releaseNotes NOTIFY releaseNotesChanged)
    Q_PROPERTY(bool automaticUpdates READ automaticUpdates WRITE setAutomaticUpdates NOTIFY startupStateChanged)
    Q_PROPERTY(bool startupPending READ startupPending NOTIFY startupStateChanged)
    Q_PROPERTY(bool updateRequired READ updateRequired NOTIFY startupStateChanged)
    Q_PROPERTY(QString minimumVersion READ minimumVersion NOTIFY startupStateChanged)
    Q_PROPERTY(QUrl manualUpdateUrl READ manualUpdateUrl NOTIFY stateChanged)
    Q_PROPERTY(QUrl downloadedUpdateDirectory READ downloadedUpdateDirectory NOTIFY stateChanged)
    Q_PROPERTY(QString installedUpdateVersion READ installedUpdateVersion NOTIFY startupStateChanged)
    Q_PROPERTY(QString rolledBackVersion READ rolledBackVersion CONSTANT)
public:
    using CompatibilityReady = std::function<void(std::optional<QString>)>;

    explicit UpdateManager(driscord::update::UpdateService::Config config,
                           QObject* parent = nullptr,
                           QString tarProgram = {},
                           QUrl apiOrigin = {});
    ~UpdateManager() override;

    void startBackgroundTasks();
    void beginStartup();
    void deferUntilRestart();
    void setCompatibilityPending(bool pending);
    void setMinimumVersion(const QString& version);
    void fetchCompatibility(const QString& apiOrigin, CompatibilityReady ready);
    void acknowledgeStartupUpdate();
    static bool returnToPrevious(const driscord::update::InstallLayout& layout, std::string_view failedVersion);

    QmlUpdateState::Value state() const;
    bool busy() const;
    QString currentVersion() const;
    QString latestVersion() const;
    QString latestNotes() const;
    QString notesVersion() const;
    QString errorText() const;
    double downloadProgress() const;
    bool canApply() const;
    QString applyHint() const;
    bool noticeVisible() const;
    bool installOnRestart() const;
    QString track() const;
    void setTrack(const QString& track);
    QVariantList releases() const;
    QVariantList releaseNotes() const;
    bool automaticUpdates() const;
    void setAutomaticUpdates(bool enabled);
    bool startupPending() const;
    bool updateRequired() const;
    QString minimumVersion() const;
    QUrl manualUpdateUrl() const;
    QUrl downloadedUpdateDirectory() const;
    QString installedUpdateVersion() const;
    QString rolledBackVersion() const;

    Q_INVOKABLE void checkForUpdates();
    Q_INVOKABLE void loadReleases();
    Q_INVOKABLE void showReleaseNotes(const QString& version, const QString& channel);
    Q_INVOKABLE void installVersion(const QString& version, const QString& channel);
    void checkInBackground();
    Q_INVOKABLE void downloadUpdate();
    Q_INVOKABLE void applyAndRestart();
    Q_INVOKABLE void dismissNotice();
    Q_INVOKABLE void startRequiredUpdate();
    Q_INVOKABLE void continueStartup();
    Q_INVOKABLE void retryStartup();

signals:
    void stateChanged();
    void downloadProgressChanged();
    void noticeVisibleChanged();
    void trackChanged();
    void releasesChanged();
    void releaseNotesChanged();
    void aboutToRestart();
    void startupStateChanged();
    void startupRetryRequested();

private:
#ifdef Q_OS_WASM
    QString m_currentVersion;
    std::string m_versionCore;
    QString m_track;
    QString m_minimumVersion;
    QUrl m_apiOrigin;
    bool m_compatibilityPending = false;
    bool m_updateRequired = false;
#else
    using Service = driscord::update::UpdateService;

    struct Alarm {
        QTimer timer;
        std::uint64_t serial = 0;
    };
    struct Transfer;

    Service::Ports ports();
    void fetch(std::uint64_t id, const std::string& url, std::size_t maxBytes);
    void fetchCompatibilityFile(const QUrl& url, qint64 maxBytes, std::function<void(Service::Fetched)> ready);
    void download(std::uint64_t request, const std::string& url, const std::filesystem::path& part, std::int64_t size);
    void transferData(QNetworkReply* reply);
    void transferFinished(QNetworkReply* reply);
    void cancel(std::uint64_t request);
    void stageImage(std::uint64_t request, const std::filesystem::path& part, const std::filesystem::path& image);
    void
    stageInstaller(std::uint64_t request, const std::filesystem::path& part, const std::filesystem::path& installer);
    void runInstaller(const std::filesystem::path& installer, const std::filesystem::path& installDir);
    void queueApply(std::function<void()> install);
    void extract(std::uint64_t request,
                 const std::filesystem::path& part,
                 const std::filesystem::path& archive,
                 const std::filesystem::path& payload);
    void extractionFailed(QProcess* process, std::uint64_t request);
    void restart(const std::filesystem::path& program, const std::filesystem::path& workingDir);
    void wake(Service::Timer timer, std::uint64_t serial, Service::Clock::time_point at);
    void publish(const driscord::update::UpdateView& view);
    void publishProgress(double progress);
    Alarm& alarm(Service::Timer timer);

    QString m_tarProgram;
    const QString m_updateBaseUrl;
    const QUrl m_manualDownloadFallback;
    const std::string m_updateProject;
    const std::vector<driscord::update::minisign::PublicKey> m_updateKeys;
    const std::filesystem::path m_installRoot;
    const QString m_rolledBackVersion;
    QString m_installedUpdateVersion;
    bool m_compatibilityPending = false;
    bool m_deferOptionalStartup = false;
    Service m_service;
    driscord::update::UpdateView m_view;
    QVariantList m_releases;
    QVariantList m_releaseNotes;
    QNetworkAccessManager m_nam;
    std::array<Alarm, Service::kTimers> m_alarms;
    std::unique_ptr<QLockFile> m_updateLock;
    QThreadPool m_ioPool;
    std::optional<std::uint64_t> m_queuedDownload;
    std::unique_ptr<Transfer> m_transfer;
#endif
};
