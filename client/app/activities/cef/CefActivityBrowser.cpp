#include "activities/cef/CefActivityBrowser.h"
#include "activities/ActivityBridge.h"
#include "activities/ActivityBrowserPolicy.h"
#include "activities/ActivitySession.h"
#include "activities/authorization/ActivityAuthorization.h"
#include "activities/cef/ActivityVideoFrame.h"
#include "activities/cef/CefActivityFrames.h"
#include "activities/cef/CefActivityRuntime.h"
#include "activities/cef/CefActivityRuntime_p.h"
#include "config.hpp"
#include "media/media_config.hpp"

#include <QClipboard>
#include <QCoreApplication>
#include <QDebug>
#include <QDesktopServices>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFocusEvent>
#include <QGuiApplication>
#include <QImage>
#include <QInputMethod>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QKeySequence>
#include <QList>
#include <QMimeDatabase>
#include <QMimeType>
#include <QMouseEvent>
#include <QPointer>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QScopeGuard>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QWheelEvent>
#include <QWindow>
#include <QtMath>
#include <algorithm>
#include <charconv>
#include <cstring>
#include <functional>
#include <limits>
#include <mutex>
#include <optional>
#include <utility>

#if defined(DRISCORD_CEF_ACTIVITIES)
#include "activities/cef/CefActivityGpuFrames.h"
#include "activities/cef/CefActivityKeyboard.h"
#include "include/cef_client.h"
#include "include/cef_context_menu_handler.h"
#include "include/cef_cookie.h"
#include "include/cef_dialog_handler.h"
#include "include/cef_display_handler.h"
#include "include/cef_download_handler.h"
#include "include/cef_jsdialog_handler.h"
#include "include/cef_keyboard_handler.h"
#include "include/cef_load_handler.h"
#include "include/cef_permission_handler.h"
#include "include/cef_process_message.h"
#include "include/cef_render_handler.h"
#include "include/cef_request_context.h"
#include "include/cef_request_context_handler.h"
#include "include/cef_request_handler.h"
#include "include/cef_resource_request_handler.h"
#include "include/cef_response.h"
#include "include/cef_shared_memory_region.h"
#include "include/wrapper/cef_message_router.h"
#endif

namespace {
#if defined(DRISCORD_CEF_ACTIVITIES)
    class SessionCookieVisitor final : public CefCookieVisitor {
    public:
        explicit SessionCookieVisitor(std::function<void(QJsonArray)> completion)
            : completion_(std::move(completion)) {}
        ~SessionCookieVisitor() override { deliver(); }

        bool Visit(const CefCookie& cookie, int count, int total, bool&) override {
            if (count < 0 || total > 128 || cookies_.size() >= 128) {
                cookies_ = {};
                deliver();
                return false;
            }
            double expires = -1.0;
            if (cookie.has_expires) {
                CefTime expiration;
                expires = cef_time_from_basetime(cookie.expires, &expiration) ? expiration.GetDoubleT() : 0.0;
            }
            const QJsonObject value{
                {QStringLiteral("name"), QString::fromStdString(CefString(&cookie.name).ToString())},
                {QStringLiteral("value"), QString::fromStdString(CefString(&cookie.value).ToString())},
                {QStringLiteral("domain"), QString::fromStdString(CefString(&cookie.domain).ToString())},
                {QStringLiteral("path"), QString::fromStdString(CefString(&cookie.path).ToString())},
                {QStringLiteral("expires"), expires},
                {QStringLiteral("secure"), cookie.secure != 0},
                {QStringLiteral("httpOnly"), cookie.httponly != 0},
            };
            bytes_ += QJsonDocument(value).toJson(QJsonDocument::Compact).size();
            if (bytes_ > 256 * 1024) {
                cookies_ = {};
                deliver();
                return false;
            }
            cookies_.append(value);
            if (count + 1 >= total)
                deliver();
            return true;
        }

    private:
        void deliver() {
            auto completion = std::exchange(completion_, {});
            if (completion)
                completion(std::exchange(cookies_, {}));
        }
        std::function<void(QJsonArray)> completion_;
        QJsonArray cookies_;
        qsizetype bytes_ = 0;
        IMPLEMENT_REFCOUNTING(SessionCookieVisitor);
    };

    QString origin(const QUrl& url) {
        QUrl value;
        value.setScheme(url.scheme());
        value.setHost(url.host());
        const auto port = url.port();
        if (!((url.scheme() == QLatin1StringView("https") && port == 443) ||
              (url.scheme() == QLatin1StringView("http") && port == 80)))
            value.setPort(port);
        return value.toString(QUrl::FullyEncoded);
    }

    QString jsonString(const QString& text) {
        const auto json = QJsonDocument(QJsonArray{text}).toJson(QJsonDocument::Compact);
        return QString::fromUtf8(json.mid(1, json.size() - 2));
    }

    struct FullscreenDocumentPolicy {
        enum class State
        {
            Waiting,
            Verified
        };
        std::mutex mutex;
        std::uint64_t generation = 1;
        State state = State::Waiting;
        void beginDocument() {
            const std::lock_guard lock(mutex);
            ++generation;
            state = State::Waiting;
        }
        std::uint64_t currentGeneration() {
            const std::lock_guard lock(mutex);
            return generation;
        }
        void verify(std::uint64_t responseGeneration) {
            const std::lock_guard lock(mutex);
            if (generation == responseGeneration)
                state = State::Verified;
        }
        bool verified() {
            const std::lock_guard lock(mutex);
            return state == State::Verified;
        }
    };

    class FullscreenResponse final : public CefResourceRequestHandler {
    public:
        FullscreenResponse(std::shared_ptr<FullscreenDocumentPolicy> policy,
                           std::uint64_t generation,
                           CefRefPtr<CefRequest> request)
            : policy_(std::move(policy))
            , generation_(generation)
            , requestUrl_(request->GetURL().ToString())
            , requestId_(request->GetIdentifier()) {}
        bool OnResourceResponse(CefRefPtr<CefBrowser>,
                                CefRefPtr<CefFrame> frame,
                                CefRefPtr<CefRequest> request,
                                CefRefPtr<CefResponse> response) override {
            if (!frame || !frame->IsMain() || request->GetResourceType() != RT_MAIN_FRAME ||
                request->GetIdentifier() != requestId_ || request->GetURL().ToString() != requestUrl_ ||
                response->GetStatus() < 200 || response->GetStatus() >= 300)
                return false;
            CefResponse::HeaderMap headers;
            response->GetHeaderMap(headers);
            QString permissionsPolicy;
            int count = 0;
            for (const auto& [name, value] : headers) {
                if (QString::fromStdString(name.ToString())
                        .compare(QStringLiteral("Permissions-Policy"), Qt::CaseInsensitive) == 0) {
                    ++count;
                    permissionsPolicy = QString::fromStdString(value.ToString());
                }
            }
            if (count == 1 && activityFullscreenResponseAllowed(permissionsPolicy))
                policy_->verify(generation_);
            return false;
        }

    private:
        std::shared_ptr<FullscreenDocumentPolicy> policy_;
        std::uint64_t generation_;
        std::string requestUrl_;
        std::uint64_t requestId_;
        IMPLEMENT_REFCOUNTING(FullscreenResponse);
    };
#endif
} // namespace

struct CefActivityBrowser::Impl {
    explicit Impl(CefActivityBrowser& owner)
        : owner(owner) {
        cookiePoll.setInterval(500);
        QObject::connect(&cookiePoll, &QTimer::timeout, &owner, [this] { pollCookies(); });
        QObject::connect(&mediaPoll, &QTimer::timeout, &owner, [this] { preview(); });
#if defined(DRISCORD_CEF_ACTIVITIES)
        for (auto* timer : {&viewPaintRetry, &popupPaintRetry}) {
            timer->setSingleShot(true);
            timer->setInterval(driscord::client_config::kCefGpuRetryInterval);
        }
        QObject::connect(&viewPaintRetry, &QTimer::timeout, &owner, [this] {
            if (browser && !closing && presented())
                browser->GetHost()->Invalidate(PET_VIEW);
        });
        QObject::connect(&popupPaintRetry, &QTimer::timeout, &owner, [this] {
            if (browser && !closing && presented())
                browser->GetHost()->Invalidate(PET_POPUP);
        });
#endif
    }
    ~Impl();
    void create();
    void close();
    void resetContext();
    void stopPollingAndRequests(bool closingContext);
    void clearMediaStream(bool forgetFrames);
    void synchronize();
    void synchronizeBrowserState();
    void reconcileMediaDemand();
    void schedulePreview();
    bool rendererReadyForMedia() const;
    void logAudioState(const char* reason);
    void synchronizeAudioMute();
    void videoSourceChanged();
    void preview();
    bool mediaRequested() const;
    bool pixelsRequested() const;
    void fail(const QString& message);
    void reportGpuImportFailure(std::uint64_t contextGeneration, const QString& message);
    bool current() const;
    bool presented() const;
    void setHasFrame(bool value);
    void setFullscreen(bool value);
    void exitFullscreen();
    void cancelFileDialog();
    void pollCookies();

    CefActivityBrowser& owner;
    QTimer cookiePoll{&owner};
    QTimer mediaPoll{&owner};
    quint64 mediaRequest = 0;
    quint64 nextMediaRequest = 0;
    quint64 mediaDocument = 0;
    QElapsedTimer mediaRequestClock;
    QElapsedTimer videoFrameClock;
    double videoFrameTokens = 2;
    QSize videoResolution{activity_video::kDefaultWidth, activity_video::kDefaultHeight};
    int videoFps = activity_video::kDefaultFps;
    qint64 mediaRevision = -1;
    bool mediaPixels = false;
    bool previewScheduled = false;
    quint64 videoSequence = 0;
    bool uiPresented = false;
    bool rawVideoTrack = false;
    QStringList visualIdentity;
    std::optional<bool> reportedAudioMute;
    driscord::media::BgraVideoFrameView lastVideoFrame;
    quint64 videoSource = 0;
    quint64 cookieRequestId = 0;
    quint64 nextCookieRequestId = 0;
    QPointer<ActivitySession> activities;
    QPointer<ActivityBridge> bridge;
    QPointer<ActivityAuthorization> authorization;
    QMetaObject::Connection authorizationConnection;
    QMetaObject::Connection windowChangedConnection;
    QList<QMetaObject::Connection> windowConnections;
    QList<QMetaObject::Connection> ancestorConnections;
    QPointer<QWindow> videoWindow;
    QList<QMetaObject::Connection> videoWindowConnections;
    QMetaObject::Connection publishConnection;
    QList<QMetaObject::Connection> mediaConnections;
    QColor background{Qt::black};
    QString error;
    QString navigation;
    QUrl url;
    QUrl displayedUrl;
    bool muted = true;
    bool closing = false;
    bool starting = false;
    std::uint64_t startupGeneration = 0;
    bool hasFrame = false;
    bool fullscreen = false;
    bool sharedTextureEnabled = false;
    QRectF cursorRectangle{0, 0, 1, 20};
    std::optional<QRect> geometry;
    std::optional<bool> visible;
    std::optional<QPointF> globalPosition;
    std::optional<int> windowlessFrameRate;
    qreal devicePixelRatio = 0;
    CefActivityFrames frames;

