#include "update/UpdateManager.h"
#include "config.hpp"

#include "update/FilesystemPath.h"
#include "update/install_swap.hpp"
#include "update/manifest.hpp"
#include "update/recovery.hpp"
#include "update/staging.hpp"
#include "utils/log.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QLockFile>
#include <QNetworkReply>
#include <QPointer>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QThreadPool>
#include <QUrl>
#include <QUrlQuery>
#include <QVariantMap>
#ifdef Q_OS_ANDROID
#include <QJniEnvironment>
#include <QJniObject>
#endif

#include <algorithm>
#include <chrono>
#include <deque>
#include <expected>
#include <filesystem>
#include <mutex>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>

namespace {
    constexpr int kSmallRequestTimeoutMs = driscord::client_config::kRequestTimeoutMs;
    constexpr int kCompatibilityTimeoutMs = 1500;
    constexpr qint64 kCompatibilityDocumentLimit = 4096;
    constexpr qint64 kCompatibilitySignatureLimit = 1024;
    constexpr qint64 kStreamBufferHighWaterBytes = 4 * 1024 * 1024;
    constexpr qint64 kStreamBufferLowWaterBytes = 1 * 1024 * 1024;
    const QString kDismissedVersionKey = QStringLiteral("updates/dismissedVersion");
    const QString kTrackKey = QStringLiteral("updates/track");
    const QString kAutomaticUpdatesKey = QStringLiteral("updates/automatic");
    const QString kFailedUpdateVersionKey = QStringLiteral("updates/failedVersion");
    const QString kRollbackNoticeKey = QStringLiteral("updates/rollbackNotice");
    namespace update = driscord::update;
    using Clock = update::UpdateService::Clock;

    QString text(std::string_view value) { return QString::fromUtf8(value.data(), qsizetype(value.size())); }

    std::span<const std::uint8_t> bytes(const QByteArray& data) {
        return {reinterpret_cast<const std::uint8_t*>(data.constData()), std::size_t(data.size())};
    }

    std::unexpected<std::string> failure(const QString& reason) { return std::unexpected(reason.toStdString()); }

    update::UpdateService::Config probed(update::UpdateService::Config config) {
        config.install_dir_writable = !config.layout.root_dir.empty() && update::can_write_in(config.layout.root_dir);
        return config;
    }

    update::UpdateService::Stored stored() {
        const QSettings settings;
        return {
            .track = settings.value(kTrackKey).toString().toStdString(),
            .dismissed = settings.value(kDismissedVersionKey).toString().toStdString(),
            .automatic_updates = settings.contains(kAutomaticUpdatesKey)
                                     ? std::optional(settings.value(kAutomaticUpdatesKey).toBool())
                                     : std::nullopt,
            .failed_version = settings.value(kFailedUpdateVersionKey).toString().toStdString(),
        };
    }

    QString takeRollbackNotice() {
        QSettings settings;
        const auto version = settings.value(kRollbackNoticeKey).toString();
        settings.remove(kRollbackNoticeKey);
        return version;
    }

    bool updateUrlAllowed(const QUrl& url) {
        return url.isValid() && !url.host().isEmpty() && url.userInfo().isEmpty() && !url.hasQuery() &&
               !url.hasFragment() &&
               (url.scheme() == QLatin1StringView("https") ||
                (url.scheme() == QLatin1StringView("http") &&
                 (QHostAddress(url.host()).isLoopback() || url.host() == QLatin1StringView("localhost"))));
    }

    std::unique_ptr<QLockFile> lockUpdate(const std::filesystem::path& root) {
        const auto path = QFileInfo(fromFilesystemPath(root)).canonicalFilePath().toUtf8();
        const auto key = QCryptographicHash::hash(path, QCryptographicHash::Sha256).toHex();
        const auto name = QStandardPaths::writableLocation(QStandardPaths::TempLocation) +
                          QStringLiteral("/driscord-update-%1.lock").arg(QString::fromLatin1(key));
        auto lock = std::make_unique<QLockFile>(name);
        lock->setStaleLockTime(0);
        return lock->tryLock() ? std::move(lock) : nullptr;
    }

    QUrl stableDownloadUrl(QUrl apiOrigin, std::string_view target) {
        if (!updateUrlAllowed(apiOrigin) || apiOrigin.scheme() != QLatin1StringView("https") ||
            (target != "windows-amd64" && target != "linux-amd64" && target != "macos-arm64"))
            return {};
        apiOrigin.setPath(QStringLiteral("/invites/client/latest"));
        QUrlQuery query;
        query.addQueryItem(QStringLiteral("platform"), text(target));
        apiOrigin.setQuery(query);
        return apiOrigin;
    }

    QVariantList toVariant(const std::vector<update::Release>& releases) {
        QVariantList list;
        for (const auto& release : releases) {
            list.append(QVariantMap{
                {QStringLiteral("version"), QString::fromStdString(release.version.to_string())},
                {QStringLiteral("channel"), QString::fromStdString(release.channel)},
                {QStringLiteral("installed"), release.installed},
            });
        }
        return list;
    }

    QVariantList toVariant(const std::vector<update::ReleaseNotes>& notes) {
        QVariantList list;
        for (const auto& release : notes) {
            list.append(QVariantMap{
                {QStringLiteral("version"), QString::fromStdString(release.version.to_string())},
                {QStringLiteral("channel"), QString::fromStdString(release.channel)},
                {QStringLiteral("notes"), QString::fromStdString(release.notes)},
            });
        }
        return list;
    }

