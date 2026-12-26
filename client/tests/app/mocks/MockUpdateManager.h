#pragma once

#include "mocks/MockProperty.h"

#include <QObject>
#include <QString>
#include <QUrl>
#include <QVariantList>

class MockUpdateManager final : public QObject {
    Q_OBJECT
    Q_PROPERTY(int state READ state WRITE setState NOTIFY stateChanged)
    Q_PROPERTY(bool busy READ busy WRITE setBusy NOTIFY stateChanged)
    Q_PROPERTY(QString currentVersion READ currentVersion CONSTANT)
    Q_PROPERTY(QString latestVersion READ latestVersion WRITE setLatestVersion NOTIFY stateChanged)
    Q_PROPERTY(QString notesVersion READ notesVersion WRITE setNotesVersion NOTIFY stateChanged)
    Q_PROPERTY(QString latestNotes READ latestNotes WRITE setLatestNotes NOTIFY stateChanged)
    Q_PROPERTY(QString errorText READ errorText CONSTANT)
    Q_PROPERTY(double downloadProgress READ downloadProgress WRITE setDownloadProgress NOTIFY stateChanged)
    Q_PROPERTY(bool canApply READ canApply WRITE setCanApply NOTIFY stateChanged)
    Q_PROPERTY(QString applyHint READ applyHint CONSTANT)
    Q_PROPERTY(bool noticeVisible READ noticeVisible WRITE setNoticeVisible NOTIFY stateChanged)
    Q_PROPERTY(bool installOnRestart READ installOnRestart WRITE setInstallOnRestart NOTIFY stateChanged)
    Q_PROPERTY(bool automaticUpdates READ automaticUpdates WRITE setAutomaticUpdates NOTIFY stateChanged)
    Q_PROPERTY(bool startupPending READ startupPending WRITE setStartupPending NOTIFY stateChanged)
    Q_PROPERTY(bool updateRequired READ updateRequired WRITE setUpdateRequired NOTIFY stateChanged)
    Q_PROPERTY(QString minimumVersion READ minimumVersion WRITE setMinimumVersion NOTIFY stateChanged)
    Q_PROPERTY(QUrl manualUpdateUrl READ manualUpdateUrl WRITE setManualUpdateUrl NOTIFY stateChanged)
    Q_PROPERTY(QUrl downloadedUpdateDirectory READ downloadedUpdateDirectory WRITE setDownloadedUpdateDirectory NOTIFY
                   stateChanged)
    Q_PROPERTY(
        QString installedUpdateVersion READ installedUpdateVersion WRITE setInstalledUpdateVersion NOTIFY stateChanged)
    Q_PROPERTY(QString rolledBackVersion READ rolledBackVersion WRITE setRolledBackVersion NOTIFY stateChanged)
    Q_PROPERTY(QString track READ track WRITE setTrack NOTIFY stateChanged)
    Q_PROPERTY(QVariantList releases READ releases WRITE setReleases NOTIFY releasesChanged)
    Q_PROPERTY(QVariantList releaseNotes READ releaseNotes WRITE setReleaseNotes NOTIFY releaseNotesChanged)
    Q_PROPERTY(QString lastInstalled READ lastInstalled NOTIFY stateChanged)
    Q_PROPERTY(QString lastNotesRequested READ lastNotesRequested NOTIFY notesRequested)
    Q_PROPERTY(int checkCount READ checkCount NOTIFY requestsChanged)
    Q_PROPERTY(int loadReleasesCount READ loadReleasesCount NOTIFY requestsChanged)
    Q_PROPERTY(int downloadCount READ downloadCount NOTIFY requestsChanged)
    Q_PROPERTY(int applyCount READ applyCount NOTIFY requestsChanged)
    Q_PROPERTY(int retryStartupCount READ retryStartupCount NOTIFY requestsChanged)
    Q_PROPERTY(int continueStartupCount READ continueStartupCount NOTIFY requestsChanged)
    Q_PROPERTY(int requiredUpdateCount READ requiredUpdateCount NOTIFY requestsChanged)