    void watchAncestors() {
        for (const auto& connection : std::as_const(ancestorConnections)) QObject::disconnect(connection);
        ancestorConnections.clear();
        for (QQuickItem* ancestor = owner.parentItem(); ancestor; ancestor = ancestor->parentItem()) {
            ancestorConnections
                << QObject::connect(ancestor, &QQuickItem::xChanged, &owner, &CefActivityBrowser::synchronize)
                << QObject::connect(ancestor, &QQuickItem::yChanged, &owner, &CefActivityBrowser::synchronize)
                << QObject::connect(ancestor, &QQuickItem::parentChanged, &owner, [this] {
                       watchAncestors();
                       owner.synchronize();
                   });
        }
    }
#if defined(DRISCORD_CEF_ACTIVITIES)
    QTimer viewPaintRetry{&owner};
    QTimer popupPaintRetry{&owner};
    class Client;
    CefRefPtr<Client> client;
    CefRefPtr<CefBrowser> browser;
    CefRefPtr<CefFileDialogCallback> fileCallback;
    QString fileRequestId;
    QString fileNavigation;
    std::uint64_t fileDocumentGeneration = 0;
    void publish(const QString& message);
    CefMouseEvent mouse(const QPointF& point, Qt::KeyboardModifiers modifiers) const;
    void key(QKeyEvent* event, bool release);
#endif
#if defined(DRISCORD_CEF_LIFECYCLE_TEST)
    CefRefPtr<CefMessageRouterBrowserSide> testRouter;
    int previewScheduleCount = 0;
    int previewRunCount = 0;
#endif
};

bool CefActivityBrowser::Impl::current() const {
    return !closing && error.isEmpty() &&
           (authorization ? authorization->active() : activities && bridge && activities->bridge() == bridge);
}

bool CefActivityBrowser::Impl::presented() const {
    return current() && owner.isVisible() && owner.window() && owner.window()->isVisible() &&
           owner.window()->visibility() != QWindow::Minimized;
}

bool CefActivityBrowser::Impl::mediaRequested() const {
    return pixelsRequested() ||
           (current() && !authorization && activities->connected() && activities->pictureInPicture() && videoWindow &&
            videoWindow->isVisible() && videoWindow->visibility() != QWindow::Minimized);
}

bool CefActivityBrowser::Impl::pixelsRequested() const {
    return current() && !authorization && activities->connected() &&
           (activities->videoSurfaceRequested() || activities->previewRequested());
}

void CefActivityBrowser::Impl::setHasFrame(bool value) {
    if (std::exchange(hasFrame, value) != value)
        emit owner.hasFrameChanged();
}

void CefActivityBrowser::Impl::setFullscreen(bool value) {
    if (std::exchange(fullscreen, value) != value)
        emit owner.fullscreenChanged();
}

void CefActivityBrowser::Impl::exitFullscreen() {
#if defined(DRISCORD_CEF_ACTIVITIES)
    if (browser && browser->GetHost()->IsFullscreen())
        browser->GetHost()->ExitFullscreen(true);
#endif
    setFullscreen(false);
}

void CefActivityBrowser::Impl::cancelFileDialog() {
#if defined(DRISCORD_CEF_ACTIVITIES)
    if (!fileCallback)
        return;
    const auto callback = std::exchange(fileCallback, nullptr);
    const auto requestId = std::exchange(fileRequestId, {});
    fileNavigation.clear();
    fileDocumentGeneration = 0;
    callback->Cancel();
    emit owner.fileDialogFinished(requestId);
#endif
}

void CefActivityBrowser::Impl::clearMediaStream(bool forgetFrames) {
    if (forgetFrames && activities && !navigation.isEmpty())
        activities->forgetVideoFrames(bridge, navigation);
    mediaRequest = 0;
    videoSequence = 0;
    videoSource = 0;
    lastVideoFrame = {};
    rawVideoTrack = false;
    previewScheduled = false;
}

void CefActivityBrowser::Impl::stopPollingAndRequests(bool closingContext) {
#if defined(DRISCORD_CEF_ACTIVITIES)
    viewPaintRetry.stop();
    popupPaintRetry.stop();
#endif
    cookiePoll.stop();
    mediaPoll.stop();
    cookieRequestId = 0;
    if (closingContext)
        ++nextCookieRequestId;
    clearMediaStream(closingContext);
    cancelFileDialog();
}

void CefActivityBrowser::Impl::fail(const QString& message) {
    if (closing || !error.isEmpty())
        return;
    error = message;
    stopPollingAndRequests(false);
    exitFullscreen();
#if defined(DRISCORD_CEF_ACTIVITIES)
    if (browser) {
        browser->StopLoad();
        browser->GetHost()->SetAudioMuted(true);
        if (cefActivityUsesOsr())
            browser->GetHost()->WasHidden(true);
    }
#endif
    if (!authorization && activities && bridge) {
        QTimer::singleShot(0,
                           &owner,
                           [item = QPointer<CefActivityBrowser>(&owner),
                            session = activities,
                            failedBridge = bridge,
                            navigation = activities->previewNavigation(),
                            message] {
                               if (!item || !session || !failedBridge || item->m_impl->authorization ||
                                   item->m_impl->activities != session || item->m_impl->bridge != failedBridge ||
                                   item->m_impl->error != message || session->bridge() != failedBridge ||
                                   session->previewNavigation() != navigation)
                                   return;
                               session->browserFailed();
                           });
    }
    qWarning().noquote() << "[cef-activities]" << message;
    emit owner.errorChanged();
}

void CefActivityBrowser::Impl::reportGpuImportFailure(std::uint64_t contextGeneration, const QString& message) {
    if (frames.contextGeneration() != contextGeneration)
        return;
    fail(message);
}