    bool holdsFiles(update::UpdateState state) {
        switch (state) {
            case update::UpdateState::Downloading:
            case update::UpdateState::Verifying:
            case update::UpdateState::Extracting:
            case update::UpdateState::ReadyToApply:
            case update::UpdateState::Applying:
                return true;
            case update::UpdateState::Disabled:
            case update::UpdateState::Idle:
            case update::UpdateState::Checking:
            case update::UpdateState::UpToDate:
            case update::UpdateState::UpdateAvailable:
            case update::UpdateState::Error:
                return false;
        }
        LOG_ERROR() << "[update] unknown state" << static_cast<int>(state);
        return true;
    }

    update::UpdateService::Fetched fetchedBody(QNetworkReply* reply, qint64 maxBytes) {
        if (reply->property("oversized").toBool()) {
            return std::unexpected(std::string("oversized response"));
        }
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->error() != QNetworkReply::NoError || status != 200) {
            return failure(status != 0 ? QString::number(status) : reply->errorString());
        }
        if (reply->bytesAvailable() > maxBytes) {
            return std::unexpected(std::string("oversized response"));
        }
        return reply->readAll().toStdString();
    }
    class DownloadWriter final : public std::enable_shared_from_this<DownloadWriter> {
    public:
        DownloadWriter(QThreadPool* pool, std::filesystem::path part)
            : m_pool(pool)
            , m_part(std::move(part)) {}

        void prepare(std::int64_t size, std::function<void(update::UpdateService::Outcome)> done) {
            m_pool->start([self = shared_from_this(), size, done = std::move(done)]() mutable {
                {
                    std::scoped_lock lock(self->m_mutex);
                    if (self->m_aborted)
                        return;
                }
                update::UpdateService::Outcome outcome = update::prepare_download(self->m_part, size);
                if (outcome) {
                    auto file = std::make_unique<QFile>(fromFilesystemPath(self->m_part));
                    if (!file->open(QFile::WriteOnly | QFile::Truncate)) {
                        outcome = failure(UpdateManager::tr("cannot write %1").arg(file->fileName()));
                    } else {
                        std::scoped_lock lock(self->m_mutex);
                        if (self->m_aborted) {
                            file->close();
                            file->remove();
                            return;
                        }
                        self->m_file = std::move(file);
                    }
                }
                postUi([done = std::move(done), outcome = std::move(outcome)]() mutable {
                    if (done)
                        done(std::move(outcome));
                });
            });
        }

        bool pauseIfBackpressured(std::function<void()> onResume) {
            std::scoped_lock lock(m_mutex);
            if (m_aborted || m_failed || m_finishing)
                return true;
            if (m_queuedBytes < kStreamBufferHighWaterBytes)
                return false;
            if (onResume)
                m_onResume = std::move(onResume);
            m_resumePending = true;
            return true;
        }

        void enqueue(QByteArray chunk, std::function<void(QString)> onError) {
            bool launch = false;
            {
                std::scoped_lock lock(m_mutex);
                if (m_aborted || m_failed || m_finishing)
                    return;
                if (!m_onError && onError)
                    m_onError = std::move(onError);
                m_queuedBytes += chunk.size();
                m_chunks.push_back(std::move(chunk));
                if (!m_draining) {
                    m_draining = true;
                    launch = true;
                }
            }
            if (launch)
                scheduleDrain();
        }

        void finish(std::function<void(update::UpdateService::Outcome)> done) {
            bool launch = false;
            {
                std::scoped_lock lock(m_mutex);
                m_finishing = true;
                m_resumePending = false;
                m_onResume = {};
                m_onFinished = std::move(done);
                if (!m_draining) {
                    m_draining = true;
                    launch = true;
                }
            }
            if (launch)
                scheduleDrain();
        }

        void abortAndRemove(std::function<void()> done) {
            bool launch = false;
            {
                std::scoped_lock lock(m_mutex);
                m_aborted = true;
                m_chunks.clear();
                m_queuedBytes = 0;
                m_resumePending = false;
                m_onResume = {};
                m_finishing = true;
                m_onFinished = [done = std::move(done)](const update::UpdateService::Outcome&) {
                    if (done)
                        done();
                };
                if (!m_draining) {
                    m_draining = true;
                    launch = true;
                }
            }
            if (launch)
                scheduleDrain();
        }

    private:
        void scheduleDrain() {
            m_pool->start([self = shared_from_this()] { self->drainLoop(); });
        }

        static void postUi(std::function<void()> task) {
            if (!task)
                return;
            if (auto* app = QCoreApplication::instance())
                QMetaObject::invokeMethod(app, std::move(task), Qt::QueuedConnection);
        }

        void drainLoop() {
            for (;;) {
                QByteArray chunk;
                bool hasChunk = false;
                bool doFinish = false;
                bool isAborted = false;
                bool isFailed = false;
                {
                    std::scoped_lock lock(m_mutex);
                    isAborted = m_aborted;
                    isFailed = m_failed;
                    if (isAborted) {
                        m_chunks.clear();
                        m_queuedBytes = 0;
                        m_resumePending = false;
                        m_onResume = {};
                        doFinish = true;
                    } else if (!isFailed && !m_chunks.empty()) {
                        chunk = std::move(m_chunks.front());
                        m_chunks.pop_front();
                        hasChunk = true;
                    } else if (m_finishing) {
                        doFinish = true;
                    } else {
                        m_draining = false;
                        return;
                    }
                }

                if (hasChunk) {
                    const qint64 chunkBytes = chunk.size();
                    QString error;
                    if (!m_file || (!chunk.isEmpty() && m_file->write(chunk) != chunk.size())) {
                        error = UpdateManager::tr("cannot write %1")
                                    .arg(m_file ? m_file->fileName() : fromFilesystemPath(m_part));
                    }
                    chunk.clear();
                    if (!error.isEmpty()) {
                        std::function<void(QString)> errorCb;
                        {
                            std::scoped_lock lock(m_mutex);
                            m_failed = true;
                            m_error = error;
                            m_chunks.clear();
                            m_queuedBytes = 0;
                            m_resumePending = false;
                            m_onResume = {};
                            errorCb = std::exchange(m_onError, {});
                        }
                        if (errorCb)
                            postUi([cb = std::move(errorCb), error = std::move(error)] { cb(error); });
                    } else {
                        std::function<void()> resumeCb;
                        {
                            std::scoped_lock lock(m_mutex);
                            m_queuedBytes = std::max<qint64>(0, m_queuedBytes - chunkBytes);
                            if (m_resumePending && !m_aborted && !m_failed && !m_finishing &&
                                m_queuedBytes <= kStreamBufferLowWaterBytes) {
                                m_resumePending = false;
                                resumeCb = m_onResume;
                            }
                        }
                        if (resumeCb)
                            postUi(std::move(resumeCb));
                    }
                    continue;
                }

                if (doFinish) {
                    update::UpdateService::Outcome outcome;
                    if (isAborted) {
                        if (m_file) {
                            m_file->close();
                            m_file->remove();
                            m_file.reset();
                        } else {
                            std::error_code ignored;
                            std::filesystem::remove(m_part, ignored);
                        }
                    } else if (isFailed) {
                        if (m_file) {
                            m_file->close();
                            m_file->remove();
                            m_file.reset();
                        }
                        outcome = failure(m_error);
                    } else {
                        if (m_file) {
                            if (!m_file->flush()) {
                                outcome = failure(UpdateManager::tr("cannot write %1").arg(m_file->fileName()));
                                m_file->close();
                                m_file->remove();
                            } else {
                                m_file->close();
                            }
                            m_file.reset();
                        }
                    }
                    std::function<void(update::UpdateService::Outcome)> finishCb;
                    {
                        std::scoped_lock lock(m_mutex);
                        m_draining = false;
                        m_queuedBytes = 0;
                        m_resumePending = false;
                        m_onResume = {};
                        finishCb = std::exchange(m_onFinished, {});
                        m_onError = {};
                    }
                    if (finishCb)
                        postUi([cb = std::move(finishCb), outcome = std::move(outcome)]() mutable {
                            cb(std::move(outcome));
                        });
                    return;
                }
            }
        }

        QThreadPool* const m_pool;
        const std::filesystem::path m_part;
        std::mutex m_mutex;
        std::deque<QByteArray> m_chunks;
        qint64 m_queuedBytes = 0;
        std::unique_ptr<QFile> m_file;
        bool m_draining = false;
        bool m_finishing = false;
        bool m_aborted = false;
        bool m_failed = false;
        bool m_resumePending = false;
        QString m_error;
        std::function<void()> m_onResume;
        std::function<void(QString)> m_onError;
        std::function<void(update::UpdateService::Outcome)> m_onFinished;
    };
} // namespace

