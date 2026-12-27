#include "app/Application.h"
#include "activities/Activities.h"
#include "api/ApiClient.h"
#include "api/ProxyLink.h"
#include "api/ProxyTunnel.h"
#include "api/ServerRoute.h"
#include "api/telemetry/uploader.hpp"
#include "app/AndroidCallService.h"
#include "app/AppConfig.h"
#include "app/CrashSentinel.h"
#include "app/InviteActivation.h"
#include "app/LanguageSettings.h"
#include "app/LogExporter.h"
#include "app/Notices.h"
#include "app/ProcessMemory.h"
#include "app/SleepBlocker.h"
#include "app/SystemInfo.h"
#include "calls/MediaDiagnostics.h"
#ifdef Q_OS_WASM
#include "calls/web/WebCallBackend.h"
#include "media/WebVideoFrames.h"
#include "storage/BrowserSessionStore.h"
#else
#include "calls/CallEngine.h"
#endif
#include "app/ServerSelection.h"
#include "config.hpp"
#include "data/AvatarImageProvider.h"
#include "data/Messages.h"
#include "data/UserDirectory.h"
#include "driscord/client_build_config.hpp"
#include "driscord/version.hpp"
#include "media/AudioEngine.h"
#include "media/LocalMedia.h"
#include "media/ThumbnailProvider.h"
#include "media/VideoSinks.h"
#include "session/AuthManager.h"
#include "spaces/SpaceViewSupport.h"
#include "storage/EncryptedCache.h"
#include "storage/SecretStore.h"
#include "ui/AvatarTintProvider.h"
#include "ui/Keybinds.h"
#include "update/FilesystemPath.h"
#include "update/UpdateManager.h"
#include "update/staging.hpp"
#include "update/trusted_keys.hpp"
#include "utils/log.hpp"
#include "window/OverlaySettings.h"
#include "window/SystemTray.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHostAddress>
#include <QNetworkAccessManager>
#include <QNetworkDiskCache>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QRunnable>
#include <QSGRendererInterface>
#include <QScreen>
#include <QSettings>
#include <QStandardPaths>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QWindow>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <expected>
#include <rhi/qrhi.h>
#include <utility>

struct Application::RenderAdapterRelay {
    std::atomic<bool> alive{true};
    QPointer<Application> app;
};

#ifdef Q_OS_WASM
struct Application::BrowserMedia {
    BrowserMedia() {
        frames.setLocalPreviewFps(media.localPreviewFps());
        QObject::connect(&media, &LocalMedia::localPreviewFpsChanged, &media, [this] {
            frames.setLocalPreviewFps(media.localPreviewFps());
        });
    }

    WebCallBackend calls;
    VideoSinks videoSinks;
    AudioEngine audio{calls};
    LocalMedia media{calls};
    WebVideoFrames frames{videoSinks};
};
#endif

namespace {
    constexpr qint64 kCacheBytes = driscord::client_config::kNetworkCacheBytes;
    constexpr auto kMainWindowSize = "layout/mainWindowSize";
    constexpr auto kSidebarWidth = "sidebarWidth";
    constexpr auto kMembersWidth = "layout/membersWidth";
    constexpr auto kUiScale = "interface/scale";
    constexpr std::array kLayoutFlags{"membersOpen", "voiceCollapsed", "sidebarCollapsed"};
    constexpr int kCompatibilityTimeoutMs = 2500;
    constexpr auto kUnavailableCompatibilityAge = std::chrono::seconds(15);
    namespace core = driscord::update;

    QString layoutGroup(int serverId) { return QStringLiteral("layout/servers/%1").arg(serverId); }

    double loadUiScale() {
        const auto scale = QSettings().value(kUiScale, 1.0).toDouble();
        return std::isfinite(scale) && scale >= 0.8 && scale <= 1.5 ? scale : 1.0;
    }

    double loadMembersWidth() {
        const auto width = QSettings().value(kMembersWidth, 0.0).toDouble();
        return std::isfinite(width) && width > 0 ? width : 0.0;
    }

    QString serverSettingsGroup(const QString& apiBaseUrl) {
        const auto origin = SecretStore::canonicalOrigin(apiBaseUrl).toUtf8();
        const auto digest = QCryptographicHash::hash(origin, QCryptographicHash::Sha256).toHex();
        return QStringLiteral("network/apiOrigins/") + QString::fromLatin1(digest);
    }

    using CallProxy = driscord::media::CallProxy;

    QString proxyHost(QString host) {
        host = host.trimmed();
        if (host.startsWith(u'[') && host.endsWith(u']') && host.contains(u':'))
            host = host.sliced(1, host.size() - 2);
        if (host.contains(u'%'))
            return {};

        QHostAddress address;
        if (address.setAddress(host))
            return address.toString();

        const auto ace = QString::fromLatin1(QUrl::toAce(host));
        static const QRegularExpression label(QStringLiteral(R"(\A[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?\z)"));
        if (ace.isEmpty() || ace.size() > 253)
            return {};
        for (const auto& part : ace.split(u'.')) {
            if (!label.match(part).hasMatch())
                return {};
        }
        return ace;
    }

    std::expected<CallProxy, QString> proxyEndpoint(const QVariantMap& settings) {
        const auto type = settings.value("type").toString();
        CallProxy proxy;
        proxy.all_traffic = settings.value("allTraffic").toBool();
        if (type == "link") {
            proxy.type = CallProxy::Type::Link;
            return proxy;
        }
        if (type == "system") {
            proxy.type = CallProxy::Type::System;
            return proxy;
        }
        if (type != "socks5" && type != "http")
            return std::unexpected(Application::tr("Choose a proxy type."));
        proxy.type = type == "http" ? CallProxy::Type::Http : CallProxy::Type::Socks5;
        proxy.host = proxyHost(settings.value("host").toString()).toStdString();
        if (proxy.host.empty())
            return std::unexpected(Application::tr("Enter a host name or IP address without a scheme or port."));

        const auto port = settings.value("port").toString().trimmed();
        static const QRegularExpression digits(QStringLiteral(R"(\A[0-9]{1,5}\z)"));
        proxy.port = port.toUShort();
        if (!digits.match(port).hasMatch() || !proxy.port)
            return std::unexpected(Application::tr("Enter a port from 1 to 65535."));
        return proxy;
    }

    std::expected<CallProxy, QString> configuredProxy(const QVariantMap& settings,
                                                      const QString& username,
                                                      const QString& password,
                                                      const std::optional<CallProxy>& current) {
        auto proxy = proxyEndpoint(settings);
        if (proxy && proxy->type == CallProxy::Type::Link) {
            const auto input = settings.value("link").toString();
            if (input.isEmpty() && current && current->type == proxy->type && !current->link.empty()) {
                if (!proxy_link::valid(QString::fromStdString(current->link)))
                    return std::unexpected(Application::tr("Enter a valid VLESS + REALITY or Hysteria 2 link."));
                proxy->link = current->link;
                return proxy;
            }
            const auto link = input.trimmed();
            if (!proxy_link::valid(link))
                return std::unexpected(Application::tr("Enter a valid VLESS + REALITY or Hysteria 2 link."));
            proxy->link = link.toStdString();
            return proxy;
        }
        if (!proxy || proxy->type == CallProxy::Type::System || !settings.value("authenticate").toBool())
            return proxy;

        if (username.isEmpty() && password.isEmpty() && current && !current->username.empty() &&
            current->type == proxy->type && current->host == proxy->host && current->port == proxy->port) {
            return configuredProxy(settings,
                                   QString::fromStdString(current->username),
                                   QString::fromStdString(current->password),
                                   std::nullopt);
        }

        static const QRegularExpression control(QStringLiteral(R"([\x00-\x1f\x7f])"));
        if (username.isEmpty() || control.match(username).hasMatch() || control.match(password).hasMatch())
            return std::unexpected(
                Application::tr("Enter a username and remove control characters from the credentials."));
        proxy->username = username.toStdString();
        proxy->password = password.toStdString();
        if (proxy->type == CallProxy::Type::Socks5 &&
            (proxy->username.size() > 255 || proxy->password.empty() || proxy->password.size() > 255))
            return std::unexpected(Application::tr("SOCKS5 requires a username and password of 1 to 255 bytes each."));
        if (proxy->type == CallProxy::Type::Http && username.contains(u':'))
            return std::unexpected(Application::tr("An HTTP proxy username cannot contain a colon."));
        return proxy;
    }