#if defined(DRISCORD_CEF_ACTIVITIES)
class CefActivityBrowser::Impl::Client final
    : public CefClient
    , public CefLifeSpanHandler
    , public CefRequestHandler
    , public CefLoadHandler
    , public CefRenderHandler
    , public CefDisplayHandler
    , public CefContextMenuHandler
    , public CefPermissionHandler
    , public CefDownloadHandler
    , public CefDialogHandler
    , public CefJSDialogHandler
    , public CefKeyboardHandler
    , public CefMessageRouterBrowserSide::Handler {
public:
    explicit Client(CefActivityBrowser& owner, CefRefPtr<CefMessageRouterBrowserSide> customRouter = nullptr)
        : owner(&owner)
        , router(customRouter ? std::move(customRouter) : CefMessageRouterBrowserSide::Create(CefMessageRouterConfig()))
        , registeredUrl(owner.m_impl->url.toString(QUrl::FullyEncoded).toStdString()) {
        if (router) {
            router->AddHandler(this, false);
            handlerRegistered = true;
        }
    }
    // CEF may release the final Client reference on a worker thread.
    // RemoveHandler() is UI-thread-affine and runs exclusively in detachRouter().
    ~Client() override = default;

    void detachRouter() {
        if (handlerRegistered && router) {
            router->RemoveHandler(this);
            handlerRegistered = false;
        }
        subscription = nullptr;
        subscriptionId = 0;
    }

    CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
    CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
    CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
    CefRefPtr<CefRenderHandler> GetRenderHandler() override { return this; }
    CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
    CefRefPtr<CefContextMenuHandler> GetContextMenuHandler() override { return this; }
    CefRefPtr<CefPermissionHandler> GetPermissionHandler() override { return this; }
    CefRefPtr<CefDownloadHandler> GetDownloadHandler() override { return this; }
    CefRefPtr<CefDialogHandler> GetDialogHandler() override { return this; }
    CefRefPtr<CefJSDialogHandler> GetJSDialogHandler() override { return this; }
    CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override { return this; }
    CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler(CefRefPtr<CefBrowser>,
                                                                   CefRefPtr<CefFrame> frame,
                                                                   CefRefPtr<CefRequest> request,
                                                                   bool navigation,
                                                                   bool,
                                                                   const CefString&,
                                                                   bool&) override {
        // This callback runs on CEF's IO thread. Only immutable request data and
        // the short, generation-guarded response-policy state are accessed here.
        if (!navigation || !frame || !frame->IsMain() || request->GetResourceType() != RT_MAIN_FRAME ||
            request->GetURL().ToString() != registeredUrl)
            return nullptr;
        return new FullscreenResponse(documentPolicy, documentPolicy->currentGeneration(), request);
    }
    bool trusted(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame) const {
        return owner && !owner->m_impl->authorization && owner->m_impl->current() && frame && frame->IsMain() &&
               frame->IsValid() && browser->GetMainFrame() &&
               frame->GetIdentifier() == browser->GetMainFrame()->GetIdentifier() &&
               QUrl(QString::fromStdString(frame->GetURL().ToString()), QUrl::StrictMode) == owner->m_impl->url;
    }
    void OnAfterCreated(CefRefPtr<CefBrowser> browser) override {
        registerCefActivityBrowser(browser);
        if (!cefActivitiesReady())
            return; // Registration already requested closure during shutdown.
        if (!owner || !owner->m_impl->current()) {
            browser->GetHost()->CloseBrowser(true);
            return;
        }
        auto& self = *owner->m_impl;
        self.browser = browser;
        self.windowlessFrameRate.reset();
        browser->GetHost()->SetAudioMuted(self.muted);
        self.reportedAudioMute.reset();
        self.logAudioState("created");
        if (self.authorization && !self.authorization->browserSessionCookieUrl().isEmpty()) {
            self.cookiePoll.start();
            self.pollCookies();
        }
        self.synchronize();
    }
    void OnBeforeClose(CefRefPtr<CefBrowser> browser) override {
        if (router)
            router->OnBeforeClose(browser);
        detachRouter();
        unregisterCefActivityBrowser(browser);
        const QPointer<CefActivityBrowser> item = std::exchange(owner, nullptr);
        if (!item)
            return;
        const bool isActiveClient = item->m_impl->client == this;
        if (!isActiveClient)
            return;
        auto& self = *item->m_impl;
        self.browser = nullptr;
        self.client = nullptr;
        self.windowlessFrameRate.reset();
        QObject::disconnect(self.publishConnection);
        const auto generation = self.frames.resetContext();
        item->update();
        self.stopPollingAndRequests(true);
        // Finishing the file dialog can destroy the item or replace its context.
        if (item && item->m_impl->frames.contextGeneration() == generation)
            item->m_impl->setFullscreen(false);
    }
    bool OnBeforeBrowse(CefRefPtr<CefBrowser> browser,
                        CefRefPtr<CefFrame> frame,
                        CefRefPtr<CefRequest> request,
                        bool,
                        bool) override {
        if (!owner || !owner->m_impl->current())
            return true;
        auto& self = *owner->m_impl;
        const QUrl target(QString::fromStdString(request->GetURL().ToString()), QUrl::StrictMode);
        if (self.authorization) {
            if (frame->IsMain() && self.authorization->isCallback(target)) {
                self.authorization->complete(target);
                return true;
            }
            if (!self.authorization->allowsNavigation(target)) {
                if (frame->IsMain())
                    self.fail(QStringLiteral("The authorization address was rejected"));
                return true;
            }
            return false;
        }
        if (!frame->IsMain()) {
            if (!self.activities->acceptNavigation(target, false))
                return true;
            router->OnBeforeBrowse(browser, frame);
            return false;
        }
        if (initial && target == self.url) {
            initial = false;
            router->OnBeforeBrowse(browser, frame);
            return false;
        }
        if (!self.activities->acceptNavigation(target, true))
            return true;
        if (!owner || !owner->m_impl->current())
            return true;
        self.cancelFileDialog();
        if (!owner || !owner->m_impl->current())
            return true;
        self.exitFullscreen();
        if (!owner || !owner->m_impl->current())
            return true;
        documentPolicy->beginDocument();
        router->OnBeforeBrowse(browser, frame);
        self.clearMediaStream(true);
        self.navigation = self.activities->previewNavigation();
        committed = false;
        subscription = nullptr;
        subscriptionId = 0;
        pendingSerial = 0;
        boundSerial = 0;
        boundFrame.clear();
        return false;
    }
    bool OnBeforePopup(CefRefPtr<CefBrowser>,
                       CefRefPtr<CefFrame>,
                       int,
                       const CefString& target,
                       const CefString&,
                       cef_window_open_disposition_t,
                       bool gesture,
                       const CefPopupFeatures&,
                       CefWindowInfo&,
                       CefRefPtr<CefClient>&,
                       CefBrowserSettings&,
                       CefRefPtr<CefDictionaryValue>&,
                       bool*) override {
        if (owner && owner->m_impl->current() && gesture && owner->isVisible() && owner->window() &&
            owner->window()->isVisible() && owner->window()->visibility() != QWindow::Minimized) {
            auto& self = *owner->m_impl;
            const QUrl url(QString::fromStdString(target.ToString()), QUrl::StrictMode);
            if (self.authorization) {
                if (self.authorization->allowsNavigation(url))
                    self.browser->GetMainFrame()->LoadURL(target);
            } else if (self.activities->allowExternalOpen(url, self.bridge))
                QDesktopServices::openUrl(url);
        }
        return true;
    }
    bool OnOpenURLFromTab(CefRefPtr<CefBrowser> browser,
                          CefRefPtr<CefFrame>,
                          const CefString& target,
                          cef_window_open_disposition_t,
                          bool gesture) override {
        if (!owner || !owner->m_impl->presented() || !gesture)
            return true;
        auto& self = *owner->m_impl;
        const QUrl url(QString::fromStdString(target.ToString()), QUrl::StrictMode);
        if (self.authorization) {
            if (self.authorization->allowsNavigation(url))
                browser->GetMainFrame()->LoadURL(target);
        } else if (self.activities->allowExternalOpen(url, self.bridge)) {
            QDesktopServices::openUrl(url);
        }
        return true;
    }
    void OnLoadStart(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, TransitionType) override {
        if (owner && frame->IsMain())
            owner->m_impl->synchronizeAudioMute();
        if (owner && owner->m_impl->authorization && frame->IsMain()) {
            auto& self = *owner->m_impl;
            const QUrl target(QString::fromStdString(frame->GetURL().ToString()), QUrl::StrictMode);
            if (self.authorization->isCallback(target))
                self.authorization->complete(target);
            return;
        }
        if (!trusted(browser, frame))
            return;
        committed = true;
        bind(browser, frame);
        owner->m_impl->setHasFrame(false);
    }
    void OnLoadingStateChange(CefRefPtr<CefBrowser>, bool, bool, bool) override {
        if (owner)
            owner->m_impl->synchronizeAudioMute();
    }
    void bind(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame) {
        if (!committed || !pendingSerial || !trusted(browser, frame))
            return;
        const auto id = frame->GetIdentifier().ToString();
        if (id == boundFrame && pendingSerial <= boundSerial)
            return;
        boundFrame = id;
        boundSerial = pendingSerial;
        pendingSerial = 0;
        const auto message = CefProcessMessage::Create("driscord.cef.bind");
        message->GetArgumentList()->SetString(0, std::to_string(boundSerial));
        message->GetArgumentList()->SetString(1, owner->m_impl->navigation.toStdString());
        frame->SendProcessMessage(PID_RENDERER, message);
        owner->m_impl->mediaRequest = 0;
        owner->m_impl->schedulePreview();
    }
    bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                  CefRefPtr<CefFrame> frame,
                                  CefProcessId source,
                                  CefRefPtr<CefProcessMessage> message) override {
        if (source == PID_RENDERER && message->GetName() == "driscord.cef.video.frame") {
            const auto region = message->GetSharedMemoryRegion();
            if (!region || region->Size() < sizeof(activity_video::FrameHeader))
                return true;

            activity_video::FrameHeader header;
            std::memcpy(&header, region->Memory(), sizeof(header));
            if (header.magic != activity_video::kMagic || header.version != activity_video::kVersion ||
                header.has_source > 1 || header.paused > 1 || header.raw_track > 1 ||
                (!header.has_source && header.bytes))
                return true;

            const auto ack = qScopeGuard([&] {
                const auto reply = CefProcessMessage::Create("driscord.cef.video.ack");
                reply->GetArgumentList()->SetString(0, std::to_string(header.context));
                reply->GetArgumentList()->SetString(1, std::to_string(header.stream));
                reply->GetArgumentList()->SetString(2, std::to_string(header.sequence));
                frame->SendProcessMessage(PID_RENDERER, reply);
            });
            if (!owner || !committed || !trusted(browser, frame) || boundFrame != frame->GetIdentifier().ToString() ||
                boundSerial != header.context)
                return true;

            auto& self = *owner->m_impl;
            if (!self.mediaRequested() || !self.mediaRequest || header.stream != self.mediaRequest ||
                header.sequence <= self.videoSequence || header.revision != self.activities->previewRevision() ||
                self.mediaDocument != documentPolicy->currentGeneration() ||
                self.navigation != self.activities->previewNavigation() ||
                region->Size() != sizeof(header) + header.bytes)
                return true;

            if (header.bytes ? (!activity_video::valid_size(header.width, header.height) ||
                                header.width > unsigned(self.videoResolution.width()) ||
                                header.height > unsigned(self.videoResolution.height()) ||
                                header.bytes != std::uint64_t(header.width) * header.height * 4)
                             : (header.width || header.height))
                return true;

            for (double value : header.rect)
                if (!qIsFinite(value))
                    return true;
            for (double value : header.viewport)
                if (!qIsFinite(value) || value <= 0 || value > 65536)
                    return true;

            self.videoSequence = header.sequence;
            if (self.rawVideoTrack != bool(header.raw_track)) {
                self.rawVideoTrack = header.raw_track;
                QTimer::singleShot(0, owner, [item = owner] {
                    if (item)
                        item->m_impl->synchronize();
                });
            }
            self.mediaRequestClock.restart();
            self.activities->submitVideoRect(self.bridge,
                                             self.navigation,
                                             header.revision,
                                             QRectF(header.rect[0] * owner->width() / header.viewport[0],
                                                    header.rect[1] * owner->height() / header.viewport[1],
                                                    header.rect[2] * owner->width() / header.viewport[0],
                                                    header.rect[3] * owner->height() / header.viewport[1]));
            if (!self.pixelsRequested())
                return true;
            if (self.videoSource != header.source) {
                self.videoSource = header.source;
                self.lastVideoFrame = {};
                if (!header.bytes)
                    self.activities->submitVideoFrame(self.bridge, self.navigation, header.revision, {});
            }
            if (!header.bytes) {
                if (!header.has_source) {
                    self.lastVideoFrame = {};
                    self.activities->submitVideoFrame(self.bridge, self.navigation, header.revision, {});
                } else if (header.paused && self.lastVideoFrame.data)
                    self.activities->submitVideoFrame(self.bridge,
                                                      self.navigation,
                                                      header.revision,
                                                      self.lastVideoFrame);
                return true;
            }

            const int fps = self.videoFps ? self.videoFps : activity_video::kMaxFps;
            if (self.videoFrameClock.isValid())
                self.videoFrameTokens =
                    std::min(2.0, self.videoFrameTokens + double(self.videoFrameClock.nsecsElapsed()) * fps / 1e9);
            self.videoFrameClock.restart();
            if (self.videoFrameTokens < (header.paused ? 0 : 1))
                return true;

            self.videoFrameTokens -= 1;
            auto retained = std::make_shared<CefRefPtr<CefSharedMemoryRegion>>(region);
            self.lastVideoFrame = {
                .data = static_cast<const std::uint8_t*>(region->Memory()) + sizeof(header),
                .stride = int(header.width) * 4,
                .width = int(header.width),
                .height = int(header.height),
                .timestamp_us = self.videoFrameClock.msecsSinceReference() * 1000,
                .keep_alive = std::move(retained),
            };
            self.activities->submitVideoFrame(self.bridge, self.navigation, header.revision, self.lastVideoFrame);
            return true;
        }
        if (source == PID_RENDERER && message->GetName() == "driscord.cef.context") {
            if (!trusted(browser, frame))
                return true;
            const auto value = message->GetArgumentList()->GetString(0).ToString();
            uint64_t serial = 0;
            const auto result = std::from_chars(value.data(), value.data() + value.size(), serial);
            if (result.ec == std::errc{} && result.ptr == value.data() + value.size()) {
                pendingSerial = serial;
                bind(browser, frame);
            }
            return true;
        }
        return router && router->OnProcessMessageReceived(browser, frame, source, message);
    }
    bool OnQuery(CefRefPtr<CefBrowser> browser,
                 CefRefPtr<CefFrame> frame,
                 int64_t id,
                 const CefString& request,
                 bool persistent,
                 CefRefPtr<CefMessageRouterBrowserSide::Callback> callback) override {
        if (!trusted(browser, frame) || !committed || frame->GetIdentifier().ToString() != boundFrame)
            return false;
        const auto bytes = request.ToString();
        // The JSON envelope escapes the already serialized application JSON.
        // Its size bound includes that escaping; ActivityBridge validates the
        // decoded application message against the protocol's actual limit.
        constexpr auto mediaBytes = (driscord::media::kRemotePreviewJpegMaxBytes + 2) / 3 * 4 + 4096;
        if (bytes.size() > std::max<size_t>(driscord::activity_config::kCommandBytes * 4, mediaBytes))
            return false;
        const auto data = QJsonDocument::fromJson(QByteArray::fromStdString(bytes)).object();
        auto& self = *owner->m_impl;
        if (data.value(QStringLiteral("navigation")).toString() != self.navigation ||
            self.activities->previewNavigation() != self.navigation)
            return false;
        if (data.value(QStringLiteral("kind")) == QLatin1StringView("media-frame") && !persistent) {
            if (!self.mediaRequest ||
                data.value(QStringLiteral("request")).toString() != QString::number(self.mediaRequest))
                return false;
            self.mediaRequest = 0;
            callback->Success("{}");
            if (bytes.size() > mediaBytes || !self.mediaRequested() ||
                self.mediaDocument != documentPolicy->currentGeneration() ||
                data.value(QStringLiteral("revision")).toString() !=
                    QString::number(self.activities->previewRevision()))
                return true;
            const auto rect = data.value(QStringLiteral("rect")).toArray();
            const auto viewport = data.value(QStringLiteral("viewport")).toArray();
            if (rect.size() == 4 && viewport.size() == 2 && viewport[0].toDouble() > 0 && viewport[1].toDouble() > 0 &&
                std::ranges::all_of(rect, [](const auto& value) { return value.isDouble(); })) {
                const auto xScale = self.owner.width() / viewport[0].toDouble();
                const auto yScale = self.owner.height() / viewport[1].toDouble();
                self.activities->submitVideoRect(self.bridge,
                                                 self.navigation,
                                                 self.activities->previewRevision(),
                                                 QRectF(rect[0].toDouble() * xScale,
                                                        rect[1].toDouble() * yScale,
                                                        rect[2].toDouble() * xScale,
                                                        rect[3].toDouble() * yScale));
            }
            self.activities->submitPreview(self.bridge,
                                           self.navigation,
                                           self.activities->previewRevision(),
                                           data.value(QStringLiteral("image")).toString());
            return true;
        }
        if (bytes.size() > driscord::activity_config::kCommandBytes * 4)
            return false;
        if (data.value(QStringLiteral("kind")) == QLatin1StringView("subscribe") && persistent) {
            if (subscription)
                return false;
            subscription = callback;
            subscriptionId = id;
            return true;
        }
        const auto message = data.value(QStringLiteral("message"));
        if (data.value(QStringLiteral("kind")) != QLatin1StringView("request") || persistent || !message.isString())
            return false;
        self.bridge->relay(self.navigation, origin(self.url), message.toString());
        callback->Success("{}");
        return true;
    }
    void OnQueryCanceled(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int64_t id) override {
        if (id == subscriptionId) {
            subscription = nullptr;
            subscriptionId = 0;
        }
    }
    void
    OnRenderProcessTerminated(CefRefPtr<CefBrowser> browser, TerminationStatus, int code, const CefString&) override {
        if (router)
            router->OnRenderProcessTerminated(browser);
        subscription = nullptr;
        subscriptionId = 0;
        committed = false;
        if (owner)
            owner->m_impl->fail(QStringLiteral("The CEF activity renderer stopped (%1)").arg(code));
    }
    bool OnSelectClientCertificate(CefRefPtr<CefBrowser>,
                                   bool,
                                   const CefString&,
                                   int,
                                   const X509CertificateList&,
                                   CefRefPtr<CefSelectClientCertificateCallback> callback) override {
        callback->Select(nullptr);
        return true;
    }
    void GetViewRect(CefRefPtr<CefBrowser>, CefRect& rect) override {
        rect = CefRect(0, 0, owner ? qMax(1, qCeil(owner->width())) : 1, owner ? qMax(1, qCeil(owner->height())) : 1);
    }
    bool GetScreenInfo(CefRefPtr<CefBrowser> browser, CefScreenInfo& info) override {
        info.device_scale_factor = owner && owner->window() ? owner->window()->devicePixelRatio() : 1;
        CefRect rect;
        GetViewRect(browser, rect);
        info.rect = rect;
        info.available_rect = rect;
        info.depth = 24;
        info.depth_per_component = 8;
        return true;
    }
    void frameUpdated(PaintElementType type, int width, int height) {
        owner->update();
        // Ignore popups, pre-navigation paints and the 1x1 surface before layout.
        if (committed && type == PET_VIEW && width > 1 && height > 1)
            owner->m_impl->setHasFrame(true);
    }
    void OnPaint(CefRefPtr<CefBrowser>,
                 PaintElementType type,
                 const RectList&,
                 const void* buffer,
                 int width,
                 int height) override {
        if (!owner || !owner->m_impl->presented())
            return;
        auto& self = *owner->m_impl;
#if !defined(Q_OS_LINUX)
        if (self.sharedTextureEnabled) {
            self.fail(QStringLiteral("CEF did not provide GPU frames"));
            return;
        }
#endif
        const auto copy =
            QImage(static_cast<const uchar*>(buffer), width, height, QImage::Format_ARGB32_Premultiplied).copy();
        self.frames.setCpuFrame(type == PET_POPUP, copy);
        frameUpdated(type, copy.width(), copy.height());
    }
    void OnAcceleratedPaint(CefRefPtr<CefBrowser>,
                            PaintElementType type,
                            const RectList&,
                            const CefAcceleratedPaintInfo& info) override {
        if (!owner || !owner->m_impl->presented())
            return;
        auto& self = *owner->m_impl;
        const auto& rect = info.extra.visible_rect;
#if defined(Q_OS_WIN)
        void* source = info.shared_texture_handle;
#elif defined(Q_OS_MACOS)
        void* source = info.shared_texture_io_surface;
#else
        void* source =
            const_cast<cef_accelerated_paint_info_t*>(static_cast<const cef_accelerated_paint_info_t*>(&info));
#endif
        auto frame = copyCefActivityGpuFrame(source, QRect(rect.x, rect.y, rect.width, rect.height));
        if (!frame) {
            self.fail(frame.error());
            return;
        }
        auto& retry = type == PET_POPUP ? self.popupPaintRetry : self.viewPaintRetry;
        if (!*frame) {
            if (!retry.isActive())
                retry.start();
            return;
        }
        retry.stop();
        self.frames.setGpuFrame(type == PET_POPUP, std::move(*frame));
        frameUpdated(type, rect.width, rect.height);
    }
    void OnPopupShow(CefRefPtr<CefBrowser>, bool show) override {
        if (!owner || show)
            return;
        owner->m_impl->frames.clearPopup();
        owner->update();
    }
    void OnPopupSize(CefRefPtr<CefBrowser>, const CefRect& rect) override {
        if (owner)
            owner->m_impl->frames.setPopupRect(QRect(rect.x, rect.y, rect.width, rect.height));
    }
    void
    OnImeCompositionRangeChanged(CefRefPtr<CefBrowser>, const CefRange& selection, const RectList& bounds) override {
        if (!owner || bounds.empty())
            return;
        const auto index = qMin<size_t>(selection.to, bounds.size() - 1);
        const auto& rect = bounds[index];
        owner->m_impl->cursorRectangle = QRectF(rect.x, rect.y, 1, qMax(1, rect.height));
        QGuiApplication::inputMethod()->update(Qt::ImCursorRectangle);
    }
    void OnFullscreenModeChange(CefRefPtr<CefBrowser> browser, bool fullscreen) override {
        if (!owner) {
            if (fullscreen)
                browser->GetHost()->ExitFullscreen(true);
            return;
        }
        auto& self = *owner->m_impl;
        if (fullscreen &&
            (!committed || !self.presented() || !trusted(browser, browser->GetMainFrame()) ||
             !documentPolicy->verified() || !self.activities->allowFullscreen(QUrl(origin(self.url)), self.bridge))) {
            browser->GetHost()->ExitFullscreen(true);
            self.setFullscreen(false);
            qWarning() << "[cef-activities] fullscreen rejected: presentation/origin/document policy is unavailable";
            return;
        }
        self.cancelFileDialog();
        self.setFullscreen(fullscreen);
    }
    bool OnPreKeyEvent(CefRefPtr<CefBrowser>, const CefKeyEvent& event, CefEventHandle, bool*) override {
        if (owner && owner->m_impl->fullscreen && event.type == KEYEVENT_RAWKEYDOWN && event.windows_key_code == 27) {
            owner->m_impl->exitFullscreen();
            return true;
        }
        return false;
    }
    bool OnConsoleMessage(CefRefPtr<CefBrowser>,
                          cef_log_severity_t severity,
                          const CefString& message,
                          const CefString& source,
                          int line) override {
        if (owner && !owner->m_impl->authorization && owner->m_impl->current() && severity >= LOGSEVERITY_WARNING)
            owner->m_impl->activities->browserConsoleMessage(1,
                                                             QString::fromStdString(message.ToString()),
                                                             line,
                                                             QString::fromStdString(source.ToString()));
        return true;
    }
    void OnAddressChange(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, const CefString& value) override {
        if (!owner || !frame || !frame->IsMain())
            return;
        const QPointer<CefActivityBrowser> guarded(owner);
        guarded->m_impl->displayedUrl = QUrl(QString::fromStdString(value.ToString()), QUrl::StrictMode);
        emit guarded->urlChanged();
        if (!guarded)
            return;
        auto& self = *guarded->m_impl;
        if (self.authorization && self.authorization->isCallback(self.displayedUrl))
            self.authorization->complete(self.displayedUrl);
    }
    bool GetAuthCredentials(CefRefPtr<CefBrowser>,
                            const CefString&,
                            bool,
                            const CefString&,
                            int,
                            const CefString&,
                            const CefString&,
                            CefRefPtr<CefAuthCallback>) override {
        return false;
    }
    bool OnCertificateError(CefRefPtr<CefBrowser>,
                            ErrorCode,
                            const CefString&,
                            CefRefPtr<CefSSLInfo>,
                            CefRefPtr<CefCallback>) override {
        return false;
    }
    void OnLoadError(CefRefPtr<CefBrowser>,
                     CefRefPtr<CefFrame> frame,
                     ErrorCode code,
                     const CefString&,
                     const CefString&) override {
        if (owner && frame->IsMain() && code != ERR_ABORTED)
            owner->m_impl->fail(QStringLiteral("The CEF activity page failed to load (%1)").arg(int(code)));
    }
    void OnBeforeContextMenu(CefRefPtr<CefBrowser>,
                             CefRefPtr<CefFrame>,
                             CefRefPtr<CefContextMenuParams>,
                             CefRefPtr<CefMenuModel> menu) override {
        menu->Clear();
    }
    bool OnRequestMediaAccessPermission(CefRefPtr<CefBrowser>,
                                        CefRefPtr<CefFrame>,
                                        const CefString&,
                                        uint32_t,
                                        CefRefPtr<CefMediaAccessCallback> callback) override {
        callback->Cancel();
        return true;
    }
    bool OnShowPermissionPrompt(CefRefPtr<CefBrowser>,
                                uint64_t,
                                const CefString&,
                                uint32_t,
                                CefRefPtr<CefPermissionPromptCallback> callback) override {
        callback->Continue(CEF_PERMISSION_RESULT_DENY);
        return true;
    }
    bool CanDownload(CefRefPtr<CefBrowser>, const CefString&, const CefString&) override { return false; }
    bool OnBeforeDownload(CefRefPtr<CefBrowser>,
                          CefRefPtr<CefDownloadItem>,
                          const CefString&,
                          CefRefPtr<CefBeforeDownloadCallback>) override {
        return true;
    }
    void OnDownloadUpdated(CefRefPtr<CefBrowser>,
                           CefRefPtr<CefDownloadItem>,
                           CefRefPtr<CefDownloadItemCallback> callback) override {
        callback->Cancel();
    }
    bool OnFileDialog(CefRefPtr<CefBrowser> browser,
                      FileDialogMode mode,
                      const CefString& title,
                      const CefString& defaultName,
                      const std::vector<CefString>& filters,
                      const std::vector<CefString>&,
                      const std::vector<CefString>&,
                      CefRefPtr<CefFileDialogCallback> callback) override {
        const bool acceptsText =
            std::any_of(filters.begin(), filters.end(), [](const auto& filter) { return filter == "text/plain"; });
        if (!owner || !owner->m_impl->presented() || !trusted(browser, browser->GetMainFrame()) ||
            !owner->m_impl->activities->canUseBrowserCapabilities(owner->m_impl->bridge) || mode != FILE_DIALOG_OPEN ||
            !acceptsText || owner->m_impl->fileCallback) {
            callback->Cancel();
            return true;
        }
        auto& self = *owner->m_impl;
        const auto nameFilter = QMimeDatabase().mimeTypeForName(QStringLiteral("text/plain")).filterString();
        if (nameFilter.isEmpty()) {
            callback->Cancel();
            return true;
        }
        self.fileCallback = callback;
        self.fileNavigation = self.navigation;
        self.fileDocumentGeneration = documentPolicy->currentGeneration();
        self.fileRequestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        emit owner->fileDialogRequested(self.fileRequestId,
                                        QString::fromStdString(title.ToString()),
                                        QString::fromStdString(defaultName.ToString()),
                                        {nameFilter});
        return true;
    }
    bool OnJSDialog(CefRefPtr<CefBrowser>,
                    const CefString&,
                    JSDialogType,
                    const CefString&,
                    const CefString&,
                    CefRefPtr<CefJSDialogCallback>,
                    bool& suppress) override {
        suppress = true;
        return false;
    }
    bool OnBeforeUnloadDialog(CefRefPtr<CefBrowser>,
                              const CefString&,
                              bool,
                              CefRefPtr<CefJSDialogCallback> callback) override {
        callback->Continue(!(owner && owner->m_impl->authorization), CefString());
        return true;
    }

    QPointer<CefActivityBrowser> owner;
    CefRefPtr<CefMessageRouterBrowserSide> router;
    CefRefPtr<CefMessageRouterBrowserSide::Callback> subscription;
    int64_t subscriptionId = 0;
    bool handlerRegistered = false;
    bool initial = true;
    bool committed = false;
    uint64_t boundSerial = 0;
    uint64_t pendingSerial = 0;
    std::string boundFrame;
    const std::string registeredUrl;
    std::shared_ptr<FullscreenDocumentPolicy> documentPolicy = std::make_shared<FullscreenDocumentPolicy>();
    IMPLEMENT_REFCOUNTING(Client);
};
#endif