struct UpdateManager::Transfer {
    std::uint64_t request = 0;
    QNetworkReply* reply = nullptr;
    std::shared_ptr<DownloadWriter> writer;
    QString failure;
};

UpdateManager::UpdateManager(Service::Config config, QObject* parent, QString tarProgram, QUrl apiOrigin)
    : QObject(parent)
    , m_tarProgram(std::move(tarProgram))
    , m_updateBaseUrl(QString::fromStdString(config.compatibility_base_url.empty() ? config.base_url
                                                                                   : config.compatibility_base_url))
    , m_manualDownloadFallback(stableDownloadUrl(std::move(apiOrigin), config.target.path_target))
    , m_updateProject(config.compatibility_project.empty() ? config.project : config.compatibility_project)
    , m_updateKeys(config.trusted_keys)
    , m_installRoot(config.layout.portable() ? config.layout.root_dir : std::filesystem::path{})
    , m_rolledBackVersion(takeRollbackNotice())
    , m_service(probed(std::move(config)),
                stored(),
                ports(),
                {
                    .view = [this](const update::UpdateView& view) { publish(view); },
                    .progress = [this](double progress) { publishProgress(progress); },
                })
    , m_view(m_service.view())
    , m_releases(toVariant(m_view.releases))
    , m_releaseNotes(toVariant(m_view.release_notes)) {
    m_ioPool.setMaxThreadCount(1);
    for (const auto timer : {Service::Timer::Cleanup,
                             Service::Timer::Check,
                             Service::Timer::Stall,
                             Service::Timer::Apply,
                             Service::Timer::Startup}) {
        auto& slot = alarm(timer);
        slot.timer.setSingleShot(true);
        connect(&slot.timer, &QTimer::timeout, this, [this, &slot, timer] {
            m_service.timer(timer, slot.serial, Clock::now());
        });
    }
}

UpdateManager::~UpdateManager() {
    if (m_transfer) {
        if (m_transfer->reply) {
            m_transfer->reply->disconnect(this);
            m_transfer->reply->abort();
        }
        if (m_transfer->writer)
            m_transfer->writer->abortAndRemove({});
        m_transfer.reset();
    }
}

void UpdateManager::startBackgroundTasks() { m_service.start(Clock::now()); }

void UpdateManager::deferUntilRestart() { m_service.defer_until_restart(); }

void UpdateManager::beginStartup() {
    if (!updateRequired()) {
        if (m_deferOptionalStartup)
            return;
        if (!automaticUpdates())
            return checkInBackground();
    }
    m_service.begin_startup(Clock::now());
}