    QVariantMap proxySettings(const CallProxy& proxy) {
        if (proxy.type == CallProxy::Type::Link)
            return {{"type", "link"}, {"allTraffic", proxy.all_traffic}};
        if (proxy.type == CallProxy::Type::System)
            return {{"type", "system"}, {"allTraffic", proxy.all_traffic}};

        return {{"type", proxy.type == CallProxy::Type::Http ? "http" : "socks5"},
                {"allTraffic", proxy.all_traffic},
                {"host", QString::fromStdString(proxy.host)},
                {"port", QString::number(proxy.port)},
                {"authenticate", !proxy.username.empty()}};
    }

    void retireLegacyAvatarCache() {
        QSettings settings;
        const auto migration = QStringLiteral("cache/encryptedAvatarsMigrated");
        const auto root = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
        QDir directory(root);
        if (!settings.value(migration, false).toBool()) {
            const auto retired = QStringLiteral("http-retired-") + QUuid::createUuid().toString(QUuid::Id128);
            if (directory.exists(QStringLiteral("http")) && !directory.rename(QStringLiteral("http"), retired))
                return;
            settings.setValue(migration, true);
        }
        // Retry cleanup after an interrupted migration without touching the new
        // public cache, which deliberately excludes private avatar responses.
        QThreadPool::globalInstance()->start([root] {
            QDir directory(root);
            for (const auto& name :
                 directory.entryList({QStringLiteral("http-retired-*")}, QDir::Dirs | QDir::NoDotAndDotDot))
                QDir(directory.filePath(name)).removeRecursively();
        });
    }

    class PublicDiskCache final : public QNetworkDiskCache {
    public:
        explicit PublicDiskCache(QObject* parent)
            : QNetworkDiskCache(parent) {}
        QIODevice* prepare(const QNetworkCacheMetaData& metadata) override {
            static const QRegularExpression avatars(QStringLiteral("^/(?:users|servers)/[0-9]+/avatar(?:[-/]|$)"));
            if (avatars.match(metadata.url().path()).hasMatch())
                return nullptr;
            return QNetworkDiskCache::prepare(metadata);
        }
    };

    void configureCache(QNetworkAccessManager* nam) {
        auto* cache = new PublicDiskCache(nam);
        cache->setCacheDirectory(
            QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)).filePath(QStringLiteral("http")));
        cache->setMaximumCacheSize(kCacheBytes);
        nam->setCache(cache);
        QObject::connect(nam, &QNetworkAccessManager::finished, nam, [](QNetworkReply* reply) {
            static const QRegularExpression avatarPath(
                QStringLiteral("^/(?:users|servers)/[0-9]+/avatar(?:/[0-9a-f]{64})?\\z"));
            const auto path = reply->url().path();
            if (reply->operation() != QNetworkAccessManager::GetOperation || !avatarPath.match(path).hasMatch())
                return;
            LOG_INFO() << "[avatar] event=loaded path=" << path.toStdString()
                       << " cached_body=" << reply->attribute(QNetworkRequest::SourceIsFromCacheAttribute).toBool()
                       << " http_status=" << reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()
                       << " error=" << static_cast<int>(reply->error());
        });
    }

    driscord::update::UpdateService::Config makeUpdateConfig(const AppConfig& cfg) {
        driscord::update::UpdateService::Config config;
        auto& update = config;
        update.base_url = driscord::kUpdateBaseUrl;
        update.project = driscord::kUpdateProject;
        update.compatibility_base_url = driscord::kUpdateBaseUrl;
        update.compatibility_project = driscord::kUpdateProject;
#ifdef Q_OS_WIN
        update.base_url = core::windows_setup_base_url(driscord::kUpdateBaseUrl,
                                                       driscord::kUpdateProject,
                                                       driscord::kWindowsSetupProject);
        update.project = driscord::kWindowsSetupProject;
#endif
        update.channel = driscord::kUpdateChannel;
        update.current_version = driscord::kTaggedVersion ? driscord::kVersion : driscord::kVersionCore;
        update.current_display = driscord::kVersion;
#ifdef Q_OS_WASM
        Q_UNUSED(cfg);
#else
        for (const auto line : core::kTrustedUpdateKeys) {
            if (auto key = core::minisign::parse_public_key(line))
                update.trusted_keys.push_back(*key);
        }
        update.automatic_checks = driscord::kTaggedVersion;
        if (!driscord::kReleaseVersion) {
            if (!cfg.updateUrl.isEmpty()) {
                update.base_url = cfg.updateUrl.toStdString();
                update.compatibility_base_url = update.base_url;
                update.project = driscord::kUpdateProject;
            }
            if (!cfg.updateChannel.isEmpty())
                update.channel = cfg.updateChannel.toStdString();
            if (!cfg.updatePublicKey.isEmpty()) {
                if (auto key = core::minisign::parse_public_key(cfg.updatePublicKey.toStdString())) {
                    update.trusted_keys = {*key};
                }
            }
            if (!cfg.updateUrl.isEmpty())
                update.automatic_checks = true;
        }
        update.layout = core::detect_install_layout(toFilesystemPath(QCoreApplication::applicationFilePath()),
                                                    toFilesystemPath(qEnvironmentVariable("APPIMAGE")));
        update.fallback_staging_dir = toFilesystemPath(
            QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/updates"));
#if defined(Q_OS_IOS)
        update.base_url.clear();
        update.automatic_checks = false;
#endif
#endif
        return config;
    }
} // namespace

std::optional<QString> Application::parseApiBaseUrl(const QString& text) {
    const QUrl url(text.contains(QLatin1StringView("://")) ? text : QStringLiteral("https://") + text,
                   QUrl::StrictMode);
    const bool http = url.scheme() == QLatin1StringView("https") || url.scheme() == QLatin1StringView("http");
    const bool origin = url.userInfo().isEmpty() && url.path().remove(QLatin1Char('/')).isEmpty() && !url.hasQuery() &&
                        !url.hasFragment();
    if (!url.isValid() || !http || url.host().isEmpty() || !origin)
        return std::nullopt;
    return url.toString(QUrl::RemovePath);
}

Application::Application(const AppConfig& config, const QString& apiBaseUrl, QObject* parent)
    : Application(config, apiBaseUrl, std::nullopt, parent) {}

Application::Application(const AppConfig& config,
                         const QString& apiBaseUrl,
                         driscord::account::TokenSession::Storage storage,
                         QObject* parent)
    : Application(config, apiBaseUrl, std::optional(std::move(storage)), parent) {}