CefActivityBrowser::Impl::~Impl() { close(); }

void CefActivityBrowser::Impl::close() {
    closing = true;
    starting = false;
    ++startupGeneration;
    stopPollingAndRequests(true);
    setFullscreen(false);
    QObject::disconnect(publishConnection);
#if defined(DRISCORD_CEF_ACTIVITIES)
    if (client)
        client->owner.clear();
    if (browser) {
        browser->GetHost()->SetAudioMuted(true);
        browser->StopLoad();
        browser->GetHost()->CloseBrowser(true);
    }
    browser = nullptr;
    client = nullptr;
#endif
}

void CefActivityBrowser::Impl::pollCookies() {
#if defined(DRISCORD_CEF_ACTIVITIES)
    if (!current() || !browser || !authorization || cookieRequestId)
        return;
    const auto scope = authorization->browserSessionCookieUrl();
    const auto generation = authorization->browserSessionGeneration();
    if (scope.isEmpty() || !generation)
        return;
    const auto context = browser->GetHost()->GetRequestContext();
    const auto manager = context ? context->GetCookieManager(nullptr) : nullptr;
    if (!manager)
        return;
    const auto requestId = ++nextCookieRequestId;
    cookieRequestId = requestId;
    const auto browserId = browser->GetIdentifier();
    const auto authorizationOwner = authorization;
    auto visitor = CefRefPtr<SessionCookieVisitor>(new SessionCookieVisitor(
        [item = QPointer<CefActivityBrowser>(&owner), authorizationOwner, requestId, browserId, generation](
            QJsonArray cookies) mutable {
            QMetaObject::invokeMethod(
                QCoreApplication::instance(),
                [item, authorizationOwner, requestId, browserId, generation, cookies = std::move(cookies)] {
                    if (!item)
                        return;
                    auto& self = *item->m_impl;
                    if (!self.current() || self.cookieRequestId != requestId ||
                        self.authorization != authorizationOwner || !self.browser ||
                        self.browser->GetIdentifier() != browserId)
                        return;
                    self.cookieRequestId = 0;
                    if (authorizationOwner && authorizationOwner->browserSessionGeneration() == generation)
                        authorizationOwner->submitBrowserSessionCookies(generation, cookies);
                },
                Qt::QueuedConnection);
        }));
    // The browser's per-authorization in-memory context is the only source.
    // URL scoping includes HttpOnly cookies; the trusted policy filters further.
    if (!manager->VisitUrlCookies(scope.toString(QUrl::FullyEncoded).toStdString(), true, visitor))
        cookieRequestId = 0;
#endif
}