void UpdateManager::setCompatibilityPending(bool pending) {
    if (m_compatibilityPending == pending)
        return;
    m_compatibilityPending = pending;
    emit startupStateChanged();
}

void UpdateManager::setMinimumVersion(const QString& version) {
    m_service.set_minimum_version(version.toStdString(), Clock::now());
}

void UpdateManager::acknowledgeStartupUpdate() {
    m_installedUpdateVersion = currentVersion();
    emit startupStateChanged();
}

QString UpdateManager::currentVersion() const { return QString::fromStdString(m_view.current_version); }

QString UpdateManager::latestVersion() const { return QString::fromStdString(m_view.latest_version); }

QString UpdateManager::latestNotes() const { return QString::fromStdString(m_view.latest_notes); }

QString UpdateManager::notesVersion() const { return QString::fromStdString(m_view.notes_version); }

QString UpdateManager::errorText() const { return QString::fromStdString(m_view.error); }

QString UpdateManager::applyHint() const { return QString::fromStdString(m_view.apply_hint); }

QString UpdateManager::track() const { return text(update::to_string(m_view.track)); }

void UpdateManager::setTrack(const QString& track) { m_service.choose_track(track.toStdString()); }

void UpdateManager::checkForUpdates() { m_service.check(update::CheckKind::Manual); }

void UpdateManager::checkInBackground() { m_service.check(update::CheckKind::Background); }

void UpdateManager::loadReleases() { m_service.load_releases(); }

void UpdateManager::showReleaseNotes(const QString& version, const QString& channel) {
    m_service.show_release_notes(version.toStdString(), channel.toStdString());
}

void UpdateManager::installVersion(const QString& version, const QString& channel) {
    m_service.install_version(version.toStdString(), channel.toStdString());
}

void UpdateManager::downloadUpdate() { m_service.download(Clock::now()); }

void UpdateManager::applyAndRestart() { m_service.apply(); }

void UpdateManager::dismissNotice() { m_service.dismiss(); }

void UpdateManager::startRequiredUpdate() { m_service.download_required(Clock::now()); }

void UpdateManager::continueStartup() {
    if (updateRequired() || m_view.state == update::UpdateState::Applying)
        return;
    m_deferOptionalStartup = true;
    m_service.continue_startup();
}

void UpdateManager::retryStartup() {
    m_deferOptionalStartup = false;
    emit startupRetryRequested();
}

void UpdateManager::fetchCompatibility(const QString& apiOrigin, CompatibilityReady ready) {
    const auto group =
        QStringLiteral("updates/policy/") +
        QString::fromLatin1(QCryptographicHash::hash(apiOrigin.toUtf8(), QCryptographicHash::Sha256).toHex());
    const auto documentPath = group + QStringLiteral("/document");
    const auto signaturePath = group + QStringLiteral("/signature");
    const auto finish = [this, apiOrigin, documentPath, signaturePath, ready = std::move(ready)](
                            Service::Fetched document,
                            Service::Fetched signature) {
        const auto now = std::chrono::system_clock::now();
        const auto verify = [&](std::string_view body, std::string_view proof) {
            return update::verified_compatibility_policy(body,
                                                         proof,
                                                         m_updateKeys,
                                                         m_updateProject,
                                                         apiOrigin.toStdString(),
                                                         now);
        };
        QSettings settings;
        const auto cached = verify(settings.value(documentPath).toByteArray().toStdString(),
                                   settings.value(signaturePath).toByteArray().toStdString());
        if (document && signature) {
            const auto policy = verify(*document, *signature);
            if (policy && (!cached || policy->revision > cached->revision)) {
                settings.setValue(documentPath, QByteArray::fromStdString(*document));
                settings.setValue(signaturePath, QByteArray::fromStdString(*signature));
                ready(policy->minimum_version ? QString::fromStdString(policy->minimum_version->to_string())
                                              : QString{});
                return;
            }
        }
        if (cached)
            ready(cached->minimum_version ? QString::fromStdString(cached->minimum_version->to_string()) : QString{});
        else
            ready(std::nullopt);
    };

    QUrl url(m_updateBaseUrl);
    if (!updateUrlAllowed(url)) {
        finish(std::unexpected("update origin unavailable"), std::unexpected("update origin unavailable"));
        return;
    }
    auto path = url.path();
    if (!path.endsWith(QLatin1Char('/')))
        path += QLatin1Char('/');
    url.setPath(path + QStringLiteral("compatibility.json"));
    fetchCompatibilityFile(url, kCompatibilityDocumentLimit, [this, url, finish](Service::Fetched document) mutable {
        if (!document) {
            finish(std::move(document), std::unexpected("compatibility document unavailable"));
            return;
        }
        url.setPath(url.path() + QStringLiteral(".minisig"));
        fetchCompatibilityFile(url,
                               kCompatibilitySignatureLimit,
                               [finish, document = std::move(document)](Service::Fetched signature) mutable {
                                   finish(std::move(document), std::move(signature));
                               });
    });
}