Application::Application(const AppConfig& config,
                         const QString& apiBaseUrl,
                         std::optional<driscord::account::TokenSession::Storage> storage,
                         QObject* parent)
    : QObject(parent)
    , m_apiBaseUrl(apiBaseUrl)
    , m_activityRuntimeDirectory(config.activityRuntimeDirectory)
    , m_allowUnsignedActivityRuntimes(config.allowUnsignedActivityRuntimes)
    , m_prepareUpdatesBeforeAuth(config.prepareUpdatesBeforeAuth)
    , m_serverRoute(std::make_shared<ServerRoute>(QUrl(apiBaseUrl)))
    , m_serverSettingsGroup(serverSettingsGroup(apiBaseUrl))
    , m_proxyProfiles(m_serverSettingsGroup)
    , m_proxyVersions(new ProxyVersions(this))
    , m_proxyManager(new ProxyManager(m_serverRoute, this))
    , m_callProxyCheck(new CallProxyCheck(m_serverRoute, this))
    , m_languageSettings(new LanguageSettings(this))
    , m_appearance(new AppearanceSettings(this))
    , m_network(new RouteNetworkAccessManager(m_serverRoute, this))
    , m_servers(new ServerSelection(apiBaseUrl, m_serverSettingsGroup, m_serverRoute, m_network, this))
    , m_api(new ApiClient(m_network, this, m_serverRoute))
#ifdef Q_OS_WASM
    , m_secrets(nullptr)
#else
    , m_secrets(storage
                    ? nullptr
                    : new SecretStore(apiBaseUrl,
                                      QString::fromUtf8(driscord::kApiBaseUrl).startsWith(QStringLiteral("https://"))
                                          ? QString::fromUtf8(driscord::kApiBaseUrl)
                                          : QString(),
                                      this))
#endif
    , m_cache(new EncryptedCache(
          QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)).filePath(QStringLiteral("accounts")),
          this))
    , m_avatarImages(new AvatarImages(m_cache, m_network, this))
#ifdef Q_OS_WASM
    , m_auth(new AuthManager(m_api, std::move(storage).value_or(driscord::account::TokenSession::Storage{}), this))
#else
    , m_auth(storage ? new AuthManager(m_api, std::move(*storage), this) : new AuthManager(m_api, m_secrets, this))
#endif
#ifdef Q_OS_WASM
    , m_browserMedia(std::make_unique<BrowserMedia>())
#else
    , m_engine(new CallEngine(config, this, m_serverRoute))