void CefActivityBrowser::Impl::resetContext() {
    close();
    closing = false;
    navigation.clear();
    visualIdentity.clear();
    url.clear();
    displayedUrl.clear();
    emit owner.urlChanged();
    geometry.reset();
    visible.reset();
    globalPosition.reset();
    windowlessFrameRate.reset();
    devicePixelRatio = 0;
    frames.resetContext();
    setHasFrame(false);
    if (!error.isEmpty()) {
        error.clear();
        emit owner.errorChanged();
    }
    owner.update();
}

void CefActivityBrowser::Impl::videoSourceChanged() {
    const auto next = activities ? activities->videoSourceIdentity() : QStringList{};
    if (visualIdentity == next)
        return;
    visualIdentity = next;
    clearMediaStream(true);
    QTimer::singleShot(0, &owner, [this] { synchronize(); });
}

void CefActivityBrowser::Impl::create() {
#if defined(DRISCORD_CEF_ACTIVITIES)
    if (client || closing || starting || !current() || !owner.isComponentComplete() || !owner.window())
        return;
    url = authorization ? authorization->startUrl() : activities->browserUrl();
    const bool ready = cefActivitiesReady();
    const bool allowed = authorization ? authorization->allowsNavigation(url)
                         : ready       ? activities->acceptNavigation(url, true)
                                       : activities->allowsNavigation(url, true);
    if (!allowed) {
        fail(QStringLiteral("The CEF activity URL was rejected"));
        return;
    }
    if (!ready) {
        starting = true;
        const auto generation = startupGeneration;
        ensureCefActivities(
            &owner,
            [this, generation](const QString& errorMessage) {
                if (generation != startupGeneration)
                    return;
                starting = false;
                if (!current() || !owner.window())
                    return;
                if (!errorMessage.isEmpty())
                    fail(errorMessage);
                else
                    create();
            },
            [this, generation] {
                if (generation != startupGeneration)
                    return false;
                if (current() && owner.window())
                    return true;
                starting = false;
                return false;
            });
        return;
    }
    const QPointer<CefActivityBrowser> guard(&owner);
    displayedUrl = url;
    emit owner.urlChanged();
    if (!guard || !current() || !owner.window())
        return;
    CefRefPtr<CefDictionaryValue> info;
    if (!authorization) {
        navigation = activities->previewNavigation();
        QFile file(QStringLiteral(":/activities/relay-cef.js"));
        if (!file.open(QIODevice::ReadOnly)) {
            fail(QStringLiteral("The CEF activity relay is missing"));
            return;
        }
        auto relay = QString::fromUtf8(file.readAll());
        relay.replace(QStringLiteral("__DRISCORD_ORIGIN__"), jsonString(origin(url)));
        relay.replace(QStringLiteral("__DRISCORD_MESSAGE_LIMIT__"),
                      QString::number(driscord::activity_config::kCommandBytes));
        info = CefDictionaryValue::Create();
        info->SetString("activity_url", url.toString(QUrl::FullyEncoded).toStdString());
        info->SetString("activity_relay", relay.toStdString());
    }
    CefWindowInfo windowInfo;
    windowInfo.runtime_style = CEF_RUNTIME_STYLE_ALLOY;
    windowInfo.SetAsWindowless(0);
    const auto* rendererInterface = owner.window() ? owner.window()->rendererInterface() : nullptr;
    if (!cefActivityGpuDisabled() && rendererInterface) {
#if defined(Q_OS_WIN)
        sharedTextureEnabled = rendererInterface->graphicsApi() == QSGRendererInterface::Direct3D11;
#elif defined(Q_OS_MACOS)
        sharedTextureEnabled = rendererInterface->graphicsApi() == QSGRendererInterface::Metal;
#elif defined(Q_OS_LINUX)
        if (rendererInterface->graphicsApi() == QSGRendererInterface::OpenGL) {
            const auto prepared = prepareCefActivityGpuFrames();
            sharedTextureEnabled = prepared.has_value();
            if (!prepared)
                qWarning() << "[cef-activities] software OSR fallback:" << prepared.error();
        }
#endif
    }
    windowInfo.shared_texture_enabled = sharedTextureEnabled;
    CefBrowserSettings settings;
    settings.javascript_access_clipboard = STATE_DISABLED;
    settings.javascript_dom_paste = STATE_DISABLED;
    settings.background_color =
        CefColorSetARGB(background.alpha(), background.red(), background.green(), background.blue());
    if (cefActivityUsesOsr())
        settings.windowless_frame_rate = 60;
#if defined(DRISCORD_CEF_LIFECYCLE_TEST)
    client = new Client(owner, testRouter);
#else
    client = new Client(owner);
#endif
    if (!authorization)
        publishConnection = QObject::connect(bridge, &ActivityBridge::message, &owner, [this](const QString& value) {
            publish(value);
        });
    if (!beginCefActivityBrowserCreation()) {
        client->detachRouter();
        client = nullptr;
        fail(QStringLiteral("The CEF activity runtime is closing"));
        return;
    }
    // An empty cache path creates an in-memory profile. Give each activity its
    // own context so cookies/storage are never shared with another activity.
    // Its Accept-Language and navigator.languages follow the interface language.
    CefRequestContextSettings contextSettings;
    if (activities)
        CefString(&contextSettings.accept_language_list) =
            activities->browserLanguages().join(QLatin1Char(',')).toStdString();
    const auto context = CefRequestContext::CreateContext(contextSettings, nullptr);
    if (!context || !CefBrowserHost::CreateBrowser(windowInfo,
                                                   client,
                                                   url.toString(QUrl::FullyEncoded).toStdString(),
                                                   settings,
                                                   info,
                                                   context)) {
        cancelCefActivityBrowserCreation();
        client->detachRouter();
        client = nullptr;
        fail(QStringLiteral("The CEF activity browser could not be created"));
    }
#else
    if (owner.isComponentComplete())
        fail(QStringLiteral("CEF activities were not built"));
#endif
}

