#pragma once
#include "api/CallProxyCheck.h"
#include "api/ProxyManager.h"
#include "api/ProxyVersions.h"
#include "api/account/session.hpp"
#include "app/AppearanceSettings.h"
#include "session/Session.h"
#include "storage/ProxyProfiles.h"
#include <QHash>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QQmlEngine>
#include <QQmlNetworkAccessManagerFactory>
#include <QSize>
#include <QString>
#include <QTimer>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

struct AppConfig;
class AndroidCallService;
class ApiClient;
class MediaDiagnostics;
class AudioEngine;
class CallBackend;
class QNetworkAccessManager;
class AuthManager;
class AvatarTintProvider;
class AvatarImages;
class EncryptedCache;
class SecretStore;
class CallEngine;
class Keybinds;
class LanguageSettings;
class LocalMedia;
class LogExporter;
class Notices;
class OverlaySettings;
class QQmlApplicationEngine;
class QQuickWindow;
class QWindow;
class ServerRoute;
class ServerSelection;
class SleepBlocker;
class SystemTray;
class UpdateManager;
class VideoSinks;
namespace driscord::telemetry {
    class Uploader;
}

namespace network {
    class QmlNetworkFactory final : public QQmlNetworkAccessManagerFactory {
    public:
        explicit QmlNetworkFactory(const std::shared_ptr<ServerRoute>& route);
        QNetworkAccessManager* create(QObject* parent) override;

    private:
        std::shared_ptr<ServerRoute> m_route;
    };
} // namespace network

class Application : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Application)
    QML_UNCREATABLE("Owned by Application")
    Q_PROPERTY(Session* session READ session NOTIFY sessionChanged)
    Q_PROPERTY(Screen screen READ screen NOTIFY screenChanged)
    Q_PROPERTY(QString pendingInvite READ pendingInvite NOTIFY pendingInviteChanged)
    Q_PROPERTY(double membersWidth READ membersWidth WRITE setMembersWidth NOTIFY membersWidthChanged)
    Q_PROPERTY(double uiScale READ uiScale WRITE setUiScale NOTIFY uiScaleChanged)
    Q_PROPERTY(AppearanceSettings* appearance READ appearance CONSTANT)
    Q_PROPERTY(bool serverSelectionAvailable READ serverSelectionAvailable NOTIFY serverOptionsChanged)
    Q_PROPERTY(QString serverSelection READ serverSelection WRITE setServerSelection NOTIFY serverSelectionChanged)
    Q_PROPERTY(QVariantList serverOptions READ serverOptions NOTIFY serverOptionsChanged)
    Q_PROPERTY(ProxyVersions* proxyVersions READ proxyVersions CONSTANT FINAL)
    Q_PROPERTY(CallProxyCheck* callProxyCheck READ callProxyCheck CONSTANT FINAL)
    Q_PROPERTY(QVariantList savedProxies READ savedProxies NOTIFY callProxyChanged)
    Q_PROPERTY(QString proxyStorageError READ proxyStorageError NOTIFY callProxyChanged)
    Q_PROPERTY(QVariantMap callProxySettings READ callProxySettings NOTIFY callProxyChanged)
    Q_PROPERTY(bool softwareRendering READ softwareRendering NOTIFY softwareRenderingChanged)
public:
    enum class Screen
    {
        Restoring,
        Login,
        Main,
    };
    Q_ENUM(Screen)

    Application(const AppConfig& config, const QString& apiBaseUrl, QObject* parent = nullptr);
    Application(const AppConfig& config,
                const QString& apiBaseUrl,
                driscord::account::TokenSession::Storage storage,
                QObject* parent = nullptr);
    ~Application() override;

    static std::optional<QString> parseApiBaseUrl(const QString& text);

    Session* session() const;
    AuthManager* auth() const;
    LocalMedia* media() const;
    QString apiBaseUrl() const;
    Screen screen() const;
    QString pendingInvite() const;
    double membersWidth() const;
    void setMembersWidth(double width);
    QSize mainWindowSize() const;
    void watchMainWindow(QWindow& window);
    double uiScale() const;
    void setUiScale(double scale);
    AppearanceSettings* appearance() const;
    bool serverSelectionAvailable() const;
    QString serverSelection() const;
    void setServerSelection(const QString& id);
    QVariantList serverOptions() const;
    QVariantMap callProxySettings() const;
    QVariantList savedProxies() const;
    QString proxyStorageError() const;
    Q_INVOKABLE QString removeCallProxy(const QString& id);
    ProxyVersions* proxyVersions() const { return m_proxyVersions; }
    CallProxyCheck* callProxyCheck() const;
    Q_INVOKABLE QString checkCallProxy(const QVariantMap& settings, const QString& username, const QString& password);
    Q_INVOKABLE QString saveCallProxy(const QVariantMap& settings, const QString& username, const QString& password);
    bool softwareRendering() const;
    void setSoftwareRendering(bool value);
    Q_INVOKABLE void checkServerAvailability();
    void receiveInvite(const QString& code);
    Q_INVOKABLE void clearPendingInvite();
    Q_INVOKABLE void signIn();
    Q_INVOKABLE bool backgroundCall();
    Q_INVOKABLE QVariantMap serverLayout(int serverId) const;
    Q_INVOKABLE void saveServerLayout(int serverId, const QVariantMap& layout);

    void exposeToQml(QQmlApplicationEngine& engine);
    void startBackgroundTasks();
    void acknowledgeStartupUpdate();
    void watchRenderAdapter(QQuickWindow& window);
    void shutdown();