#endif
    , m_avatarTint(new AvatarTintProvider(this, m_network, driscord::client_config::kAvatarTimeoutMs, m_avatarImages))
    , m_keybinds(new Keybinds(this))
    , m_logs(new LogExporter(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) +
                                 QStringLiteral("/logs"),
                             this))
    , m_notices(new Notices(this))
    , m_updates(new UpdateManager(makeUpdateConfig(config), this, {}, QUrl(m_apiBaseUrl)))
    , m_tray(new SystemTray(audio(), m_updates, this))
    , m_sleepBlocker(new SleepBlocker(this))
    , m_overlaySettings(new OverlaySettings(this))
    , m_androidCallService(new AndroidCallService(audio(), media(), this))
    , m_membersWidth(loadMembersWidth())
    , m_uiScale(loadUiScale())
    , m_renderRelay(std::make_shared<RenderAdapterRelay>())
    , m_qmlNetwork(m_serverRoute) {
    connect(m_proxyManager, &ProxyManager::applicationRouteChanged, this, [this] {
        m_network->clearConnectionCache();
        m_api->bulkNetwork()->clearConnectionCache();
        if (m_session) {
            m_refreshMinimum.clear();
            m_session->routeChanged(true);
        } else if (!m_callProxySettings.value("allTraffic").toBool() || m_callProxySettings.value("type") != "link") {
            serverAddressChanged();
        }
    });
    connect(m_proxyManager, &ProxyManager::releasePreviews, this, [this] {
        if (m_session)
            m_session->releaseProxyPreviews();
    });
    connect(m_proxyManager, &ProxyManager::routeReady, this, [this] {
        if (m_callProxySettings.value("allTraffic").toBool()) {
            m_network->clearConnectionCache();
            m_api->bulkNetwork()->clearConnectionCache();
            serverAddressChanged();
        }
    });
    connect(&m_proxyProfiles, &ProxyProfiles::storageStatusChanged, this, [this] {
        if (m_proxyProfiles.writeFailed())
            m_notices->inform(proxyStorageError());
        emit callProxyChanged();
    });
    connect(m_proxyVersions, &ProxyVersions::selected, this, [this] {
        m_callProxyCheck->reset();
        if (m_callProxySettings.value("type") == "link") {
            restoreCallProxy();
            emit callProxyChanged();
        }
    });
    restoreCallProxy();
    m_renderRelay->app = this;
    m_layoutSaveTimer.setSingleShot(true);
    m_layoutSaveTimer.setInterval(250);
    connect(&m_layoutSaveTimer, &QTimer::timeout, this, &Application::flushLayoutSaves);
    if (auto* app = QCoreApplication::instance())
        connect(app, &QCoreApplication::aboutToQuit, this, &Application::flushLayoutSaves);
    m_api->setLanguage(m_languageSettings->language());
    connect(m_languageSettings, &LanguageSettings::languageChanged, m_api, [this] {
        m_api->setLanguage(m_languageSettings->language());
    });
    connect(m_languageSettings, &LanguageSettings::languageChanged, m_tray, &SystemTray::retranslate);
    connect(m_languageSettings, &LanguageSettings::languageChanged, m_keybinds, &Keybinds::retranslate);
    connect(m_languageSettings, &LanguageSettings::languageChanged, audio(), &AudioEngine::retranslate);
    connect(m_languageSettings, &LanguageSettings::languageChanged, media(), &LocalMedia::retranslate);
    connect(m_languageSettings,
            &LanguageSettings::languageChanged,
            media()->captureTargets(),
            &CaptureTargets::retranslate);
    connect(m_languageSettings, &LanguageSettings::languageChanged, this, [this] {
        if (m_session)
            m_session->retranslate();
    });
    if (m_secrets)
        retireLegacyAvatarCache();
    configureCache(m_network);
    m_api->setBaseUrl(m_apiBaseUrl);
    m_appearance->attachCatalog(*m_api, m_serverSettingsGroup + QStringLiteral("/appearanceCatalog"));
    const auto syncTrayTheme = [this] {
        m_tray->applyTheme(m_appearance->palette(),
                           m_appearance->paletteBase(),
                           m_appearance->values(),
                           m_appearance->catalog());
    };
    connect(m_appearance, &AppearanceSettings::paletteChanged, m_tray, syncTrayTheme);
    connect(m_appearance, &AppearanceSettings::valuesChanged, m_tray, syncTrayTheme);
    connect(m_appearance, &AppearanceSettings::catalogChanged, m_tray, syncTrayTheme);
    syncTrayTheme();
    connect(media(),
            &LocalMedia::failed,
            m_notices,
            [notices = m_notices](LocalMedia::Failure failure, const QString& code) {
                notices->show(LocalMedia::failureNotice(failure, code));
            });
    connect(m_androidCallService, &AndroidCallService::showRequested, this, &Application::callRequested);

    connect(m_auth, &AuthManager::loginError, m_notices, [this](const QString& message) {
        if (m_auth->formError().isEmpty())
            m_notices->show(message);
        else
            m_notices->dismiss();
    });
    connect(m_auth, &AuthManager::authChanged, m_notices, &Notices::dismiss);
    auto* receiver = new ApiClient(m_network, this, m_serverRoute);
    receiver->setBaseUrl(m_apiBaseUrl);
    m_telemetryTimer = new QTimer(this);
    connect(m_telemetryTimer, &QTimer::timeout, this, [this] {
        if (m_shutdown)
            return;
        if (m_mediaDiagnostics)
            m_mediaDiagnostics->sample(m_session ? m_session->call() : nullptr, *m_telemetry);
        if (m_telemetry)
            m_telemetry->pump();
    });
    connect(m_logs, &LogExporter::telemetryChanged, this, [this, receiver, previousKey = QString{}]() mutable {
        if (m_telemetryTimer)
            m_telemetryTimer->stop();
        m_mediaDiagnostics.reset();
        m_api->export_diagnostics({});
        const bool api = m_logs->telemetryEnabled();
        // Resolve consent before the both-disabled return, even if no uploader starts.
        auto crash = CrashSentinel::takePendingReport(api);
        const bool media = m_logs->mediaTelemetryEnabled();
        const auto key =
            m_serverSettingsGroup + QStringLiteral("/telemetry/queue/") + QString::number(m_auth->userId());
        if (m_telemetry && (previousKey != key || (!api && !media)))
            m_telemetry->clear();
        m_telemetry.reset();
        if (m_shutdown || (!api && !media))
            return;
        previousKey = key;
        using Scope = driscord::telemetry::Uploader::Scope;
        const auto scope = !media ? Scope::Api : api ? Scope::Both : Scope::Media;
        m_telemetry = driscord::telemetry::Uploader::start(
            *m_api,
            *receiver,
            ApiClient::platform(),
            driscord::kVersion,
            QSettings().value(key).toByteArray().toStdString(),
            [key](const std::string& data) {
                if (data.empty())
                    QSettings().remove(key);
                else
                    QSettings().setValue(key, QByteArray::fromStdString(data));
            },
            scope);
        if (crash) {
            m_telemetry->record_client_event(
                "client.crash",
                std::move(crash->operationId),
                std::move(crash->outcome),
                crash->uptimeMs,
                0,
                driscord::telemetry::Uploader::PreviousRun{crash->version.toStdString(),
                                                           crash->startUtcMs + crash->uptimeMs});
        }
        if (media)
            m_mediaDiagnostics = std::make_unique<MediaDiagnostics>();
        if (m_telemetryTimer)
            m_telemetryTimer->start(5000);
    });
    connect(m_auth, &AuthManager::authChanged, this, [this] {
        const bool available = m_auth->loggedIn() && m_auth->userId() > 0 &&
                               QUrl(m_apiBaseUrl).scheme() == QStringLiteral("https") &&
                               qgetenv("DRISCORD_API_DIAGNOSTICS") != "0";
        m_logs->setTelemetryAccount(available ? m_serverSettingsGroup + QStringLiteral("/telemetry/enabled/") +
                                                    QString::number(m_auth->userId())
                                              : QString{});
    });
    connect(m_auth, &AuthManager::authChanged, this, &Application::onAuthChanged);
    connect(m_auth, &AuthManager::sessionRestoreFailed, this, &Application::onRestoreFailed);
    connect(m_auth, &AuthManager::sessionRestoreDeferred, this, &Application::onRestoreFailed);
#ifdef Q_OS_WASM
    watchBrowserSession([auth = QPointer(m_auth)](bool signedIn) {
        if (!auth)
            return;
        if (signedIn)
            auth->tryRestoreSession();
        else
            auth->forgetBrowserSession();
    });
#endif
    connect(m_tray, &SystemTray::directRequested, this, [this](int userId) {
        if (m_session)
            m_session->openDirect(userId);
    });
    connect(m_tray, &SystemTray::groupRequested, this, [this](int conversationId) {
        if (m_session)
            m_session->openGroup(conversationId);
    });
    // The browser of an open activity keeps installed files in use, and on
    // Windows a file in use cannot be moved aside. It closes before the update
    // touches them; the install is retried while its process exits.
    connect(m_updates, &UpdateManager::aboutToRestart, this, [this] {
        if (m_session)
            m_session->activities()->end();
    });
    connect(m_updates, &UpdateManager::startupStateChanged, this, &Application::resumeAuthAfterUpdate);
    connect(m_updates, &UpdateManager::startupRetryRequested, this, &Application::verifyStartupCompatibility);
    connect(m_api, &ApiClient::clientUpdateRequired, this, [this](const QString& minimum) {
        // A refresh must finish committing its token before exposing the installer.
        if (m_auth->loggedIn() || m_auth->restoringSession()) {
            m_refreshMinimum = minimum;
            return;
        }
        m_updates->setMinimumVersion(minimum);
        if (!m_session && m_updates->updateRequired())
            m_updates->beginStartup();
    });
    m_auth->setUpdateAdmission([this] { return m_updates->startupPending() || m_updates->updateRequired(); },
                               [this](std::function<void()> submit) { admitAuthRequest(std::move(submit)); },
                               [this] {
                                   if (!m_refreshMinimum.isEmpty())
                                       m_updates->setMinimumVersion(std::exchange(m_refreshMinimum, {}));
                                   return m_updates->updateRequired();
                               });
    m_updates->setCompatibilityPending(m_prepareUpdatesBeforeAuth);
#ifndef Q_OS_WASM
    if (m_secrets) {
        connect(m_secrets, &SecretStore::cacheKeyAvailable, this, [this](qint64 id, const QByteArray& key) {
            m_cacheUserId = id;
            m_cache->activate(EncryptedCache::accountNamespace(m_apiBaseUrl,
                                                               QCoreApplication::applicationName(),
                                                               QString::number(id)),
                              key);
            if (m_session && m_session->profile()->id() == id)
                m_session->attachCache(m_cache);
        });
        connect(m_secrets, &SecretStore::cacheCleared, this, [this](qint64 id) {
            if (m_session && m_session->profile()->id() == id) {
                endSession();
                setScreen(Screen::Login);
            }
            m_cache->erase(EncryptedCache::accountNamespace(m_apiBaseUrl,
                                                            QCoreApplication::applicationName(),
                                                            QString::number(id)));
        });
        connect(m_auth, &AuthManager::restorationAvailable, this, [this] {
            if (!m_session && m_auth->restoringUserId() > 0 && m_cache->enabled()) {
                startSession();
                setScreen(Screen::Main);
            }
        });
    }
#endif
    connect(m_auth, &AuthManager::storageNoticeChanged, this, [this] {
        if (!m_auth->storageNotice().isEmpty())
            m_notices->inform(m_auth->storageNotice());
    });

    connect(m_servers, &ServerSelection::optionsChanged, this, &Application::serverOptionsChanged);
    connect(m_servers, &ServerSelection::selectionChanged, this, &Application::serverSelectionChanged);
    connect(m_servers, &ServerSelection::addressChanged, this, &Application::serverAddressChanged);
    connect(m_servers, &ServerSelection::routeReady, this, &Application::routeReady);
    connect(m_servers, &ServerSelection::retryDue, this, [this] {
        if (m_session && !m_session->ended() && !m_session->restoring() &&
            m_session->profile()->status() == QLatin1StringView("offline"))
            m_servers->retryAutomaticRoute();
    });
    m_servers->start();
}