bool CefActivityBrowser::Impl::rendererReadyForMedia() const {
#if defined(DRISCORD_CEF_ACTIVITIES)
    if (!browser || !client || !client->committed || client->boundSerial == 0)
        return false;
    const auto frame = browser->GetMainFrame();
    return frame && client->trusted(browser, frame) && client->boundFrame == frame->GetIdentifier().ToString();
#else
    return false;
#endif
}

void CefActivityBrowser::Impl::schedulePreview() {
    if (previewScheduled || !mediaRequested() || !rendererReadyForMedia())
        return;
    previewScheduled = true;
#if defined(DRISCORD_CEF_LIFECYCLE_TEST)
    ++previewScheduleCount;
#endif
    QTimer::singleShot(0, &owner, [this, generation = frames.contextGeneration()] {
        if (!previewScheduled || frames.contextGeneration() != generation)
            return;
        previewScheduled = false;
        preview();
    });
}

void CefActivityBrowser::Impl::synchronizeBrowserState() {
    create();
#if defined(DRISCORD_CEF_ACTIVITIES)
    if (!browser || !owner.window())
        return;
    synchronizeAudioMute();
    logAudioState("synchronized");
    const int targetFrameRate = activities && activities->pictureInPicture() && videoFps > 0 ? videoFps : 60;
    if (windowlessFrameRate != targetFrameRate) {
        browser->GetHost()->SetWindowlessFrameRate(targetFrameRate);
        windowlessFrameRate = targetFrameRate;
    }
    const bool renderNeeded = presented() || (pixelsRequested() && !rawVideoTrack);
    if (!presented())
        cancelFileDialog();
    const auto rect = owner.mapRectToScene(QRectF(0, 0, owner.width(), owner.height())).toAlignedRect();
    const auto scale = owner.window()->devicePixelRatio();
    if (!geometry || geometry->size() != rect.size()) {
        // Responsive page layout may move the video. Input waits for fresh
        // geometry; independent source capture and monitor pixels stay live.
        if (activities)
            activities->submitVideoRect(bridge, navigation, activities->previewRevision(), {});
    }
    if (geometry != rect || devicePixelRatio != scale) {
        browser->GetHost()->NotifyScreenInfoChanged();
        browser->GetHost()->WasResized();
    }
    if (visible != renderNeeded)
        browser->GetHost()->WasHidden(!renderNeeded);
    if (presented() && !uiPresented)
        browser->GetHost()->Invalidate(PET_VIEW);
    uiPresented = presented();
    geometry = rect;
    visible = renderNeeded;
    devicePixelRatio = scale;
#endif
}

void CefActivityBrowser::Impl::reconcileMediaDemand() {
#if defined(DRISCORD_CEF_ACTIVITIES)
    if (!browser || !owner.window())
        return;
    if (mediaRequested()) {
        if (!mediaPoll.isActive())
            mediaPoll.start(1000);
        if (!mediaRequest || mediaRevision != activities->previewRevision() || mediaPixels != pixelsRequested())
            schedulePreview();
    } else {
        mediaPoll.stop();
        if (mediaPixels) {
            activities->forgetVideoFrames(bridge, navigation);
            mediaPixels = false;
        }
        if (mediaRequest && client && client->boundSerial) {
            if (const auto frame = browser->GetMainFrame()) {
                auto stop = CefProcessMessage::Create("driscord.cef.video.start");
                stop->GetArgumentList()->SetString(0, std::to_string(client->boundSerial));
                stop->GetArgumentList()->SetBool(6, false);
                frame->SendProcessMessage(PID_RENDERER, stop);
            }
        }
        clearMediaStream(false);
    }
#endif
}

void CefActivityBrowser::Impl::synchronize() {
    synchronizeBrowserState();
    reconcileMediaDemand();
}

void CefActivityBrowser::Impl::logAudioState(const char* reason) {
#if defined(DRISCORD_CEF_ACTIVITIES)
    if (!browser)
        return;
    const bool actual = browser->GetHost()->IsAudioMuted();
    if (reportedAudioMute == actual)
        return;
    reportedAudioMute = actual;
    LOG_INFO() << "[activity audio] event=" << reason << " pid=" << QCoreApplication::applicationPid()
               << " browser=" << browser->GetIdentifier() << " requested_muted=" << muted << " host_muted=" << actual
               << " auto_listen=" << (activities && activities->autoListen())
               << " listening=" << (activities && activities->audioListening())
               << " enabled=" << (activities && activities->audioEnabled())
               << " joined=" << (activities && activities->joined())
               << " pip=" << (activities && activities->pictureInPicture());
#else
    Q_UNUSED(reason);
#endif
}

void CefActivityBrowser::Impl::synchronizeAudioMute() {
#if defined(DRISCORD_CEF_ACTIVITIES)
    if (browser) {
        const bool requested = muted || !current();
        if (browser->GetHost()->IsAudioMuted() != requested) {
            browser->GetHost()->SetAudioMuted(requested);
            logAudioState("reconciled");
        }
    }
#endif
}

#if defined(DRISCORD_CEF_ACTIVITIES)
void CefActivityBrowser::Impl::publish(const QString& value) {
    if (current() && activities->previewNavigation() == navigation && client && client->subscription)
        client->subscription->Success(value.toStdString());
}

CefMouseEvent CefActivityBrowser::Impl::mouse(const QPointF& point, Qt::KeyboardModifiers modifiers) const {
    CefMouseEvent event;
    event.x = qRound(point.x());
    event.y = qRound(point.y());
    if (modifiers.testFlag(Qt::ShiftModifier))
        event.modifiers |= EVENTFLAG_SHIFT_DOWN;
#ifdef Q_OS_MACOS
    const bool swapControlAndMeta = !QCoreApplication::testAttribute(Qt::AA_MacDontSwapCtrlAndMeta);
    if (modifiers.testFlag(swapControlAndMeta ? Qt::MetaModifier : Qt::ControlModifier))
        event.modifiers |= EVENTFLAG_CONTROL_DOWN;
    if (modifiers.testFlag(swapControlAndMeta ? Qt::ControlModifier : Qt::MetaModifier))
        event.modifiers |= EVENTFLAG_COMMAND_DOWN;
#else
    if (modifiers.testFlag(Qt::ControlModifier))
        event.modifiers |= EVENTFLAG_CONTROL_DOWN;
    if (modifiers.testFlag(Qt::MetaModifier))
        event.modifiers |= EVENTFLAG_COMMAND_DOWN;
#endif
    if (modifiers.testFlag(Qt::AltModifier))
        event.modifiers |= EVENTFLAG_ALT_DOWN;
    const auto buttons = QGuiApplication::mouseButtons();
    if (buttons.testFlag(Qt::LeftButton))
        event.modifiers |= EVENTFLAG_LEFT_MOUSE_BUTTON;
    if (buttons.testFlag(Qt::RightButton))
        event.modifiers |= EVENTFLAG_RIGHT_MOUSE_BUTTON;
    if (buttons.testFlag(Qt::MiddleButton))
        event.modifiers |= EVENTFLAG_MIDDLE_MOUSE_BUTTON;
    return event;
}

void CefActivityBrowser::Impl::key(QKeyEvent* event, bool release) {
    if (!browser || !cefActivityUsesOsr())
        return;
    for (const auto& key : cefActivityKeyEvents(*event, release, mouse({}, event->modifiers()).modifiers))
        browser->GetHost()->SendKeyEvent(key);
    event->accept();
}
#endif

void CefActivityBrowser::Impl::preview() {
#if defined(DRISCORD_CEF_ACTIVITIES)
#if defined(DRISCORD_CEF_LIFECYCLE_TEST)
    ++previewRunCount;
#endif
    synchronizeBrowserState();
    if (!mediaRequested() || !rendererReadyForMedia())
        return;
    if (mediaRequest && mediaRevision == activities->previewRevision() && mediaPixels == pixelsRequested() &&
        mediaRequestClock.elapsed() <
            std::chrono::duration_cast<std::chrono::milliseconds>(driscord::client_config::kRequestTimeout).count())
        return;
    mediaRequest = ++nextMediaRequest;
    mediaDocument = client->documentPolicy->currentGeneration();
    mediaRevision = activities->previewRevision();
    mediaPixels = pixelsRequested();
    activities->forgetVideoFrames(bridge, navigation);
    videoSequence = 0;
    videoSource = 0;
    lastVideoFrame = {};
    videoFrameClock.invalidate();
    videoFrameTokens = 2;
    rawVideoTrack = false;
    synchronizeBrowserState();
    mediaRequestClock.start();
    const auto frame = browser->GetMainFrame();
    if (!frame)
        return;
    const auto start = CefProcessMessage::Create("driscord.cef.video.start");
    const auto values = start->GetArgumentList();
    values->SetString(0, std::to_string(client->boundSerial));
    values->SetString(1, std::to_string(mediaRequest));
    values->SetString(2, std::to_string(mediaRevision));
    values->SetInt(3, videoResolution.width());
    values->SetInt(4, videoResolution.height());
    values->SetInt(5, videoFps);
    values->SetBool(6, true);
    values->SetBool(7, mediaPixels);
    const auto identity = activities->videoSourceIdentity();
    values->SetString(8, identity[0].toStdString());
    values->SetString(9, identity[1].toStdString());
    values->SetString(10, identity[2].toStdString());
    frame->SendProcessMessage(PID_RENDERER, start);
#endif
}

CefActivityBrowser::CefActivityBrowser(QQuickItem* parent)
    : QQuickItem(parent)
    , m_impl(std::make_unique<Impl>(*this)) {
#if defined(DRISCORD_CEF_ACTIVITIES)
    setFlag(ItemHasContents);
#endif
    setFlag(ItemIsFocusScope);
    setFlag(ItemAcceptsInputMethod);
    setAcceptedMouseButtons(Qt::AllButtons);
    setAcceptHoverEvents(true);
    setActiveFocusOnTab(true);
    m_impl->windowChangedConnection =
        connect(this, &QQuickItem::windowChanged, this, [this](QQuickWindow* value) {
            for (const auto& connection : std::as_const(m_impl->windowConnections)) disconnect(connection);
            m_impl->windowConnections.clear();
            if (value) {
                m_impl->windowConnections
                    << connect(value, &QWindow::xChanged, this, &CefActivityBrowser::synchronize)
                    << connect(value, &QWindow::yChanged, this, &CefActivityBrowser::synchronize)
                    << connect(value, &QWindow::screenChanged, this, &CefActivityBrowser::synchronize)
                    << connect(value, &QWindow::visibilityChanged, this, &CefActivityBrowser::synchronize);
            }
            synchronize();
        });
}