    MOCK_PROPERTY(int, state, setState, stateChanged, 1)
    MOCK_PROPERTY(QString, track, setTrack, stateChanged, QStringLiteral("stable"))
    MOCK_PROPERTY(QVariantList, releases, setReleases, releasesChanged, {})
    MOCK_PROPERTY(QVariantList, releaseNotes, setReleaseNotes, releaseNotesChanged, {})
    MOCK_PROPERTY(bool, busy, setBusy, stateChanged, false)
    MOCK_PROPERTY(double, downloadProgress, setDownloadProgress, stateChanged, 0.0)
    MOCK_PROPERTY(QString, latestVersion, setLatestVersion, stateChanged, {})
    MOCK_PROPERTY(QString, notesVersion, setNotesVersion, stateChanged, {})
    MOCK_PROPERTY(QString, latestNotes, setLatestNotes, stateChanged, {})
    MOCK_PROPERTY(bool, canApply, setCanApply, stateChanged, false)
    MOCK_PROPERTY(bool, noticeVisible, setNoticeVisible, stateChanged, false)
    MOCK_PROPERTY(bool, installOnRestart, setInstallOnRestart, stateChanged, false)
    MOCK_PROPERTY(bool, automaticUpdates, setAutomaticUpdates, stateChanged, true)
    MOCK_PROPERTY(bool, startupPending, setStartupPending, stateChanged, false)
    MOCK_PROPERTY(bool, updateRequired, setUpdateRequired, stateChanged, false)
    MOCK_PROPERTY(QString, minimumVersion, setMinimumVersion, stateChanged, {})
    MOCK_PROPERTY(QUrl, manualUpdateUrl, setManualUpdateUrl, stateChanged, {})
    MOCK_PROPERTY(QUrl, downloadedUpdateDirectory, setDownloadedUpdateDirectory, stateChanged, {})
    MOCK_PROPERTY(QString, installedUpdateVersion, setInstalledUpdateVersion, stateChanged, {})
    MOCK_PROPERTY(QString, rolledBackVersion, setRolledBackVersion, stateChanged, {})

public:
    QString currentVersion() const { return QStringLiteral("1.0.0"); }
    QString errorText() const { return {}; }
    QString applyHint() const { return {}; }

    Q_INVOKABLE void checkForUpdates() {
        ++checkCount_;
        emit requestsChanged();
    }
    Q_INVOKABLE void downloadUpdate() {
        ++downloadCount_;
        emit requestsChanged();
    }
    Q_INVOKABLE void applyAndRestart() {
        ++applyCount_;
        emit requestsChanged();
    }
    Q_INVOKABLE void retryStartup() {
        ++retryStartupCount_;
        emit requestsChanged();
    }
    Q_INVOKABLE void continueStartup() {
        ++continueStartupCount_;
        if (!updateRequired())
            setStartupPending(false);
        emit requestsChanged();
    }
    Q_INVOKABLE void startRequiredUpdate() {
        ++requiredUpdateCount_;
        emit requestsChanged();
    }
    Q_INVOKABLE void dismissNotice() { setNoticeVisible(false); }
    Q_INVOKABLE void loadReleases() {
        ++loadReleasesCount_;
        emit requestsChanged();
    }
    Q_INVOKABLE void showReleaseNotes(const QString& version, const QString& channel) {
        lastNotesRequested_ = version + QLatin1Char('@') + channel;
        emit notesRequested();
    }
    Q_INVOKABLE void installVersion(const QString& version, const QString& channel) {
        lastInstalled_ = version + QLatin1Char('@') + channel;
        emit stateChanged();
    }
    QString lastInstalled() const { return lastInstalled_; }
    QString lastNotesRequested() const { return lastNotesRequested_; }
    int checkCount() const { return checkCount_; }
    int loadReleasesCount() const { return loadReleasesCount_; }
    int downloadCount() const { return downloadCount_; }
    int applyCount() const { return applyCount_; }
    int retryStartupCount() const { return retryStartupCount_; }
    int continueStartupCount() const { return continueStartupCount_; }
    int requiredUpdateCount() const { return requiredUpdateCount_; }

    void reset() {
        state_ = 1;
        track_ = QStringLiteral("stable");
        releases_.clear();
        releaseNotes_.clear();
        lastInstalled_.clear();
        lastNotesRequested_.clear();
        checkCount_ = 0;
        loadReleasesCount_ = 0;
        downloadCount_ = 0;
        applyCount_ = 0;
        retryStartupCount_ = 0;
        continueStartupCount_ = 0;
        requiredUpdateCount_ = 0;
        busy_ = false;
        downloadProgress_ = 0.0;
        latestVersion_.clear();
        notesVersion_.clear();
        latestNotes_.clear();
        canApply_ = false;
        noticeVisible_ = false;
        installOnRestart_ = false;
        automaticUpdates_ = true;
        startupPending_ = false;
        updateRequired_ = false;
        minimumVersion_.clear();
        manualUpdateUrl_.clear();
        downloadedUpdateDirectory_.clear();
        installedUpdateVersion_.clear();
        rolledBackVersion_.clear();
        emit stateChanged();
        emit releasesChanged();
        emit releaseNotesChanged();
        emit notesRequested();
        emit requestsChanged();
    }

signals:
    void stateChanged();
    void releasesChanged();
    void releaseNotesChanged();
    void notesRequested();
    void requestsChanged();

private:
    QString lastInstalled_;
    QString lastNotesRequested_;
    int checkCount_ = 0;
    int loadReleasesCount_ = 0;
    int downloadCount_ = 0;
    int applyCount_ = 0;
    int retryStartupCount_ = 0;
    int continueStartupCount_ = 0;
    int requiredUpdateCount_ = 0;
};