void Application::exposeToQml(QQmlApplicationEngine& engine) {
    m_qmlEngine = &engine;
    connect(m_languageSettings, &LanguageSettings::languageChanged, &engine, &QQmlEngine::retranslate);
    engine.setNetworkAccessManagerFactory(&m_qmlNetwork);
    space_view::installImageProvider(engine);
    engine.addImageProvider(QStringLiteral("avatars"), new AvatarImageProvider(m_avatarImages));
    engine.addImageProvider(QLatin1StringView(CaptureTargets::kThumbnailProvider),
                            new ThumbnailProvider(media()->captureTargets()->thumbnails()));
    for (QObject* object : std::initializer_list<QObject*>{static_cast<QObject*>(this),
                                                           m_notices,
                                                           m_auth,
                                                           audio(),
                                                           media(),
                                                           videoSinks(),
                                                           m_updates,
                                                           m_logs,
                                                           m_avatarTint,
                                                           m_keybinds,
                                                           m_languageSettings,
                                                           m_tray,
                                                           m_sleepBlocker,
                                                           m_overlaySettings})
        QJSEngine::setObjectOwnership(object, QJSEngine::CppOwnership);
    engine.setInitialProperties({
        {"title", QGuiApplication::applicationDisplayName()},
        {"initialDesktopSize", mainWindowSize()},
        {"application", QVariant::fromValue(this)},
        {"notices", QVariant::fromValue(m_notices)},
        {"authManager", QVariant::fromValue(m_auth)},
        {"audio", QVariant::fromValue(audio())},
        {"media", QVariant::fromValue(media())},
        {"videoSinks", QVariant::fromValue(videoSinks())},
        {"updateManager", QVariant::fromValue(m_updates)},
        {"logExporter", QVariant::fromValue(m_logs)},
        {"avatarTint", QVariant::fromValue(m_avatarTint)},
        {"keybinds", QVariant::fromValue(m_keybinds)},
        {"tray", QVariant::fromValue(m_tray)},
        {"sleepBlocker", QVariant::fromValue(m_sleepBlocker)},
        {"overlaySettings", QVariant::fromValue(m_overlaySettings)},
        {"languageSettings", QVariant::fromValue(m_languageSettings)},
    });
}

void Application::startBackgroundTasks() {
    m_appearance->refreshCatalog();
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS)
    m_updates->startBackgroundTasks();
#endif
}

void Application::acknowledgeStartupUpdate() { m_updates->acknowledgeStartupUpdate(); }

Application::~Application() { shutdown(false); }

#ifdef Q_OS_WASM
CallBackend* Application::callBackend() const { return &m_browserMedia->calls; }
AudioEngine* Application::audio() const { return &m_browserMedia->audio; }
LocalMedia* Application::media() const { return &m_browserMedia->media; }
VideoSinks* Application::videoSinks() const { return &m_browserMedia->videoSinks; }
#else
CallBackend* Application::callBackend() const { return m_engine; }
AudioEngine* Application::audio() const { return m_engine->audio(); }
LocalMedia* Application::media() const { return m_engine->media(); }
VideoSinks* Application::videoSinks() const { return m_engine->videoSinks(); }
#endif

void Application::watchRenderAdapter(QQuickWindow& window) {
    if (m_shutdown || !m_renderRelay || !m_renderRelay->alive.load(std::memory_order_acquire))
        return;

    const auto detectSoftware = [relay = m_renderRelay, &window] {
        if (!relay->alive.load(std::memory_order_acquire))
            return;
        auto* ri = window.rendererInterface();
        bool software = !ri || ri->graphicsApi() == QSGRendererInterface::Software;
        if (!software) {
            auto* rhi = static_cast<QRhi*>(ri->getResource(&window, QSGRendererInterface::RhiResource));
            if (rhi != nullptr)
                software = isSoftwareRendererName(QString::fromUtf8(rhi->driverInfo().deviceName));
        }
        if (!software || !relay->alive.load(std::memory_order_acquire))
            return;
        QMetaObject::invokeMethod(
            &window,
            [relay] {
                if (!relay->alive.load(std::memory_order_acquire) || !relay->app)
                    return;
                relay->app->setSoftwareRendering(true);
            },
            Qt::QueuedConnection);
    };
    m_renderConnections.push_back(
        connect(&window, &QQuickWindow::sceneGraphInitialized, &window, detectSoftware, Qt::DirectConnection));
    if (window.rendererInterface() != nullptr &&
        (window.rendererInterface()->graphicsApi() == QSGRendererInterface::Software || window.rhi() != nullptr))
        window.scheduleRenderJob(QRunnable::create(detectSoftware), QQuickWindow::BeforeSynchronizingStage);
#ifdef Q_OS_WASM
    m_browserMedia->frames.watch(window);
#else
    m_engine->watchRenderAdapter(window);
#endif
}

bool Application::softwareRendering() const { return m_softwareRendering; }

void Application::setSoftwareRendering(bool value) {
    if (m_softwareRendering == value)
        return;
    m_softwareRendering = value;
    emit softwareRenderingChanged();
}

QSize Application::mainWindowSize() const {
    const auto saved = QSettings().value(kMainWindowSize).toSize();
    if (saved.isEmpty())
        return {};
    const auto* screen = QGuiApplication::primaryScreen();
    return screen && !screen->availableSize().isEmpty() ? saved.boundedTo(screen->availableSize()) : saved;
}

void Application::watchMainWindow(QWindow& window) {
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    Q_UNUSED(window);
#else
    auto* idle = new QTimer(&window);
    idle->setSingleShot(true);
    connect(idle, &QTimer::timeout, this, [this] {
        const auto before = m_avatarImages->cachedBytes();
        m_avatarImages->setBackground(true);
        const auto evicted = m_session ? m_session->messages()->trimInactiveHistory() : 0;
        if (m_qmlEngine)
            m_qmlEngine->collectGarbage();
        trimProcessMemory();
        LOG_INFO() << "Background cache avatar_bytes_before=" << before
                   << " avatar_bytes_after=" << m_avatarImages->cachedBytes() << " chat_windows_evicted=" << evicted;
    });
    const auto visibilityChanged = [this, idle](QWindow::Visibility visibility) {
        if (visibility == QWindow::Hidden || visibility == QWindow::Minimized) {
            if (!idle->isActive())
                idle->start(std::chrono::seconds(30));
        } else {
            idle->stop();
            m_avatarImages->setBackground(false);
        }
    };
    connect(&window, &QWindow::visibilityChanged, this, visibilityChanged);
    visibilityChanged(window.visibility());

    auto* saveTimer = new QTimer(&window);
    saveTimer->setSingleShot(true);
    saveTimer->setInterval(250);
    const auto rememberSize = [self = QPointer<Application>(this), &window, saveTimer] {
        if (!self)
            return;
        constexpr auto otherStates = Qt::WindowMinimized | Qt::WindowMaximized | Qt::WindowFullScreen;
        const auto size = window.size();
        if (!window.isVisible() || window.windowStates().testAnyFlags(otherStates) || size.isEmpty())
            return;
        // Keep the normal size even if the window hides before the timer fires.
        self->m_pendingMainWindowSize = size;
        saveTimer->start();
    };
    const auto saveSize = [self = QPointer<Application>(this)] {
        if (!self || self->m_pendingMainWindowSize.isEmpty())
            return;
        QSettings().setValue(kMainWindowSize, self->m_pendingMainWindowSize);
        self->m_pendingMainWindowSize = {};
    };
    connect(&window, &QWindow::widthChanged, saveTimer, rememberSize);
    connect(&window, &QWindow::heightChanged, saveTimer, rememberSize);
    connect(saveTimer, &QTimer::timeout, this, saveSize);
    connect(qGuiApp, &QCoreApplication::aboutToQuit, saveTimer, saveSize);
#endif
}

void Application::shutdown() { shutdown(true); }