CefActivityBrowser::~CefActivityBrowser() {
    // QQuickItem detaches from its window after this class's members die.
    // Stop callbacks into the pimpl before that base-class teardown begins.
    disconnect(m_impl->windowChangedConnection);
    for (const auto& connection : std::as_const(m_impl->windowConnections)) disconnect(connection);
    for (const auto& connection : std::as_const(m_impl->ancestorConnections)) disconnect(connection);
    for (const auto& connection : std::as_const(m_impl->videoWindowConnections)) disconnect(connection);
}

ActivitySession* CefActivityBrowser::activities() const { return m_impl->activities; }

void CefActivityBrowser::setActivities(ActivitySession* value) {
    if (m_impl->activities != value) {
        for (const auto& connection : std::as_const(m_impl->mediaConnections)) disconnect(connection);
        m_impl->mediaConnections.clear();
        m_impl->resetContext();
        m_impl->activities = value;
        if (value) {
            m_impl->mediaConnections
                << connect(value, &ActivitySession::previewRequestedChanged, this, &CefActivityBrowser::synchronize)
                << connect(value,
                           &ActivitySession::videoSurfaceRequestedChanged,
                           this,
                           &CefActivityBrowser::synchronize)
                << connect(value, &ActivitySession::changed, this, &CefActivityBrowser::synchronize);
            m_impl->mediaConnections << connect(value, &ActivitySession::videoChanged, this, [this] {
                m_impl->videoSourceChanged();
            });
            m_impl->videoSourceChanged();
        }
        emit activitiesChanged();
        synchronize();
    }
}

ActivityBridge* CefActivityBrowser::bridge() const { return m_impl->bridge; }

void CefActivityBrowser::setBridge(ActivityBridge* value) {
    if (m_impl->bridge != value) {
        m_impl->resetContext();
        m_impl->bridge = value;
        emit bridgeChanged();
        synchronize();
    }
}

ActivityAuthorization* CefActivityBrowser::authorization() const { return m_impl->authorization; }

void CefActivityBrowser::setAuthorization(ActivityAuthorization* value) {
    if (m_impl->authorization == value)
        return;
    QObject::disconnect(m_impl->authorizationConnection);
    m_impl->resetContext();
    m_impl->authorization = value;
    if (value) {
        m_impl->authorizationConnection = connect(
            value,
            &ActivityAuthorization::activeChanged,
            this,
            [this] {
                if (m_impl->authorization && m_impl->authorization->active())
                    synchronize();
                else
                    m_impl->close();
            },
            Qt::QueuedConnection);
    }
    emit authorizationChanged();
    synchronize();
}

QUrl CefActivityBrowser::url() const { return m_impl->displayedUrl; }
bool CefActivityBrowser::audioMuted() const { return m_impl->muted; }

void CefActivityBrowser::setAudioMuted(bool value) {
    const bool changed = std::exchange(m_impl->muted, value) != value;
    m_impl->synchronizeAudioMute();
    m_impl->logAudioState("requested");
    if (changed)
        emit audioMutedChanged();
}

QColor CefActivityBrowser::backgroundColor() const { return m_impl->background; }

void CefActivityBrowser::setBackgroundColor(const QColor& value) {
    if (m_impl->background != value) {
        m_impl->background = value;
        emit backgroundColorChanged();
    }
}

QString CefActivityBrowser::error() const { return m_impl->error; }
bool CefActivityBrowser::hasFrame() const { return m_impl->hasFrame; }
bool CefActivityBrowser::fullscreen() const { return m_impl->fullscreen; }
QWindow* CefActivityBrowser::videoWindow() const { return m_impl->videoWindow; }
QSize CefActivityBrowser::videoResolution() const { return m_impl->videoResolution; }
int CefActivityBrowser::videoFps() const { return m_impl->videoFps; }

void CefActivityBrowser::setVideoResolution(const QSize& size) {
    if (!activity_video::valid_size(size.width(), size.height()) || size == m_impl->videoResolution)
        return;

    m_impl->videoResolution = size;
    m_impl->mediaRevision = -1;
    emit videoProfileChanged();
    m_impl->preview();
}

void CefActivityBrowser::setVideoFps(int fps) {
    if ((fps != 0 && fps != 15 && fps != 30 && fps != 60) || fps == m_impl->videoFps)
        return;

    m_impl->videoFps = fps;
    m_impl->mediaRevision = -1;
    emit videoProfileChanged();
    m_impl->synchronize();
    m_impl->preview();
}

void CefActivityBrowser::setVideoWindow(QWindow* window) {
    if (m_impl->videoWindow == window)
        return;
    for (const auto& connection : std::as_const(m_impl->videoWindowConnections)) disconnect(connection);
    m_impl->videoWindowConnections.clear();
    m_impl->videoWindow = window;
    if (window) {
        m_impl->videoWindowConnections << connect(window,
                                                  &QWindow::visibilityChanged,
                                                  this,
                                                  &CefActivityBrowser::synchronize)
                                       << connect(window, &QObject::destroyed, this, [this] {
                                              emit videoWindowChanged();
                                              synchronize();
                                          });
    }
    emit videoWindowChanged();
    synchronize();
}

void CefActivityBrowser::clickVideo(const QPointF& normalizedPosition) {
#if defined(DRISCORD_CEF_ACTIVITIES)
    const auto presentation = m_impl->videoWindow;
    const auto session = m_impl->activities;
    if (!presentation || !presentation->isVisible() || presentation->visibility() == QWindow::Minimized || !session ||
        !session->pictureInPicture() || !m_impl->current() || !m_impl->browser || !m_impl->client ||
        !m_impl->client->committed || !session->canUseBrowserCapabilities(m_impl->bridge) ||
        !m_impl->client->trusted(m_impl->browser, m_impl->browser->GetMainFrame()) ||
        session->previewNavigation() != m_impl->navigation || !qIsFinite(normalizedPosition.x()) ||
        !qIsFinite(normalizedPosition.y()) || normalizedPosition.x() < 0 || normalizedPosition.x() >= 1 ||
        normalizedPosition.y() < 0 || normalizedPosition.y() >= 1)
        return;
    const auto rect = session->videoRect();
    if (rect.width() < 1 || rect.height() < 1)
        return;
    auto event = m_impl->mouse(
        QPointF(rect.x() + normalizedPosition.x() * rect.width(), rect.y() + normalizedPosition.y() * rect.height()),
        Qt::NoModifier);
    event.x = std::clamp(event.x, qCeil(rect.left()), qCeil(rect.right()) - 1);
    event.y = std::clamp(event.y, qCeil(rect.top()), qCeil(rect.bottom()) - 1);
    const auto browser = m_impl->browser;
    browser->GetHost()->SetFocus(true);
    event.modifiers |= EVENTFLAG_LEFT_MOUSE_BUTTON;
    browser->GetHost()->SendMouseClickEvent(event, MBT_LEFT, false, 1);
    event.modifiers &= ~EVENTFLAG_LEFT_MOUSE_BUTTON;
    browser->GetHost()->SendMouseClickEvent(event, MBT_LEFT, true, 1);
#else
    Q_UNUSED(normalizedPosition);
#endif
}

void CefActivityBrowser::exitFullscreen() { m_impl->exitFullscreen(); }

void CefActivityBrowser::acceptFileDialog(const QString& requestId, const QUrl& selectedFile) {
#if defined(DRISCORD_CEF_ACTIVITIES)
    auto& self = *m_impl;
    if (!self.fileCallback || self.fileRequestId != requestId)
        return;
    const auto path = selectedFile.toLocalFile();
    if (!self.presented() || self.navigation != self.fileNavigation ||
        self.activities->previewNavigation() != self.fileNavigation ||
        !self.activities->canUseBrowserCapabilities(self.bridge) || !self.browser || !self.client ||
        !self.client->trusted(self.browser, self.browser->GetMainFrame()) ||
        self.client->documentPolicy->currentGeneration() != self.fileDocumentGeneration || !selectedFile.isValid() ||
        !selectedFile.isLocalFile() || selectedFile.hasQuery() || selectedFile.hasFragment() || path.isEmpty() ||
        path.contains(QChar::Null) || !QFileInfo(path).isFile()) {
        self.cancelFileDialog();
        return;
    }
    const auto callback = std::exchange(self.fileCallback, nullptr);
    const auto completedId = std::exchange(self.fileRequestId, {});
    self.fileNavigation.clear();
    self.fileDocumentGeneration = 0;
    callback->Continue({path.toStdString()});
    emit fileDialogFinished(completedId);
#else
    Q_UNUSED(requestId);
    Q_UNUSED(selectedFile);
#endif
}

void CefActivityBrowser::rejectFileDialog(const QString& requestId) {
#if defined(DRISCORD_CEF_ACTIVITIES)
    if (m_impl->fileCallback && m_impl->fileRequestId == requestId)
        m_impl->cancelFileDialog();
#else
    Q_UNUSED(requestId);
#endif
}

void CefActivityBrowser::capturePreview() { m_impl->preview(); }

void CefActivityBrowser::componentComplete() {
    QQuickItem::componentComplete();
    m_impl->watchAncestors();
    synchronize();
}

void CefActivityBrowser::geometryChange(const QRectF& current, const QRectF& previous) {
    QQuickItem::geometryChange(current, previous);
    synchronize();
}

void CefActivityBrowser::itemChange(ItemChange change, const ItemChangeData& data) {
    QQuickItem::itemChange(change, data);
    if (change == ItemParentHasChanged || change == ItemSceneChange)
        m_impl->watchAncestors();
    if (change == ItemVisibleHasChanged || change == ItemSceneChange || change == ItemDevicePixelRatioHasChanged ||
        change == ItemParentHasChanged)
        synchronize();
}

void CefActivityBrowser::synchronize() { m_impl->synchronize(); }

QSGNode* CefActivityBrowser::updatePaintNode(QSGNode* old, UpdatePaintNodeData*) {
#if defined(DRISCORD_CEF_ACTIVITIES)
    return m_impl->frames
        .updateNode(old, window(), boundingRect(), [this](std::uint64_t generation, const QString& message) {
            QMetaObject::invokeMethod(
                this,
                [this, generation, message] { m_impl->reportGpuImportFailure(generation, message); },
                Qt::QueuedConnection);
        });
#else
    return old;
#endif
}

void CefActivityBrowser::focusInEvent(QFocusEvent* event) {
    QQuickItem::focusInEvent(event);
#if defined(DRISCORD_CEF_ACTIVITIES)
    if (m_impl->browser)
        m_impl->browser->GetHost()->SetFocus(true);
#endif
}