void UpdateManager::fetchCompatibilityFile(const QUrl& url,
                                           qint64 maxBytes,
                                           std::function<void(Service::Fetched)> ready) {
    QNetworkRequest request(url);
    request.setTransferTimeout(kCompatibilityTimeoutMs);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    auto* reply = m_nam.get(request);
    reply->setReadBufferSize(maxBytes + 1);
    connect(reply, &QNetworkReply::readyRead, reply, [reply, maxBytes] {
        if (reply->bytesAvailable() > maxBytes) {
            reply->setProperty("oversized", true);
            reply->abort();
        }
    });
    QTimer::singleShot(kCompatibilityTimeoutMs, reply, [reply] {
        if (reply->isRunning())
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [reply, maxBytes, ready = std::move(ready)] {
        reply->deleteLater();
        ready(fetchedBody(reply, maxBytes));
    });
}

update::UpdateService::Ports UpdateManager::ports() {
    return {
        .fetch = [this](std::uint64_t request,
                        const std::string& url,
                        std::size_t maxBytes) { fetch(request, url, maxBytes); },
        .download =
            [this](std::uint64_t request,
                   const std::string& url,
                   const std::filesystem::path& part,
                   std::int64_t size) {
                m_queuedDownload = request;
                QTimer::singleShot(0, this, [this, request, url, part, size] {
                    if (m_queuedDownload != request)
                        return;
                    m_queuedDownload.reset();
                    download(request, url, part, size);
                });
            },
        .cancel = [this](std::uint64_t request) { cancel(request); },
        .discard =
            [this](const std::filesystem::path& path) {
                if (!m_installRoot.empty() && !m_updateLock)
                    return;
                m_ioPool.start([path] {
                    std::error_code ignored;
                    std::filesystem::remove(path, ignored);
                });
            },
        .stage_image =
            [this](std::uint64_t request, const std::filesystem::path& part, const std::filesystem::path& image) {
                QTimer::singleShot(0, this, [this, request, part, image] { stageImage(request, part, image); });
            },
        .extract =
            [this](std::uint64_t request,
                   const std::filesystem::path& part,
                   const std::filesystem::path& archive,
                   const std::filesystem::path& payload) {
                QTimer::singleShot(0, this, [this, request, part, archive, payload] {
                    extract(request, part, archive, payload);
                });
            },
        .stage_apk =
            [this](std::uint64_t request, const std::filesystem::path& part, const std::filesystem::path& apk) {
                m_ioPool.start([self = QPointer<UpdateManager>(this), request, part, apk] {
                    auto staged = update::finalize_download(part, apk);
                    if (auto* app = QCoreApplication::instance())
                        QMetaObject::invokeMethod(
                            app,
                            [self, request, staged = std::move(staged)]() mutable {
                                if (self)
                                    self->m_service.unpack_finished(request, staged);
                            },
                            Qt::QueuedConnection);
                });
            },
        .install_apk =
            [this](const std::filesystem::path& apk) {
#ifdef Q_OS_ANDROID
                const QPointer<UpdateManager> guard(this);
                QNativeInterface::QAndroidApplication::runOnAndroidMainThread([guard, apk] {
                    const auto context = QNativeInterface::QAndroidApplication::context();
                    const auto path = QJniObject::fromString(fromFilesystemPath(apk));
                    const auto error = QJniObject::callStaticObjectMethod(
                        "org/driscord/client/ApkInstaller",
                        "install",
                        "(Landroid/content/Context;Ljava/lang/String;)Ljava/lang/String;",
                        context.object(),
                        path.object<jstring>());
                    QJniEnvironment environment;
                    const auto message = environment.checkAndClearExceptions() || !error.isValid()
                                             ? tr("Could not open the Android installer.")
                                             : error.toString();
                    if (guard)
                        QMetaObject::invokeMethod(
                            guard,
                            [guard, message] {
                                if (guard)
                                    guard->m_service.apk_install_finished(message.isEmpty() ? Service::Outcome{}
                                                                                            : failure(message));
                            },
                            Qt::QueuedConnection);
                });
#else
                Q_UNUSED(apk);
                QTimer::singleShot(0, this, [this] {
                    m_service.apk_install_finished(failure(tr("APK installation requires Android.")));
                });
#endif
            },
        .stage_installer =
            [this](std::uint64_t request, const std::filesystem::path& part, const std::filesystem::path& installer) {
                QTimer::singleShot(0, this, [this, request, part, installer] {
                    stageInstaller(request, part, installer);
                });
            },
        .run_installer =
            [this](const std::filesystem::path& installer, const std::filesystem::path& installDir) {
                queueApply([this, installer, installDir] { runInstaller(installer, installDir); });
            },
        .apply =
            [this](const update::InstallLayout& layout, const std::filesystem::path& staged) {
                queueApply([this, layout, staged] {
                    m_service.apply_finished(update::apply_update(layout, staged), Clock::now());
                });
            },
        .clean_up =
            [this](const std::filesystem::path& root) {
                if (m_updateLock)
                    return;
                m_ioPool.start([root] {
                    if (const auto lock = lockUpdate(root))
                        update::cleanup_update_dir(root);
                });
            },
        .restart =
            [this](const std::filesystem::path& program, const std::filesystem::path& workingDir) {
                QTimer::singleShot(0, this, [this, program, workingDir] { restart(program, workingDir); });
            },
        .dismissed =
            [](const std::string& version) {
                QSettings().setValue(kDismissedVersionKey, QString::fromStdString(version));
            },
        .track = [](update::Track track) { QSettings().setValue(kTrackKey, text(update::to_string(track))); },
        .wake = [this](Service::Timer timer, std::uint64_t serial, Clock::time_point at) { wake(timer, serial, at); },
        .automatic_updates = [](bool enabled) { QSettings().setValue(kAutomaticUpdatesKey, enabled); },
    };
}

void UpdateManager::fetch(std::uint64_t id, const std::string& url, std::size_t limit) {
    QNetworkRequest request(QUrl(QString::fromStdString(url)));
    request.setTransferTimeout(kSmallRequestTimeoutMs);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    auto* reply = m_nam.get(request);
    reply->setParent(this);
    const auto maxBytes = qint64(limit);
    connect(reply, &QNetworkReply::downloadProgress, this, [reply, maxBytes](qint64 received, qint64 total) {
        if (received > maxBytes || total > maxBytes) {
            reply->setProperty("oversized", true);
            reply->abort();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, maxBytes, id] {
        reply->deleteLater();
        m_service.fetched(id, fetchedBody(reply, maxBytes), Clock::now());
    });
}

void UpdateManager::download(std::uint64_t request,
                             const std::string& url,
                             const std::filesystem::path& part,
                             std::int64_t size) {
    if (m_transfer) {
        cancel(m_transfer->request);
    }
    if (!m_installRoot.empty() && !m_updateLock && !(m_updateLock = lockUpdate(m_installRoot))) {
        m_service.download_finished(request, failure(tr("An update is in progress in another Driscord window.")));
        return;
    }
    auto transfer = std::make_unique<Transfer>();
    transfer->request = request;
    transfer->writer = std::make_shared<DownloadWriter>(&m_ioPool, part);
    const auto writer = transfer->writer;
    m_transfer = std::move(transfer);
    writer->prepare(size, [self = QPointer<UpdateManager>(this), request, url](Service::Outcome prepared) {
        if (!self || !self->m_transfer || self->m_transfer->request != request)
            return;
        if (!prepared) {
            self->m_transfer.reset();
            self->m_service.download_finished(request, prepared);
            return;
        }
        QNetworkRequest networkRequest(QUrl(QString::fromStdString(url)));
        networkRequest.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        auto* reply = self->m_nam.get(networkRequest);
        reply->setParent(self);
        reply->setReadBufferSize(kStreamBufferHighWaterBytes);
        self->m_transfer->reply = reply;
        connect(reply, &QNetworkReply::readyRead, self, [self, reply] {
            if (self)
                self->transferData(reply);
        });
        connect(reply, &QNetworkReply::finished, self, [self, reply] {
            if (self)
                self->transferFinished(reply);
        });
    });
}

void UpdateManager::transferData(QNetworkReply* reply) {
    if (!m_transfer || m_transfer->reply != reply) {
        return;
    }
    if (reply->bytesAvailable() <= 0) {
        return;
    }
    const auto request = m_transfer->request;
    if (m_transfer->writer->pauseIfBackpressured(
            [self = QPointer<UpdateManager>(this), request, reply = QPointer(reply)] {
                if (self && reply && self->m_transfer && self->m_transfer->request == request &&
                    self->m_transfer->reply == reply) {
                    self->transferData(reply);
                }
            })) {
        return;
    }
    const QByteArray chunk = reply->readAll();
    if (chunk.isEmpty()) {
        return;
    }
    m_transfer->writer->enqueue(
        chunk,
        [self = QPointer<UpdateManager>(this), request, reply = QPointer(reply)](QString error) {
            if (!self || !self->m_transfer || self->m_transfer->request != request)
                return;
            self->m_transfer->failure = std::move(error);
            if (reply)
                reply->abort();
        });
    m_service.download_data(request, bytes(chunk), Clock::now());
}

void UpdateManager::transferFinished(QNetworkReply* reply) {
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto replyError = reply->error();
    const auto replyErrorString = reply->errorString();
    const QByteArray tail = reply->readAll();
    reply->deleteLater();
    if (!m_transfer || m_transfer->reply != reply) {
        return;
    }
    const auto request = m_transfer->request;
    if (!tail.isEmpty() && m_transfer->failure.isEmpty() && replyError == QNetworkReply::NoError && status == 200) {
        m_transfer->writer->enqueue(tail, [self = QPointer<UpdateManager>(this), request](QString error) {
            if (self && self->m_transfer && self->m_transfer->request == request)
                self->m_transfer->failure = std::move(error);
        });
        m_service.download_data(request, bytes(tail), Clock::now());
        if (!m_transfer || m_transfer->request != request)
            return;
    }
    if (m_transfer->failure.isEmpty() && replyError == QNetworkReply::NoError && status == 200) {
        m_transfer->reply = nullptr;
        m_transfer->writer->finish([self = QPointer<UpdateManager>(this), request](Service::Outcome written) {
            if (!self || !self->m_transfer || self->m_transfer->request != request)
                return;
            self->m_transfer.reset();
            self->m_service.download_finished(request, written);
        });
        return;
    }
    const auto transfer = std::move(m_transfer);
    QString reason = transfer->failure;
    if (reason.isEmpty()) {
        reason = replyError != QNetworkReply::NoError ? replyErrorString : tr("HTTP %1").arg(status);
    }
    transfer->writer->abortAndRemove([self = QPointer<UpdateManager>(this), request, reason = std::move(reason)] {
        if (self)
            self->m_service.download_finished(request, failure(reason));
    });
}

void UpdateManager::cancel(std::uint64_t request) {
    if (m_queuedDownload == request)
        m_queuedDownload.reset();
    if (!m_transfer || m_transfer->request != request) {
        return;
    }
    const auto transfer = std::move(m_transfer);
    if (transfer->writer)
        transfer->writer->abortAndRemove({});
    if (auto* reply = transfer->reply)
        QTimer::singleShot(0, reply, [reply] { reply->abort(); });
}

void UpdateManager::stageImage(std::uint64_t request,
                               const std::filesystem::path& part,
                               const std::filesystem::path& image) {
    m_ioPool.start([self = QPointer<UpdateManager>(this), request, part, image] {
        auto staged = update::finalize_download(part, image);
        if (staged) {
            staged = update::stage_image(image);
        }
        if (auto* app = QCoreApplication::instance())
            QMetaObject::invokeMethod(
                app,
                [self, request, staged = std::move(staged)]() mutable {
                    if (self)
                        self->m_service.unpack_finished(request, staged);
                },
                Qt::QueuedConnection);
    });
}

void UpdateManager::stageInstaller(std::uint64_t request,
                                   const std::filesystem::path& part,
                                   const std::filesystem::path& installer) {
    m_ioPool.start([self = QPointer<UpdateManager>(this), request, part, installer] {
        auto staged = update::finalize_download(part, installer);
        if (staged) {
            staged = update::stage_installer(installer);
        }
        if (auto* app = QCoreApplication::instance())
            QMetaObject::invokeMethod(
                app,
                [self, request, staged = std::move(staged)]() mutable {
                    if (self)
                        self->m_service.unpack_finished(request, staged);
                },
                Qt::QueuedConnection);
    });
}

void UpdateManager::queueApply(std::function<void()> install) {
    // The restart signal closes activities. For startup updates wait until the queued
    // operation can commit, since a call may start before the next event loop turn.
    const bool first = m_view.state != update::UpdateState::Applying;
    const bool notifyLater = first && m_view.startup_pending;
    if (first && !notifyLater)
        emit aboutToRestart();
    QTimer::singleShot(0, this, [this, notifyLater, install = std::move(install)] {
        if (!m_service.confirm_apply())
            return;
        if (notifyLater)
            emit aboutToRestart();
        install();
    });
}

void UpdateManager::runInstaller(const std::filesystem::path& installer, const std::filesystem::path& installDir) {
#ifdef Q_OS_WIN
    QProcess process;
    process.setProgram(fromFilesystemPath(installer));
    process.setNativeArguments(
        QString::fromStdString(update::windows_installer_arguments(update::current_process(), installDir)));
    process.setWorkingDirectory(fromFilesystemPath(installer.parent_path()));
    if (!process.startDetached()) {
        m_service.installer_failed("could not start the installer; run it manually");
        return;
    }
    m_updateLock.reset();
    QCoreApplication::quit();
#else
    Q_UNUSED(installer);
    Q_UNUSED(installDir);
    m_service.installer_failed("Windows installer updates require Windows");
#endif
}

void UpdateManager::extract(std::uint64_t request,
                            const std::filesystem::path& part,
                            const std::filesystem::path& archive,
                            const std::filesystem::path& payload) {
    const QString configuredTar = m_tarProgram;
    m_ioPool.start([self = QPointer<UpdateManager>(this), request, part, archive, payload, configuredTar] {
        auto ready = update::finalize_download(part, archive);
        if (ready) {
            ready = update::prepare_payload(payload);
        }
        const QString tar =
            configuredTar.isEmpty() ? QStandardPaths::findExecutable(QStringLiteral("tar")) : configuredTar;
        if (ready && tar.isEmpty()) {
            ready = failure(UpdateManager::tr("no tar executable found to extract the update"));
        }
        if (auto* app = QCoreApplication::instance())
            QMetaObject::invokeMethod(
                app,
                [self, request, archive, payload, tar, ready = std::move(ready)]() mutable {
                    if (!self)
                        return;
                    if (!ready) {
                        self->m_service.unpack_finished(request, ready);
                        return;
                    }
                    if (self->m_view.state != update::UpdateState::Extracting)
                        return;
                    auto* process = new QProcess(self);
                    process->setProgram(tar);
                    process->setArguments({QStringLiteral("-xf"),
                                           fromFilesystemPath(archive),
                                           QStringLiteral("-C"),
                                           fromFilesystemPath(payload)});
                    connect(process,
                            qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
                            self,
                            [self, process, request, payload](int exitCode, QProcess::ExitStatus status) {
                                process->deleteLater();
                                if (!self)
                                    return;
                                if (status != QProcess::NormalExit || exitCode != 0) {
                                    const auto error = QString::fromUtf8(process->readAllStandardError().left(500));
                                    self->m_service.unpack_finished(
                                        request,
                                        failure(UpdateManager::tr("extraction failed: %1").arg(error)));
                                    return;
                                }
                                self->m_ioPool.start([self, request, payload] {
                                    auto checked = update::check_payload(payload);
                                    if (auto* app = QCoreApplication::instance())
                                        QMetaObject::invokeMethod(
                                            app,
                                            [self, request, checked = std::move(checked)]() mutable {
                                                if (self)
                                                    self->m_service.unpack_finished(request, checked);
                                            },
                                            Qt::QueuedConnection);
                                });
                            });
                    connect(process,
                            &QProcess::errorOccurred,
                            self,
                            [self, process, request](QProcess::ProcessError error) {
                                if (!self)
                                    return;
                                switch (error) {
                                    case QProcess::FailedToStart:
                                        return self->extractionFailed(process, request);
                                    case QProcess::Crashed:
                                    case QProcess::Timedout:
                                    case QProcess::ReadError:
                                    case QProcess::WriteError:
                                    case QProcess::UnknownError:
                                        return;
                                }
                                LOG_ERROR() << "[update] unknown tar error" << static_cast<int>(error);
                            });
                    process->start();
                },
                Qt::QueuedConnection);
    });
}

void UpdateManager::extractionFailed(QProcess* process, std::uint64_t request) {
    process->deleteLater();
    m_service.unpack_finished(request, failure(tr("extraction failed: %1").arg(process->errorString())));
}

namespace {
    bool startClient(const std::filesystem::path& program, const std::filesystem::path& workingDir) {
#ifdef Q_OS_MACOS
        // Launch Services makes the new instance answer for its own privacy
        // requests. A spawned child would have them attributed to this process.
        Q_UNUSED(workingDir);
        QStringList arguments{QStringLiteral("-n"),
                              fromFilesystemPath(program.parent_path().parent_path().parent_path())};
        if (const auto own = QCoreApplication::arguments().mid(1); !own.isEmpty())
            arguments << QStringLiteral("--args") << own;
        return QProcess::startDetached(QStringLiteral("/usr/bin/open"), arguments);
#else
        return QProcess::startDetached(fromFilesystemPath(program),
                                       QCoreApplication::arguments().mid(1),
                                       fromFilesystemPath(workingDir));
#endif
    }
} // namespace

void UpdateManager::restart(const std::filesystem::path& program, const std::filesystem::path& workingDir) {
    if (!startClient(program, workingDir)) {
        m_service.restart_failed();
        return;
    }
    QCoreApplication::quit();
}

bool UpdateManager::returnToPrevious(const update::InstallLayout& layout, std::string_view failedVersion) {
    if (const auto failed = update::Version::parse(failedVersion)) {
        QSettings settings;
        const auto version = QString::fromStdString(failed->to_string());
        settings.setValue(kDismissedVersionKey, version);
        settings.setValue(kFailedUpdateVersionKey, version);
        settings.setValue(kRollbackNoticeKey, version);
        settings.sync();
    }
    return startClient(layout.relaunch_path, layout.root_dir);
}

void UpdateManager::wake(Service::Timer timer, std::uint64_t serial, Clock::time_point at) {
    auto& woken = alarm(timer);
    woken.serial = serial;
    const auto delay = std::chrono::duration_cast<std::chrono::milliseconds>(at - Clock::now());
    woken.timer.start(std::max(delay, std::chrono::milliseconds{0}));
}

UpdateManager::Alarm& UpdateManager::alarm(Service::Timer timer) {
    const auto index = static_cast<std::size_t>(timer);
    if (index < m_alarms.size()) {
        return m_alarms[index];
    }
    LOG_ERROR() << "[update] unknown timer" << static_cast<int>(timer);
    return m_alarms[static_cast<std::size_t>(Service::Timer::Check)];
}

void UpdateManager::publishProgress(double progress) {
    if (m_view.progress == progress) {
        return;
    }
    m_view.progress = progress;
    emit downloadProgressChanged();
}

void UpdateManager::publish(const update::UpdateView& view) {
    const auto before = std::exchange(m_view, view);
    if (m_updateLock && !holdsFiles(m_view.state) && !m_transfer && !m_queuedDownload)
        m_updateLock.reset();
    if (before.releases != m_view.releases) {
        m_releases = toVariant(m_view.releases);
        emit releasesChanged();
    }
    if (before.release_notes != m_view.release_notes) {
        m_releaseNotes = toVariant(m_view.release_notes);
        emit releaseNotesChanged();
    }
    if (before.track != m_view.track) {
        emit trackChanged();
    }
    if (before.notice_visible != m_view.notice_visible || before.install_on_restart != m_view.install_on_restart) {
        emit noticeVisibleChanged();
    }
    if (before.progress != m_view.progress) {
        emit downloadProgressChanged();
    }
    if (before.state != m_view.state || before.busy != m_view.busy || before.latest_version != m_view.latest_version ||
        before.latest_notes != m_view.latest_notes || before.notes_version != m_view.notes_version ||
        before.error != m_view.error || before.can_apply != m_view.can_apply ||
        before.apply_hint != m_view.apply_hint || before.manual_download_url != m_view.manual_download_url ||
        before.manual_install_path != m_view.manual_install_path) {
        emit stateChanged();
    }
    if (before.automatic_updates != m_view.automatic_updates || before.startup_pending != m_view.startup_pending ||
        before.update_required != m_view.update_required || before.minimum_version != m_view.minimum_version)
        emit startupStateChanged();
}

QmlUpdateState::Value UpdateManager::state() const { return QmlUpdateState::fromCore(m_view.state); }
bool UpdateManager::busy() const { return m_view.busy; }
double UpdateManager::downloadProgress() const { return m_view.progress; }
bool UpdateManager::canApply() const { return m_view.can_apply; }
bool UpdateManager::noticeVisible() const { return m_view.notice_visible; }
bool UpdateManager::installOnRestart() const { return m_view.install_on_restart; }
QVariantList UpdateManager::releases() const { return m_releases; }
QVariantList UpdateManager::releaseNotes() const { return m_releaseNotes; }

bool UpdateManager::automaticUpdates() const { return m_view.automatic_updates; }
void UpdateManager::setAutomaticUpdates(bool enabled) {
    m_service.set_automatic_updates(enabled);
    if (!enabled && !updateRequired())
        m_service.continue_startup();
}
bool UpdateManager::startupPending() const { return m_compatibilityPending || m_view.startup_pending; }
bool UpdateManager::updateRequired() const { return m_view.update_required; }
QString UpdateManager::minimumVersion() const { return QString::fromStdString(m_view.minimum_version); }
QString UpdateManager::installedUpdateVersion() const { return m_installedUpdateVersion; }
QString UpdateManager::rolledBackVersion() const { return m_rolledBackVersion; }

QUrl UpdateManager::manualUpdateUrl() const {
    const QUrl url(QString::fromStdString(m_view.manual_download_url));
    return updateUrlAllowed(url) ? url : m_manualDownloadFallback;
}

QUrl UpdateManager::downloadedUpdateDirectory() const {
    const auto path = QString::fromStdString(m_view.manual_install_path);
    return path.isEmpty() ? QUrl{} : QUrl::fromLocalFile(QFileInfo(path).absolutePath());
}