void Application::shutdown(bool notify) {
    if (m_shutdown)
        return;
    m_shutdown = true;

    for (const auto& connection : m_renderConnections) disconnect(connection);
    m_renderConnections.clear();
    if (m_renderRelay) {
        m_renderRelay->alive.store(false, std::memory_order_release);
        m_renderRelay->app.clear();
    }

    ++m_compatibilityRequest;
    if (const auto transfer = std::exchange(m_compatibilityTransfer, {}); transfer && transfer->abort)
        transfer->abort();
    m_authWhenReady = {};

    if (m_telemetryTimer)
        m_telemetryTimer->stop();
    m_mediaDiagnostics.reset();
    m_telemetry.reset();
    m_api->export_diagnostics({});
    m_logs->setSender({});

    flushLayoutSaves();
    m_serverLayoutCache.clear();
    m_overlaySettings->setEditing(false);
    m_keybinds->setActive(false);

    const bool hadSession = m_session != nullptr;
    QPointer<Session> session = std::exchange(m_session, nullptr);
    if (session) {
        m_tray->clearNotifications();
        m_tray->setDoNotDisturb(false);
        m_androidCallService->setSession(nullptr);
        session->end();
    }
    QList<QPointer<Session>> retiringSessions;
    for (auto* retiring : findChildren<Session*>(Qt::FindDirectChildrenOnly)) {
        if (retiring != session) {
            retiring->end();
            retiringSessions.append(retiring);
        }
    }
    if (notify && hadSession)
        emit sessionChanged();
    delete session.data();
    for (const auto& retiring : retiringSessions) delete retiring.data();

    m_androidCallService->stop();
#ifndef Q_OS_WASM
    m_engine->shutdown();
#endif
}

void Application::onAuthChanged() {
    if (m_shutdown)
        return;
    m_refreshMinimum.clear();
    if (m_session && (!m_auth->loggedIn() || m_session->profile()->id() != m_auth->userId()))
        endSession();
#ifdef Q_OS_WASM
    const auto* identity = m_auth->identity();
    m_browserMedia->calls.watchOtherTabCalls(identity && identity->id ? identity->id->value : 0);
#endif
    if (m_auth->loggedIn() && !m_session)
        startSession();
    if (m_auth->loggedIn() && m_session)
        m_session->promote();
    setScreen(m_session ? Screen::Main : Screen::Login);
    if (!m_session && m_updates->updateRequired())
        m_updates->beginStartup();
    if (!m_auth->storageNotice().isEmpty())
        m_notices->inform(m_auth->storageNotice());
}

void Application::signIn() {
    m_refreshMinimum.clear();
    m_auth->cancelRestore();
    if (m_session && m_session->restoring())
        endSession();
    setScreen(Screen::Login);
}

void Application::onRestoreFailed() {
    if (m_updates->updateRequired())
        return onAuthChanged();
    if (!m_session)
        setScreen(Screen::Login);
}

void Application::setScreen(Screen screen) {
    if (screen == m_screen)
        return;
    m_screen = screen;
    emit screenChanged();
}

void Application::startSession() {
    if (m_shutdown)
        return;
    m_session = new Session(m_auth, m_api, m_notices, callBackend(), m_apiBaseUrl, this);
    if (m_updates->startupPending())
        m_updates->continueStartup();
    connect(m_session->gateway(), &Gateway::connected, this, [this, session = m_session](bool connected) {
        if (!connected && session == m_session && !session->ended())
            m_servers->retryAutomaticRoute();
    });
    m_logs->setSender([messages = m_session->messages()](const QString& path,
                                                         const QString& description,
                                                         std::function<void(LogExporter::Result)> done) {
        const QFileInfo file(path);
        if (file.size() <= 0 || !file.isReadable()) {
            done(std::unexpected(
                driscord::api::Failure{.fault = driscord::api::Fault::Refused, .code = "file_unreadable"}));
            return;
        }
        if (file.size() > driscord::message_config::kLogReportBytes) {
            done(std::unexpected(
                driscord::api::Failure{.fault = driscord::api::Fault::Refused, .code = "log_report_too_large"}));
            return;
        }
        messages->core().send_report({.name = file.fileName().toStdString(),
                                      .bytes = {},
                                      .mime_type = "application/zip",
                                      .field_name = "file",
                                      .path = path.toStdString()},
                                     description.toStdString(),
                                     std::move(done));
    });
    auto* activityAudio = m_session->activities();
    activityAudio->configureRuntime(m_activityRuntimeDirectory, m_allowUnsignedActivityRuntimes);
    const auto followActivityAudio = [this, activityAudio] {
        const auto* audio = this->audio();
        activityAudio->setAudioSuppressed(audio->voice() == VoiceMode::Deafened || audio->masterVolume() <= 0);
    };
    connect(audio(), &AudioEngine::ownVoiceChanged, activityAudio, followActivityAudio);
    connect(audio(), &AudioEngine::settingsChanged, activityAudio, followActivityAudio);
    followActivityAudio();
    m_keybinds->setActive(true);
    connect(m_session, &Session::revoked, m_auth, &AuthManager::sessionRevoked);
    connect(m_session->messages(), &Messages::directReceived, m_tray, &SystemTray::showDirect);
    connect(m_session->messages(), &Messages::groupReceived, m_tray, &SystemTray::showGroup);
    connect(m_session->messages(), &Messages::channelReceived, m_tray, &SystemTray::showChannel);
    connect(m_tray, &SystemTray::channelRequested, m_session, &Session::openTextChannel);
    const auto followNotificationMode = [this, session = m_session] {
        using Mode = driscord::messages::NotificationMode;
        switch (m_tray->notificationMode()) {
            case SystemTray::NotificationMode::All:
                session->messages()->setDefaultNotificationMode(Mode::All);
                return;
            case SystemTray::NotificationMode::Mentions:
                session->messages()->setDefaultNotificationMode(Mode::Mentions);
                return;
            case SystemTray::NotificationMode::None:
                session->messages()->setDefaultNotificationMode(Mode::None);
                return;
        }
        LOG_ERROR() << "[notifications] an unknown global mode" << static_cast<int>(m_tray->notificationMode());
    };
    connect(m_tray, &SystemTray::notificationModeChanged, m_session, followNotificationMode);
    followNotificationMode();
    const auto followDoNotDisturb = [this, session = m_session] {
        if (session != m_session || session->ended())
            return;
        m_tray->setDoNotDisturb(session->profile()->doNotDisturb());
    };
    connect(m_session->profile(), &Profile::changed, m_session, followDoNotDisturb);
    followDoNotDisturb();
    connect(m_session, &Session::incomingCall, m_tray, &SystemTray::showCall);
    connect(m_session, &Session::incomingCallStopped, m_tray, &SystemTray::stopCall);
    connect(m_session, &Session::outgoingCall, m_tray, &SystemTray::showOutgoingCall);
    connect(m_session, &Session::outgoingCallStopped, m_tray, &SystemTray::stopCall);
    connect(m_session->gateway(), &Gateway::pokeReceived, m_tray, [this, session = m_session](const auto& poke) {
        if (session->ended())
            return;
        auto* users = session->users();
        const auto* sender = users->cache().find(poke.user_id);
        const auto fallback = tr("User %1").arg(poke.user_id.value);
        const auto identity = sender ? users->identity(*sender, fallback) : UserDirectory::Identity{fallback, {}};
        m_tray->showPoke(static_cast<int>(poke.user_id.value),
                         identity.label,
                         QString::fromStdString(poke.message),
                         identity.avatarUrl);
    });
    connect(m_session, &Session::callChanged, m_sleepBlocker, [this, session = m_session] {
        m_sleepBlocker->setInCall(session->call() != nullptr);
    });
    connect(m_session, &Session::callChanged, this, [this, session = m_session] {
        if (session != m_session)
            return;
        if (session->call())
            m_updates->deferUntilRestart();
        if (m_mediaDiagnostics)
            m_mediaDiagnostics->sample(session->call(), *m_telemetry);
    });
    m_androidCallService->setSession(m_session);
    if (m_cache->enabled() && m_cacheUserId == m_session->profile()->id())
        m_session->attachCache(m_cache);
    emit sessionChanged();
}