void CefActivityBrowser::focusOutEvent(QFocusEvent* event) {
    QQuickItem::focusOutEvent(event);
#if defined(DRISCORD_CEF_ACTIVITIES)
    if (m_impl->browser)
        m_impl->browser->GetHost()->SetFocus(false);
#endif
}

void CefActivityBrowser::mousePressEvent(QMouseEvent* event) {
    forceActiveFocus();
    m_impl->cursorRectangle.moveTopLeft(event->position());
#if defined(DRISCORD_CEF_ACTIVITIES)
    if (m_impl->browser && cefActivityUsesOsr())
        m_impl->browser->GetHost()->SendMouseClickEvent(m_impl->mouse(event->position(), event->modifiers()),
                                                        event->button() == Qt::RightButton    ? MBT_RIGHT
                                                        : event->button() == Qt::MiddleButton ? MBT_MIDDLE
                                                                                              : MBT_LEFT,
                                                        false,
                                                        1);
#endif
    event->accept();
}

void CefActivityBrowser::mouseReleaseEvent(QMouseEvent* event) {
#if defined(DRISCORD_CEF_ACTIVITIES)
    if (m_impl->browser && cefActivityUsesOsr())
        m_impl->browser->GetHost()->SendMouseClickEvent(m_impl->mouse(event->position(), event->modifiers()),
                                                        event->button() == Qt::RightButton    ? MBT_RIGHT
                                                        : event->button() == Qt::MiddleButton ? MBT_MIDDLE
                                                                                              : MBT_LEFT,
                                                        true,
                                                        1);
#endif
    event->accept();
}

void CefActivityBrowser::mouseMoveEvent(QMouseEvent* event) {
#if defined(DRISCORD_CEF_ACTIVITIES)
    if (m_impl->browser && cefActivityUsesOsr())
        m_impl->browser->GetHost()->SendMouseMoveEvent(m_impl->mouse(event->position(), event->modifiers()), false);
#endif
    event->accept();
}

void CefActivityBrowser::hoverMoveEvent(QHoverEvent* event) {
#if defined(DRISCORD_CEF_ACTIVITIES)
    if (m_impl->browser && cefActivityUsesOsr())
        m_impl->browser->GetHost()->SendMouseMoveEvent(m_impl->mouse(event->position(), event->modifiers()), false);
#endif
    event->accept();
}

void CefActivityBrowser::wheelEvent(QWheelEvent* event) {
#if defined(DRISCORD_CEF_ACTIVITIES)
    if (m_impl->browser && cefActivityUsesOsr()) {
        auto delta = event->angleDelta();
        if (event->phase() != Qt::NoScrollPhase && !event->pixelDelta().isNull())
            delta = event->pixelDelta();
        m_impl->browser->GetHost()->SendMouseWheelEvent(m_impl->mouse(event->position(), event->modifiers()),
                                                        delta.x(),
                                                        delta.y());
    }
#endif
    event->accept();
}

void CefActivityBrowser::keyPressEvent(QKeyEvent* event) {
#if defined(DRISCORD_CEF_ACTIVITIES)
#if defined(Q_OS_LINUX)
    if (m_impl->browser && m_impl->current() && cefActivityUsesOsr() &&
        QGuiApplication::platformName().startsWith(QStringLiteral("wayland")) && event->matches(QKeySequence::Paste)) {
        // CEF's X11 clipboard cannot read Qt's Wayland clipboard.
        const auto text = QGuiApplication::clipboard()->text();
        if (!text.isEmpty()) {
            const auto invalid = std::numeric_limits<uint32_t>::max();
            m_impl->browser->GetHost()->ImeCommitText(text.toStdString(), CefRange(invalid, invalid), 0);
        }
        event->accept();
        return;
    }
#endif
    m_impl->key(event, false);
#else
    QQuickItem::keyPressEvent(event);
#endif
}

void CefActivityBrowser::keyReleaseEvent(QKeyEvent* event) {
#if defined(DRISCORD_CEF_ACTIVITIES)
    m_impl->key(event, true);
#else
    QQuickItem::keyReleaseEvent(event);
#endif
}

void CefActivityBrowser::inputMethodEvent(QInputMethodEvent* event) {
#if defined(DRISCORD_CEF_ACTIVITIES)
    if (m_impl->browser && m_impl->current() && cefActivityUsesOsr()) {
        const auto host = m_impl->browser->GetHost();
        const auto invalid = std::numeric_limits<uint32_t>::max();
        const CefRange replacement(invalid, invalid);
        if (!event->commitString().isEmpty())
            host->ImeCommitText(event->commitString().toStdString(), replacement, 0);
        const auto text = event->preeditString();
        if (text.isEmpty()) {
            if (event->commitString().isEmpty())
                host->ImeCancelComposition();
        } else {
            uint32_t cursor = text.size();
            for (const auto& attribute : event->attributes())
                if (attribute.type == QInputMethodEvent::Cursor)
                    cursor = qBound(0, attribute.start, static_cast<int>(text.size()));
            CefCompositionUnderline underline;
            underline.range = CefRange(0, text.size());
            underline.color = CefColorSetARGB(255, 255, 255, 255);
            underline.style = CEF_CUS_SOLID;
            host->ImeSetComposition(text.toStdString(), {underline}, replacement, CefRange(cursor, cursor));
        }
        event->accept();
        return;
    }
#endif
    QQuickItem::inputMethodEvent(event);
}

QVariant CefActivityBrowser::inputMethodQuery(Qt::InputMethodQuery query) const {
#if defined(DRISCORD_CEF_ACTIVITIES)
    if (cefActivityUsesOsr()) {
        if (query == Qt::ImEnabled)
            return m_impl->current() && hasActiveFocus();
        if (query == Qt::ImCursorRectangle)
            return m_impl->cursorRectangle;
        if (query == Qt::ImHints)
            return static_cast<int>(Qt::ImhNone);
    }
#endif
    return QQuickItem::inputMethodQuery(query);
}

#if defined(DRISCORD_CEF_ACTIVITIES) && defined(DRISCORD_CEF_LIFECYCLE_TEST)
struct CefActivityBrowserTestPeer {
    static CefRefPtr<CefClient> attachBrowserClient(CefActivityBrowser& item,
                                                    const QUrl& url,
                                                    const QString& navigation,
                                                    CefRefPtr<CefMessageRouterBrowserSide> router);
    static void setTestRouter(CefActivityBrowser& item, CefRefPtr<CefMessageRouterBrowserSide> router);
    static void setFileDialogCallback(CefActivityBrowser& item,
                                      CefRefPtr<CefFileDialogCallback> callback,
                                      const QString& requestId);
    static void setFullscreenState(CefActivityBrowser& item, bool fullscreen);
    static bool hasClient(const CefActivityBrowser& item);
    static void detachClientOnCreationFailure(CefActivityBrowser& item);
    static void bindBrowserRenderer(CefActivityBrowser& item,
                                    CefRefPtr<CefBrowser> browser,
                                    CefRefPtr<CefFrame> frame,
                                    std::uint64_t serial);
    static void synchronizeBrowser(CefActivityBrowser& item);
    static void resetBrowserContext(CefActivityBrowser& item);
    static std::uint64_t browserContextGeneration(const CefActivityBrowser& item);
    static void deliverGpuImportFailure(CefActivityBrowser& item, std::uint64_t generation, const QString& message);
    static bool browserPreviewScheduled(const CefActivityBrowser& item);
    static int browserPreviewScheduleCount(const CefActivityBrowser& item);
    static int browserPreviewRunCount(const CefActivityBrowser& item);
    static void resetBrowserPreviewCounters(CefActivityBrowser& item);
};

CefRefPtr<CefClient> CefActivityBrowserTestPeer::attachBrowserClient(CefActivityBrowser& item,
                                                                     const QUrl& url,
                                                                     const QString& navigation,
                                                                     CefRefPtr<CefMessageRouterBrowserSide> router) {
    auto& impl = *item.m_impl;
    impl.url = url;
    impl.navigation = navigation;
    impl.client = new CefActivityBrowser::Impl::Client(item, std::move(router));
    return impl.client;
}

void CefActivityBrowserTestPeer::setTestRouter(CefActivityBrowser& item,
                                               CefRefPtr<CefMessageRouterBrowserSide> router) {
    item.m_impl->testRouter = std::move(router);
}

void CefActivityBrowserTestPeer::setFileDialogCallback(CefActivityBrowser& item,
                                                       CefRefPtr<CefFileDialogCallback> callback,
                                                       const QString& requestId) {
    item.m_impl->fileCallback = std::move(callback);
    item.m_impl->fileRequestId = requestId;
}

void CefActivityBrowserTestPeer::setFullscreenState(CefActivityBrowser& item, bool fullscreen) {
    item.m_impl->setFullscreen(fullscreen);
}

bool CefActivityBrowserTestPeer::hasClient(const CefActivityBrowser& item) { return item.m_impl->client != nullptr; }

void CefActivityBrowserTestPeer::detachClientOnCreationFailure(CefActivityBrowser& item) {
    auto& impl = *item.m_impl;
    if (impl.client) {
        impl.client->detachRouter();
        impl.client = nullptr;
    }
}

void CefActivityBrowserTestPeer::bindBrowserRenderer(CefActivityBrowser& item,
                                                     CefRefPtr<CefBrowser> browser,
                                                     CefRefPtr<CefFrame> frame,
                                                     std::uint64_t serial) {
    auto& impl = *item.m_impl;
    if (!impl.client)
        return;
    impl.client->committed = true;
    impl.client->pendingSerial = serial;
    impl.client->bind(std::move(browser), std::move(frame));
}

void CefActivityBrowserTestPeer::synchronizeBrowser(CefActivityBrowser& item) { item.m_impl->synchronize(); }
void CefActivityBrowserTestPeer::resetBrowserContext(CefActivityBrowser& item) { item.m_impl->resetContext(); }
std::uint64_t CefActivityBrowserTestPeer::browserContextGeneration(const CefActivityBrowser& item) {
    return item.m_impl->frames.contextGeneration();
}
void CefActivityBrowserTestPeer::deliverGpuImportFailure(CefActivityBrowser& item,
                                                         std::uint64_t generation,
                                                         const QString& message) {
    QMetaObject::invokeMethod(
        &item,
        [&item, generation, message] { item.m_impl->reportGpuImportFailure(generation, message); },
        Qt::QueuedConnection);
}
bool CefActivityBrowserTestPeer::browserPreviewScheduled(const CefActivityBrowser& item) {
    return item.m_impl->previewScheduled;
}
int CefActivityBrowserTestPeer::browserPreviewScheduleCount(const CefActivityBrowser& item) {
    return item.m_impl->previewScheduleCount;
}
int CefActivityBrowserTestPeer::browserPreviewRunCount(const CefActivityBrowser& item) {
    return item.m_impl->previewRunCount;
}
void CefActivityBrowserTestPeer::resetBrowserPreviewCounters(CefActivityBrowser& item) {
    item.m_impl->previewScheduleCount = 0;
    item.m_impl->previewRunCount = 0;
}
#endif