signals:
    void sessionChanged();
    void screenChanged();
    void pendingInviteChanged();
    void membersWidthChanged();
    void uiScaleChanged();
    void serverSelectionChanged();
    void serverOptionsChanged();
    void callProxyChanged();
    void softwareRenderingChanged();
    void showRequested();
    void callRequested();

private:
    struct RenderAdapterRelay;
    Application(const AppConfig& config,
                const QString& apiBaseUrl,
                std::optional<driscord::account::TokenSession::Storage> storage,
                QObject* parent);
    void shutdown(bool notify);
    void onAuthChanged();
    void onRestoreFailed();
    void startSession();
    void endSession();
    void setScreen(Screen screen);
    void routeReady();
    void serverAddressChanged();
    void restoreCallProxy();
    void resumeAuthAfterUpdate();
    void verifyStartupCompatibility();
    void
    finishStartupCompatibility(quint64 request, const std::optional<QString>& minimum, std::chrono::seconds maxAge);
    void admitAuthRequest(std::function<void()> submit);
    void flushLayoutSaves();
    CallBackend* callBackend() const;
    AudioEngine* audio() const;
    VideoSinks* videoSinks() const;

    const QString m_apiBaseUrl;
    const QString m_activityRuntimeDirectory;
    const bool m_allowUnsignedActivityRuntimes;
    const bool m_prepareUpdatesBeforeAuth;
    const std::shared_ptr<ServerRoute> m_serverRoute;
    const QString m_serverSettingsGroup;
    ProxyProfiles m_proxyProfiles;
    QVariantMap m_callProxySettings;
    ProxyVersions* m_proxyVersions;
    ProxyManager* m_proxyManager;
    CallProxyCheck* m_callProxyCheck;
    LanguageSettings* m_languageSettings;
    AppearanceSettings* m_appearance;
    QNetworkAccessManager* m_network;
    ServerSelection* m_servers;
    ApiClient* m_api;
    SecretStore* m_secrets;
    qint64 m_cacheUserId = 0;
    EncryptedCache* m_cache;
    AvatarImages* m_avatarImages;
    AuthManager* m_auth;
#ifdef Q_OS_WASM
    struct BrowserMedia;
    std::unique_ptr<BrowserMedia> m_browserMedia;
#else
    CallEngine* m_engine;
#endif
    AvatarTintProvider* m_avatarTint;
    Keybinds* m_keybinds;
    LogExporter* m_logs;
    QTimer* m_telemetryTimer = nullptr;
    std::shared_ptr<driscord::telemetry::Uploader> m_telemetry;
    std::unique_ptr<MediaDiagnostics> m_mediaDiagnostics;
    Notices* m_notices;
    UpdateManager* m_updates;
    SystemTray* m_tray;
    SleepBlocker* m_sleepBlocker;
    OverlaySettings* m_overlaySettings;
    AndroidCallService* m_androidCallService;
    Session* m_session = nullptr;
    Screen m_screen = Screen::Restoring;
    enum class Restore
    {
        WaitingForRoute,
        WaitingForUpdates,
        Started
    };
    Restore m_restore = Restore::WaitingForRoute;
    quint64 m_compatibilityRequest = 0;
    std::shared_ptr<driscord::api::Transfer> m_compatibilityTransfer;
    std::chrono::steady_clock::time_point m_compatibilityFreshUntil;
    QString m_refreshMinimum;
    std::function<void()> m_authWhenReady;
    QString m_pendingInvite;
    QSize m_pendingMainWindowSize;
    double m_membersWidth = 0.0;
    double m_uiScale = 1.0;
    bool m_membersWidthDirty = false;
    QHash<int, QVariantMap> m_pendingServerLayouts;
    mutable QHash<int, QVariantMap> m_serverLayoutCache;
    QTimer m_layoutSaveTimer{this};
    bool m_softwareRendering = false;
    bool m_shutdown = false;
    std::shared_ptr<RenderAdapterRelay> m_renderRelay;
    std::vector<QMetaObject::Connection> m_renderConnections;
    QPointer<QQmlEngine> m_qmlEngine;
    network::QmlNetworkFactory m_qmlNetwork;
};