void Application::endSession() {
    flushLayoutSaves();
    m_serverLayoutCache.clear();
    m_tray->clearNotifications();
    m_tray->setDoNotDisturb(false);
    m_overlaySettings->setEditing(false);
    m_keybinds->setActive(false);
    auto* old = std::exchange(m_session, nullptr);
    m_androidCallService->setSession(nullptr);
    old->end();
#ifdef Q_OS_WASM
    m_sleepBlocker->setInCall(false);
#endif
    if (!m_cache->enabled() || m_cacheUserId == old->profile()->id()) {
        m_cache->deactivate();
        m_cacheUserId = 0;
    }
    m_logs->setSender({});
    emit sessionChanged();
    old->deleteLater();
}

Session* Application::session() const { return m_session; }

AuthManager* Application::auth() const { return m_auth; }

QString Application::apiBaseUrl() const { return m_apiBaseUrl; }

Application::Screen Application::screen() const { return m_screen; }

QString Application::pendingInvite() const { return m_pendingInvite; }

bool Application::backgroundCall() { return m_androidCallService->backgroundCall(); }

void Application::receiveInvite(const QString& code) {
    const auto parsed = InviteActivation::parseInvite(code, m_apiBaseUrl);
    if (!parsed)
        return;
    if (m_pendingInvite != *parsed) {
        m_pendingInvite = *parsed;
        emit pendingInviteChanged();
    }
    emit showRequested();
}

void Application::clearPendingInvite() {
    if (m_pendingInvite.isEmpty())
        return;
    m_pendingInvite.clear();
    emit pendingInviteChanged();
}

double Application::membersWidth() const { return m_membersWidth; }
AppearanceSettings* Application::appearance() const { return m_appearance; }

double Application::uiScale() const { return m_uiScale; }

void Application::setUiScale(double scale) {
    if (!std::isfinite(scale) || scale < 0.8 || scale > 1.5 || scale == m_uiScale)
        return;
    m_uiScale = scale;
    QSettings().setValue(kUiScale, scale);
    emit uiScaleChanged();
}

bool Application::serverSelectionAvailable() const { return m_servers->available(); }
QString Application::serverSelection() const { return m_servers->selection(); }
QVariantList Application::serverOptions() const { return m_servers->options(); }
void Application::setServerSelection(const QString& id) { m_servers->select(id); }
void Application::checkServerAvailability() { m_servers->checkAvailability(); }

QVariantMap Application::callProxySettings() const { return m_callProxySettings; }

CallProxyCheck* Application::callProxyCheck() const { return m_callProxyCheck; }

void Application::restoreCallProxy() {
    QSettings settings;
    const auto key = m_serverSettingsGroup + QStringLiteral("/callProxy");
    if (!settings.contains(key))
        return;

    // An enabled proxy with missing credentials or invalid data must never turn into a direct connection.
    const auto stored = settings.value(key).toMap();
    auto proxy = proxyEndpoint(stored);
    const auto scope = stored.value("allTraffic");
    const auto auth = stored.value("authenticate");
    const bool manual = proxy && (proxy->type == CallProxy::Type::Socks5 || proxy->type == CallProxy::Type::Http);
    if (!proxy || scope.typeId() != QMetaType::Bool || (manual && auth.typeId() != QMetaType::Bool)) {
        CallProxy blocked;
        blocked.all_traffic = scope.typeId() != QMetaType::Bool || scope.toBool();
        m_callProxySettings = {{"type", "invalid"}, {"allTraffic", blocked.all_traffic}};
        m_proxyManager->apply(std::move(blocked));
        return;
    }
    m_callProxySettings = proxySettings(*proxy);
    const auto id = stored.value("id").toString();
    if (!id.isEmpty()) {
        m_callProxySettings.insert("name", stored.value("name").toString());
        if (proxy->type == CallProxy::Type::Link)
            m_callProxySettings.insert("protocol", stored.value("protocol").toString());
        if (manual)
            m_callProxySettings.insert("authenticate", auth.toBool());
        const auto credentials = m_proxyProfiles.restore(stored);
        auto restored = configuredProxy(m_callProxySettings, {}, {}, credentials);
        if (credentials && restored) {
            m_callProxySettings.insert("id", id);
            if (!m_proxyManager->apply(*restored)) {
                CallProxy blocked;
                blocked.all_traffic = proxy->all_traffic;
                m_proxyManager->apply(std::move(blocked));
                m_proxyVersions->refresh();
            }
            return;
        }
    }
    if (!id.isEmpty() || proxy->type == CallProxy::Type::Link || (manual && auth.toBool())) {
        if (manual)
            m_callProxySettings.insert("authenticate", true);
        m_callProxySettings.insert("needsCredentials", true);
        CallProxy blocked;
        blocked.all_traffic = proxy->all_traffic;
        m_proxyManager->apply(std::move(blocked));
        return;
    }
    m_proxyManager->apply(std::move(*proxy));
}

QVariantList Application::savedProxies() const { return m_proxyProfiles.entries(); }

QString Application::proxyStorageError() const {
    if (m_proxyProfiles.writeFailed())
        return tr("Could not save proxy profiles.");
    return m_proxyProfiles.readable() ? QString() : tr("Could not read proxy profiles.");
}

QString Application::removeCallProxy(const QString& id) {
    if (!m_proxyProfiles.contains(id))
        return tr("Select a saved proxy or add a new one.");
    if (!m_proxyProfiles.remove(id))
        return tr("Could not save proxy profiles.");
    if (m_callProxySettings.value("id").toString() == id)
        return saveCallProxy({{"type", "default"}}, {}, {});
    emit callProxyChanged();
    return {};
}

QString Application::checkCallProxy(const QVariantMap& settings, const QString& username, const QString& password) {
    const auto id = settings.value("id").toString();
    auto proxy = configuredProxy(settings, username, password, m_proxyProfiles.credentials(id));
    if (!proxy)
        return proxy.error();
    m_callProxyCheck->check(*proxy, m_proxyManager);
    return {};
}

QString Application::saveCallProxy(const QVariantMap& settings, const QString& username, const QString& password) {
    const auto key = m_serverSettingsGroup + QStringLiteral("/callProxy");
    m_callProxyCheck->reset();
    const bool wasAllTraffic = m_callProxySettings.value("allTraffic").toBool();
    if (settings.value("type").toString() == "default") {
        QSettings().remove(key);
        m_callProxySettings.clear();
        m_proxyManager->apply(std::nullopt);
    } else {
        const auto id = settings.value("id").toString();
        if (!id.isEmpty() && !m_proxyProfiles.contains(id))
            return tr("Select a saved proxy or add a new one.");
        auto proxy = configuredProxy(settings, username, password, m_proxyProfiles.credentials(id));
        if (!proxy)
            return proxy.error();

        auto metadata = proxySettings(*proxy);
        const bool keepTunnel = m_proxyManager->matchesLink(*proxy) && wasAllTraffic == proxy->all_traffic &&
                                m_proxyManager->tunnel()->state() == ProxyTunnel::State::Ready;
        const bool startTunnel = proxy->type == CallProxy::Type::Link && !keepTunnel;
        auto tunnel = startTunnel ? ProxyTunnel::prepare(*proxy) : nullptr;
        if (startTunnel && !tunnel)
            return QStringLiteral("engine");
        if (proxy->type != CallProxy::Type::System) {
            metadata.insert("id", id);
            metadata.insert("name", settings.value("name").toString());
            if (!m_proxyProfiles.save(metadata, *proxy))
                return tr("Could not save proxy profiles.");
        }
        QSettings().setValue(key, metadata);
        metadata.remove("revision");
        m_callProxySettings = std::move(metadata);
        if (keepTunnel) {
            emit callProxyChanged();
            return {};
        }
        m_proxyManager->apply(std::move(*proxy), std::move(tunnel));
    }
    emit callProxyChanged();
    return {};
}

void Application::serverAddressChanged() {
    m_refreshMinimum.clear();
    if (m_session) {
        m_session->routeChanged();
    } else if (m_compatibilityRequest != 0) {
        m_authWhenReady = {};
        verifyStartupCompatibility();
    }
}

void Application::routeReady() {
    m_restore = Restore::WaitingForUpdates;
    if (m_prepareUpdatesBeforeAuth && m_compatibilityRequest == 0)
        return verifyStartupCompatibility();
    resumeAuthAfterUpdate();
}

void Application::resumeAuthAfterUpdate() {
    if (m_updates->updateRequired()) {
        m_authWhenReady = {};
        return;
    }
    if (m_updates->startupPending())
        return;
    if (auto submit = std::exchange(m_authWhenReady, {}))
        submit();
    if (m_restore != Restore::WaitingForUpdates || m_screen != Screen::Restoring)
        return;
    m_restore = Restore::Started;
    m_auth->tryRestoreSession();
}

void Application::admitAuthRequest(std::function<void()> submit) {
    if (m_updates->startupPending() || m_updates->updateRequired())
        return;
    if (!m_prepareUpdatesBeforeAuth || std::chrono::steady_clock::now() < m_compatibilityFreshUntil) {
        submit();
        return;
    }
    m_authWhenReady = std::move(submit);
    verifyStartupCompatibility();
}

void Application::verifyStartupCompatibility() {
    if (m_shutdown || m_session)
        return;
    const auto request = ++m_compatibilityRequest;
    m_updates->setCompatibilityPending(true);
    const auto transfer = std::make_shared<driscord::api::Transfer>();
    if (const auto previous = std::exchange(m_compatibilityTransfer, transfer); previous && previous->abort)
        previous->abort();

    const QPointer<Application> self(this);
    handlers::RestApi(*m_api).auth_client_compatibility(
        {},
        [self, request](const auto& result) {
            if (!self || self->m_shutdown || request != self->m_compatibilityRequest)
                return;
            if (result && (result->minimum_version.empty() || core::Version::parse(result->minimum_version))) {
                self->finishStartupCompatibility(
                    request,
                    QString::fromStdString(result->minimum_version),
                    std::chrono::seconds(std::clamp<std::int64_t>(result->max_age_seconds, 1, 300)));
                return;
            }
            const auto origin = SecretStore::canonicalOrigin(self->m_apiBaseUrl);
            if (QUrl(origin).scheme() != QLatin1StringView("https")) {
                self->finishStartupCompatibility(request, std::nullopt, kUnavailableCompatibilityAge);
                return;
            }
            self->m_updates->fetchCompatibility(origin, [self, request](std::optional<QString> minimum) {
                if (!self || self->m_shutdown)
                    return;
                self->finishStartupCompatibility(request, minimum, kUnavailableCompatibilityAge);
            });
        },
        {.transfer = transfer});
    QTimer::singleShot(kCompatibilityTimeoutMs, this, [self, request, transfer] {
        if (self && !self->m_shutdown && request == self->m_compatibilityRequest && transfer->abort)
            transfer->abort();
    });
}

void Application::finishStartupCompatibility(quint64 request,
                                             const std::optional<QString>& minimum,
                                             std::chrono::seconds maxAge) {
    if (request != m_compatibilityRequest)
        return;
    m_compatibilityTransfer.reset();
    m_compatibilityFreshUntil = std::chrono::steady_clock::now() + maxAge;
    if (minimum)
        m_updates->setMinimumVersion(*minimum);
    if (!m_auth->restoringSession() && (!m_session || m_updates->updateRequired()))
        m_updates->beginStartup();
    m_updates->setCompatibilityPending(false);
}

void Application::setMembersWidth(double width) {
    if (!std::isfinite(width) || width <= 0 || width == m_membersWidth)
        return;
    m_membersWidth = width;
    m_membersWidthDirty = true;
    m_layoutSaveTimer.start();
    emit membersWidthChanged();
}

QVariantMap Application::serverLayout(int serverId) const {
    if (serverId < 0)
        return {};
    if (const auto cached = m_serverLayoutCache.constFind(serverId); cached != m_serverLayoutCache.cend())
        return *cached;
    QVariantMap layout;
    QSettings settings;
    settings.beginGroup(layoutGroup(serverId));
    // A stored value reads back as text from an INI file.
    if (const auto width = settings.value(kSidebarWidth); width.isValid())
        layout.insert(QString::fromLatin1(kSidebarWidth), width.toDouble());
    for (const auto* flag : kLayoutFlags) {
        if (const auto stored = settings.value(flag); stored.isValid())
            layout.insert(QString::fromLatin1(flag), stored.toBool());
    }
    if (const auto pending = m_pendingServerLayouts.constFind(serverId); pending != m_pendingServerLayouts.cend()) {
        for (auto it = pending->cbegin(); it != pending->cend(); ++it) layout.insert(it.key(), it.value());
    }
    m_serverLayoutCache.insert(serverId, layout);
    return layout;
}

void Application::saveServerLayout(int serverId, const QVariantMap& layout) {
    if (serverId < 0)
        return;
    if (!m_serverLayoutCache.contains(serverId))
        (void) serverLayout(serverId);
    auto& current = m_serverLayoutCache[serverId];
    bool changed = false;

    const auto sidebarKey = QString::fromLatin1(kSidebarWidth);
    if (const auto width = layout.value(sidebarKey); width.isValid()) {
        bool ok = false;
        const double val = width.toDouble(&ok);
        if (ok && std::isfinite(val) && val > 0) {
            const auto existing = current.constFind(sidebarKey);
            if (existing == current.cend() || existing->toDouble() != val) {
                m_pendingServerLayouts[serverId].insert(sidebarKey, val);
                current.insert(sidebarKey, val);
                changed = true;
            }
        }
    }

    for (const auto* flag : kLayoutFlags) {
        const auto flagKey = QString::fromLatin1(flag);
        if (const auto value = layout.value(flagKey); value.isValid()) {
            const bool flagVal = value.toBool();
            const auto existing = current.constFind(flagKey);
            if (existing == current.cend() || existing->toBool() != flagVal) {
                m_pendingServerLayouts[serverId].insert(flagKey, flagVal);
                current.insert(flagKey, flagVal);
                changed = true;
            }
        }
    }

    if (changed)
        m_layoutSaveTimer.start();
}

void Application::flushLayoutSaves() {
    m_layoutSaveTimer.stop();
    if (!m_membersWidthDirty && m_pendingServerLayouts.isEmpty())
        return;
    QSettings settings;
    if (std::exchange(m_membersWidthDirty, false))
        settings.setValue(kMembersWidth, m_membersWidth);
    const auto layouts = std::exchange(m_pendingServerLayouts, {});
    for (auto it = layouts.cbegin(); it != layouts.cend(); ++it) {
        settings.beginGroup(layoutGroup(it.key()));
        for (auto entry = it->cbegin(); entry != it->cend(); ++entry) settings.setValue(entry.key(), entry.value());
        settings.endGroup();
    }
}

network::QmlNetworkFactory::QmlNetworkFactory(const std::shared_ptr<ServerRoute>& route)
    : m_route(route) {}

QNetworkAccessManager* network::QmlNetworkFactory::create(QObject* parent) {
    auto* nam = new RouteNetworkAccessManager(m_route, parent);
    configureCache(nam);
    return nam;
}
