#include "activities/Activities.h"
#include "activities/ActivityBridge.h"
#include "activities/ActivitySession.h"
#include "activities/cef/CefActivityBrowser.h"
#include "activities/cef/CefActivityRuntime.h"
#include "activities/cef/CefActivityRuntime_p.h"
#include "support/session_harness.h"

#include "include/cef_api_hash.h"
#include "include/cef_browser.h"
#include "include/cef_client.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_dialog_handler.h"
#include "include/cef_dom.h"
#include "include/cef_drag_data.h"
#include "include/cef_frame.h"
#include "include/cef_life_span_handler.h"
#include "include/cef_navigation_entry.h"
#include "include/cef_process_message.h"
#include "include/cef_registration.h"
#include "include/cef_urlrequest.h"
#include "include/cef_v8.h"
#include "include/wrapper/cef_message_router.h"

#include <QCoreApplication>
#include <QQuickWindow>
#include <QSemaphore>
#include <QThread>
#include <QUrl>
#include <QtTest>

#include <atomic>
#include <thread>
#include <vector>

namespace {
    std::atomic_int libraryLoads{0};
    QSemaphore finishPreparation;
} // namespace

std::expected<void, QString> loadCefLibrary(const QString&) {
    ++libraryLoads;
    if (QThread::isMainThread() || !finishPreparation.tryAcquire(1, 5000))
        return std::unexpected(QStringLiteral("Expected background preparation"));
    return {};
}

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

namespace cef_lifecycle_test {
    void installTestRuntime(bool osr, bool gpuDisabled);
    void setTestRuntimeClosing(bool closing);
    void resetTestRuntime();
    int pendingBrowserCount();
    std::size_t registeredBrowserCount();

#if defined(Q_OS_LINUX)
    void triggerSmokeGpuRetry(CefRefPtr<CefClient> client, CefRefPtr<CefBrowser> browser);
    bool smokeGpuRetryActive(CefRefPtr<CefClient> client);
#endif
} // namespace cef_lifecycle_test

namespace {
    class RecordingRouter final : public CefMessageRouterBrowserSide {
    public:
        explicit RecordingRouter(std::thread::id uiThread)
            : uiThread_(uiThread) {}

        bool AddHandler(Handler* handler, bool) override {
            ++addCount;
            if (std::this_thread::get_id() == uiThread_)
                ++addOnUiThread;
            else
                ++addOffUiThread;
            handler_ = handler;
            return true;
        }

        bool RemoveHandler(Handler* handler) override {
            ++removeCount;
            if (std::this_thread::get_id() == uiThread_)
                ++removeOnUiThread;
            else
                ++removeOffUiThread;
            if (handler_ == handler)
                handler_ = nullptr;
            return true;
        }

        void CancelPending(CefRefPtr<CefBrowser>, Handler*) override { ++cancelPendingCount; }
        int GetPendingCount(CefRefPtr<CefBrowser>, Handler*) override { return 0; }
        void OnBeforeClose(CefRefPtr<CefBrowser>) override { ++beforeCloseCount; }
        void OnRenderProcessTerminated(CefRefPtr<CefBrowser>) override {}
        void OnBeforeBrowse(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>) override {}
        bool OnProcessMessageReceived(CefRefPtr<CefBrowser>,
                                      CefRefPtr<CefFrame>,
                                      CefProcessId,
                                      CefRefPtr<CefProcessMessage>) override {
            return false;
        }

        std::thread::id uiThread_;
        Handler* handler_ = nullptr;
        std::atomic<int> addCount{0};
        std::atomic<int> addOnUiThread{0};
        std::atomic<int> addOffUiThread{0};
        std::atomic<int> removeCount{0};
        std::atomic<int> removeOnUiThread{0};
        std::atomic<int> removeOffUiThread{0};
        std::atomic<int> beforeCloseCount{0};
        std::atomic<int> cancelPendingCount{0};
    };

    class FakeBrowser;

    class FakeFrame final : public CefFrame {
    public:
        FakeFrame(FakeBrowser* browser, CefString id, CefString url, bool main = true)
            : browser_(browser)
            , id_(std::move(id))
            , url_(std::move(url))
            , main_(main) {}

        bool IsValid() override { return true; }
        void Undo() override {}
        void Redo() override {}
        void Cut() override {}
        void Copy() override {}
        void Paste() override {}
        void PasteAndMatchStyle() override {}
        void Delete() override {}
        void SelectAll() override {}
        void ViewSource() override {}
        void GetSource(CefRefPtr<CefStringVisitor>) override {}
        void GetText(CefRefPtr<CefStringVisitor>) override {}
        void LoadRequest(CefRefPtr<CefRequest>) override {}
        void LoadURL(const CefString& url) override { url_ = url; }
        void ExecuteJavaScript(const CefString&, const CefString&, int) override {}
        bool IsMain() override { return main_; }
        bool IsFocused() override { return true; }
        CefString GetName() override { return {}; }
        CefString GetIdentifier() override { return id_; }
        CefRefPtr<CefFrame> GetParent() override { return nullptr; }
        CefString GetURL() override { return url_; }
        CefRefPtr<CefBrowser> GetBrowser() override;
        CefRefPtr<CefV8Context> GetV8Context() override { return nullptr; }
        void VisitDOM(CefRefPtr<CefDOMVisitor>) override {}
        CefRefPtr<CefURLRequest> CreateURLRequest(CefRefPtr<CefRequest>, CefRefPtr<CefURLRequestClient>) override {
            return nullptr;
        }
        void SendProcessMessage(CefProcessId, CefRefPtr<CefProcessMessage> message) override {
            ++sentMessages;
            if (message)
                lastMessageName = message->GetName().ToString();
        }

        FakeBrowser* browser_ = nullptr;
        CefString id_;
        CefString url_;
        bool main_ = true;
        int sentMessages = 0;
        std::string lastMessageName;
        IMPLEMENT_REFCOUNTING(FakeFrame);
    };

    class FakeBrowserHost final : public CefBrowserHost {
    public:
        explicit FakeBrowserHost(FakeBrowser* browser)
            : browser_(browser) {}

        CefRefPtr<CefBrowser> GetBrowser() override;
        void CloseBrowser(bool force_close) override {
            ++closeCount;
            lastForceClose = force_close;
        }
        bool TryCloseBrowser() override { return true; }
        bool IsReadyToBeClosed() override { return false; }
        void SetFocus(bool) override {}
        CefWindowHandle GetWindowHandle() override { return {}; }
        CefWindowHandle GetOpenerWindowHandle() override { return {}; }
        int GetOpenerIdentifier() override { return 0; }
        bool HasView() override { return false; }
        CefRefPtr<CefClient> GetClient() override { return nullptr; }
        CefRefPtr<CefRequestContext> GetRequestContext() override { return nullptr; }
        bool CanZoom(cef_zoom_command_t) override { return false; }
        void Zoom(cef_zoom_command_t) override {}
        double GetDefaultZoomLevel() override { return 0.0; }
        double GetZoomLevel() override { return 0.0; }
        void SetZoomLevel(double) override {}
        void RunFileDialog(FileDialogMode,
                           const CefString&,
                           const CefString&,
                           const std::vector<CefString>&,
                           CefRefPtr<CefRunFileDialogCallback>) override {}
        void StartDownload(const CefString&) override {}
        void DownloadImage(const CefString&, bool, uint32_t, bool, CefRefPtr<CefDownloadImageCallback>) override {}
        void Print() override {}
        void PrintToPDF(const CefString&, const CefPdfPrintSettings&, CefRefPtr<CefPdfPrintCallback>) override {}
        void Find(const CefString&, bool, bool, bool) override {}
        void StopFinding(bool) override {}
        void
        ShowDevTools(const CefWindowInfo&, CefRefPtr<CefClient>, const CefBrowserSettings&, const CefPoint&) override {}
        void CloseDevTools() override {}
        bool HasDevTools() override { return false; }
        bool SendDevToolsMessage(const void*, size_t) override { return false; }
        int ExecuteDevToolsMethod(int, const CefString&, CefRefPtr<CefDictionaryValue>) override { return 0; }
        CefRefPtr<CefRegistration> AddDevToolsMessageObserver(CefRefPtr<CefDevToolsMessageObserver>) override {
            return nullptr;
        }
        void GetNavigationEntries(CefRefPtr<CefNavigationEntryVisitor>, bool) override {}
        void ReplaceMisspelling(const CefString&) override {}
        void AddWordToDictionary(const CefString&) override {}
        bool IsWindowRenderingDisabled() override { return true; }
        void WasResized() override {}
        void WasHidden(bool hidden) override { lastHidden = hidden; }
        void NotifyScreenInfoChanged() override {}
        void Invalidate(PaintElementType) override { ++invalidateCount; }
        void SendExternalBeginFrame() override {}
        void SendKeyEvent(const CefKeyEvent&) override {}
        void SendMouseClickEvent(const CefMouseEvent&, MouseButtonType, bool, int) override {}
        void SendMouseMoveEvent(const CefMouseEvent&, bool) override {}
        void SendMouseWheelEvent(const CefMouseEvent&, int, int) override {}
        void SendTouchEvent(const CefTouchEvent&) override {}
        void SendCaptureLostEvent() override {}
        void NotifyMoveOrResizeStarted() override {}
        int GetWindowlessFrameRate() override { return lastFrameRate; }
        void SetWindowlessFrameRate(int frame_rate) override {
            ++setFrameRateCount;
            lastFrameRate = frame_rate;
        }
        void ImeSetComposition(const CefString&,
                               const std::vector<CefCompositionUnderline>&,
                               const CefRange&,
                               const CefRange&) override {}
        void ImeCommitText(const CefString&, const CefRange&, int) override {}
        void ImeFinishComposingText(bool) override {}
        void ImeCancelComposition() override {}
        void DragTargetDragEnter(CefRefPtr<CefDragData>, const CefMouseEvent&, DragOperationsMask) override {}
        void DragTargetDragOver(const CefMouseEvent&, DragOperationsMask) override {}
        void DragTargetDragLeave() override {}
        void DragTargetDrop(const CefMouseEvent&) override {}
        void DragSourceEndedAt(int, int, DragOperationsMask) override {}
        void DragSourceSystemDragEnded() override {}
        CefRefPtr<CefNavigationEntry> GetVisibleNavigationEntry() override { return nullptr; }
        void SetAccessibilityState(cef_state_t) override {}
        void SetAutoResizeEnabled(bool, const CefSize&, const CefSize&) override {}
        void SetAudioMuted(bool muted) override { lastMuted = muted; }
        bool IsAudioMuted() override { return lastMuted; }
        bool IsFullscreen() override { return false; }
        void ExitFullscreen(bool) override {}
        bool CanExecuteChromeCommand(int) override { return false; }
        void ExecuteChromeCommand(int, cef_window_open_disposition_t) override {}
        bool IsRenderProcessUnresponsive() override { return false; }
        cef_runtime_style_t GetRuntimeStyle() override { return CEF_RUNTIME_STYLE_ALLOY; }
#if CEF_API_ADDED(CEF_EXPERIMENTAL)
        void SetAxViewportCollapse(bool) override {}
#endif

        FakeBrowser* browser_ = nullptr;
        int closeCount = 0;
        bool lastForceClose = false;
        int invalidateCount = 0;
        bool lastHidden = false;
        bool lastMuted = false;
        int setFrameRateCount = 0;
        int lastFrameRate = 30;
        IMPLEMENT_REFCOUNTING(FakeBrowserHost);
    };

    class FakeBrowser final : public CefBrowser {
    public:
        FakeBrowser(int id, const CefString& url)
            : id_(id)
            , host_(new FakeBrowserHost(this))
            , mainFrame_(new FakeFrame(this, "frame-" + std::to_string(id), url, true)) {}

        bool IsValid() override { return valid_; }
        CefRefPtr<CefBrowserHost> GetHost() override { return host_; }
        bool CanGoBack() override { return false; }
        void GoBack() override {}
        bool CanGoForward() override { return false; }
        void GoForward() override {}
        bool IsLoading() override { return false; }
        void Reload() override {}
        void ReloadIgnoreCache() override {}
        void StopLoad() override {}
        int GetIdentifier() override { return id_; }
        bool IsSame(CefRefPtr<CefBrowser> that) override { return that && that->GetIdentifier() == id_; }
        bool IsPopup() override { return false; }
        bool HasDocument() override { return true; }
        CefRefPtr<CefFrame> GetMainFrame() override { return mainFrame_; }
        CefRefPtr<CefFrame> GetFocusedFrame() override { return mainFrame_; }
        CefRefPtr<CefFrame> GetFrameByIdentifier(const CefString& id) override {
            return id == mainFrame_->GetIdentifier() ? mainFrame_ : nullptr;
        }
        CefRefPtr<CefFrame> GetFrameByName(const CefString&) override { return nullptr; }
        size_t GetFrameCount() override { return 1; }
        void GetFrameIdentifiers(std::vector<CefString>& ids) override { ids = {mainFrame_->GetIdentifier()}; }
        void GetFrameNames(std::vector<CefString>& names) override { names.clear(); }

        FakeBrowserHost& fakeHost() { return *host_; }
        FakeFrame& fakeMainFrame() { return *mainFrame_; }

        int id_ = 0;
        bool valid_ = true;
        CefRefPtr<FakeBrowserHost> host_;
        CefRefPtr<FakeFrame> mainFrame_;
        IMPLEMENT_REFCOUNTING(FakeBrowser);
    };

    CefRefPtr<CefBrowser> FakeFrame::GetBrowser() { return browser_; }
    CefRefPtr<CefBrowser> FakeBrowserHost::GetBrowser() { return browser_; }

    class FakeFileDialogCallback final : public CefFileDialogCallback {
    public:
        void Continue(const std::vector<CefString>&) override { ++continueCount; }
        void Cancel() override { ++cancelCount; }

        int continueCount = 0;
        int cancelCount = 0;
        IMPLEMENT_REFCOUNTING(FakeFileDialogCallback);
    };

    const QUrl kActivityUrl(QStringLiteral("https://activity.example/game/index.html"));
} // namespace

class CefActivityLifecycleTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QVERIFY(cef_api_hash(CEF_API_VERSION, 0) != nullptr); }
    void init() { cef_lifecycle_test::installTestRuntime(true, false); }
    void cleanup() { cef_lifecycle_test::resetTestRuntime(); }

    void pickerAndJoinSharePreparationWithoutOpeningACancelledView() {
        cef_lifecycle_test::resetTestRuntime();
        configureCefActivities(0, nullptr, nullptr, QStringLiteral(":/missing-cef-helper"), {});
        prepareCefActivities();
        QTRY_COMPARE(libraryLoads.load(), 1);
        QVERIFY(!cefActivitiesReady());

        QObject context;
        bool requested = true;
        bool cancelledViewOpened = false;
        ensureCefActivities(&context, [&](QString) { cancelledViewOpened = true; }, [&] { return requested; });
        requested = false;
        prepareCefActivities();
        QString error;
        ensureCefActivities(&context, [&](QString result) { error = result; });
        finishPreparation.release();
        QTRY_COMPARE(error, QStringLiteral("CEF helper unavailable"));
        QVERIFY(!cancelledViewOpened);
        QCOMPARE(libraryLoads.load(), 1);
        QVERIFY(!cefActivitiesReady());
    }

    void routerRemovedOnceOnUiThreadNotInClientDestructor() {
        const auto uiThread = std::this_thread::get_id();
        CefRefPtr<RecordingRouter> router(new RecordingRouter(uiThread));
        CefRefPtr<FakeBrowser> browser(new FakeBrowser(1, kActivityUrl.toString().toStdString()));

        CefRefPtr<CefClient> client;
        {
            CefActivityBrowser item;
            client =
                CefActivityBrowserTestPeer::attachBrowserClient(item, kActivityUrl, QStringLiteral("nav-1"), router);
            QCOMPARE(router->addCount.load(), 1);
            QCOMPARE(router->addOnUiThread.load(), 1);
            QCOMPARE(router->removeCount.load(), 0);

            client->GetLifeSpanHandler()->OnAfterCreated(browser);
            QCOMPARE(cef_lifecycle_test::registeredBrowserCount(), std::size_t{1});

            client->GetLifeSpanHandler()->OnBeforeClose(browser);
            QCOMPARE(router->beforeCloseCount.load(), 1);
            QCOMPARE(router->removeCount.load(), 1);
            QCOMPARE(router->removeOnUiThread.load(), 1);
            QCOMPARE(router->removeOffUiThread.load(), 0);
            QCOMPARE(cef_lifecycle_test::registeredBrowserCount(), std::size_t{0});
        }

        // Release the final CefClient reference on a non-UI thread to confirm
        // ~Client() does not touch the thread-affine CEF message router.
        std::thread worker([released = std::move(client)]() mutable { released = nullptr; });
        worker.join();

        QCOMPARE(router->removeCount.load(), 1);
        QCOMPARE(router->removeOnUiThread.load(), 1);
        QCOMPARE(router->removeOffUiThread.load(), 0);
    }

    void creationFailureRemovesRouterHandlerOnUiThread() {
        const auto uiThread = std::this_thread::get_id();
        CefRefPtr<RecordingRouter> router(new RecordingRouter(uiThread));
        CefRefPtr<CefClient> client;
        {
            CefActivityBrowser item;
            client =
                CefActivityBrowserTestPeer::attachBrowserClient(item, kActivityUrl, QStringLiteral("nav-2"), router);
            QCOMPARE(router->addCount.load(), 1);
            QCOMPARE(router->removeCount.load(), 0);

            CefActivityBrowserTestPeer::detachClientOnCreationFailure(item);
            QCOMPARE(router->removeCount.load(), 1);
            QCOMPARE(router->removeOnUiThread.load(), 1);
            QCOMPARE(router->removeOffUiThread.load(), 0);
        }

        std::thread worker([released = std::move(client)]() mutable { released = nullptr; });
        worker.join();

        QCOMPARE(router->removeCount.load(), 1);
        QCOMPARE(router->removeOffUiThread.load(), 0);
    }

    void closeDuringCreationForcesCloseOnRegistration() {
        CefRefPtr<FakeBrowser> browser(new FakeBrowser(7, kActivityUrl.toString().toStdString()));

        QCOMPARE(cef_lifecycle_test::pendingBrowserCount(), 0);
        QVERIFY(beginCefActivityBrowserCreation());
        QCOMPARE(cef_lifecycle_test::pendingBrowserCount(), 1);

        cef_lifecycle_test::setTestRuntimeClosing(true);
        QVERIFY(!beginCefActivityBrowserCreation());

        registerCefActivityBrowser(browser);
        QCOMPARE(cef_lifecycle_test::pendingBrowserCount(), 0);
        QCOMPARE(cef_lifecycle_test::registeredBrowserCount(), std::size_t{1});
        QCOMPARE(browser->fakeHost().closeCount, 1);
        QVERIFY(browser->fakeHost().lastForceClose);

        unregisterCefActivityBrowser(browser);
        QCOMPARE(cef_lifecycle_test::registeredBrowserCount(), std::size_t{0});

        cef_lifecycle_test::setTestRuntimeClosing(false);
        QVERIFY(beginCefActivityBrowserCreation());
        QCOMPARE(cef_lifecycle_test::pendingBrowserCount(), 1);
        cancelCefActivityBrowserCreation();
        QCOMPARE(cef_lifecycle_test::pendingBrowserCount(), 0);
    }

    void lateCreationClosesOnceAndDiscardsQueuedGpuErrors() {
        CefActivityBrowser item;
        CefRefPtr<RecordingRouter> router(new RecordingRouter(std::this_thread::get_id()));
        CefRefPtr<FakeBrowser> browser(new FakeBrowser(8, kActivityUrl.toString().toStdString()));
        auto client =
            CefActivityBrowserTestPeer::attachBrowserClient(item, kActivityUrl, QStringLiteral("nav"), router);
        QVERIFY(beginCefActivityBrowserCreation());
        cef_lifecycle_test::setTestRuntimeClosing(true);
        client->GetLifeSpanHandler()->OnAfterCreated(browser);
        QCOMPARE(browser->fakeHost().closeCount, 1);
        const auto generation = CefActivityBrowserTestPeer::browserContextGeneration(item);
        CefActivityBrowserTestPeer::deliverGpuImportFailure(item, generation, QStringLiteral("closed frame"));
        client->GetLifeSpanHandler()->OnBeforeClose(browser);
        QCoreApplication::sendPostedEvents(&item, QEvent::MetaCall);
        QVERIFY(item.error().isEmpty());
        QCOMPARE(cef_lifecycle_test::registeredBrowserCount(), std::size_t{0});
        QCOMPARE(cef_lifecycle_test::pendingBrowserCount(), 0);
    }

    void unboundPreviewDoesNotLoopUntilRendererBinds() {
        test_support::SessionHarness h;
        QVERIFY(h.ready());
        h.session->joinVoiceChannel(1, 10);
        h.calls.simulateConnected(h.session->call()->id());
        QTRY_VERIFY(h.session->call() && h.session->call()->connected());

        auto* session = new ActivitySession(&h.auth,
                                            &h.api,
                                            h.session->users(),
                                            h.http.baseUrl(),
                                            QStringLiteral("board"),
                                            h.session.get(),
                                            &h.activitySocket);
        session->setCall(h.session->call());
        session->open();
        QTRY_VERIFY(!session->apps().empty());
        session->choose(QStringLiteral("board"));
        QTRY_VERIFY(h.activitySocket.isOpen());
        const handlers::ActivitySnapshotFrame snap{
            .activity_id = "activity-one",
            .app_id = "board",
            .revision = 1,
            .server_time_ms = 100'000,
            .participants = {{.user_id = handlers::UserId{42}}, {.user_id = handlers::UserId{7}}},
            .state = *driscord::api::parse<rfl::Generic>(R"({"turn":1})"),
        };
        h.activitySocket.frame(driscord::api::write(handlers::ActivityServerFrame{snap}));
        QTRY_VERIFY(session->connected());
        QVERIFY(session->bridge() != nullptr);
        const QUrl url = session->browserUrl();
        QVERIFY(url.isValid());
        QVERIFY(session->acceptNavigation(url, true));
        const QString nav = session->previewNavigation();
        QVERIFY(!nav.isEmpty());

        QQuickWindow window;
        window.resize(320, 240);
        CefActivityBrowser item;
        item.setSize(QSizeF(320, 240));
        item.setActivities(session);
        item.setBridge(session->bridge());

        CefRefPtr<RecordingRouter> router(new RecordingRouter(std::this_thread::get_id()));
        CefRefPtr<FakeBrowser> browser(new FakeBrowser(9, url.toString().toStdString()));
        auto client = CefActivityBrowserTestPeer::attachBrowserClient(item, url, nav, router);
        client->GetLifeSpanHandler()->OnAfterCreated(browser);
        item.setParentItem(window.contentItem());
        QVERIFY(item.error().isEmpty());

        session->setVideoSurfaceRequested(true);
        QCoreApplication::processEvents();
        CefActivityBrowserTestPeer::resetBrowserPreviewCounters(item);

        // Before the renderer binds, synchronizing demand must NOT schedule a 0ms preview loop.
        for (int i = 0; i < 5; ++i) {
            CefActivityBrowserTestPeer::synchronizeBrowser(item);
            QCoreApplication::processEvents();
        }
        QCOMPARE(CefActivityBrowserTestPeer::browserPreviewScheduleCount(item), 0);
        QCOMPARE(CefActivityBrowserTestPeer::browserPreviewRunCount(item), 0);
        QVERIFY(!CefActivityBrowserTestPeer::browserPreviewScheduled(item));

        // Once the renderer binds on the trusted main frame, reconcile wakes once and runs preview once.
        CefActivityBrowserTestPeer::bindBrowserRenderer(item, browser, browser->GetMainFrame(), 42);
        QCOMPARE(CefActivityBrowserTestPeer::browserPreviewScheduleCount(item), 1);
        QVERIFY(CefActivityBrowserTestPeer::browserPreviewScheduled(item));
        QCoreApplication::processEvents();
        QCOMPARE(CefActivityBrowserTestPeer::browserPreviewRunCount(item), 1);
        QCOMPARE(CefActivityBrowserTestPeer::browserPreviewScheduleCount(item), 1);
        QVERIFY(!CefActivityBrowserTestPeer::browserPreviewScheduled(item));

        CefActivityBrowserTestPeer::bindBrowserRenderer(item, browser, browser->GetMainFrame(), 43);
        QVERIFY(CefActivityBrowserTestPeer::browserPreviewScheduled(item));
        client->GetLifeSpanHandler()->OnBeforeClose(browser);
        QCoreApplication::sendPostedEvents(&item, QEvent::MetaCall);
        QVERIFY(!CefActivityBrowserTestPeer::browserPreviewScheduled(item));
        QCOMPARE(CefActivityBrowserTestPeer::browserPreviewRunCount(item), 1);
        QVERIFY(!CefActivityBrowserTestPeer::hasClient(item));
    }

    void staleGpuImportFailureRejectedAfterContextReset() {
        CefActivityBrowser item;
        const auto gen0 = CefActivityBrowserTestPeer::browserContextGeneration(item);
        QVERIFY(item.error().isEmpty());

        // Queue a GPU import failure from gen0, then reset the context before GUI delivery.
        CefActivityBrowserTestPeer::deliverGpuImportFailure(item, gen0, QStringLiteral("stale import failure"));
        CefActivityBrowserTestPeer::resetBrowserContext(item);
        const auto gen1 = CefActivityBrowserTestPeer::browserContextGeneration(item);
        QVERIFY(gen1 > gen0);

        QCoreApplication::processEvents();
        QVERIFY(item.error().isEmpty());

        // A failure for the current generation IS delivered.
        CefActivityBrowserTestPeer::deliverGpuImportFailure(item, gen1, QStringLiteral("current import failure"));
        QCoreApplication::processEvents();
        QCOMPARE(item.error(), QStringLiteral("current import failure"));
    }

#if defined(Q_OS_LINUX)
    void smokeDelayedGpuRetryCancelledOnBeforeClose() {
        bool completedCalled = false;
        auto client = createCefActivitySmokeBrowser([&](bool) { completedCalled = true; }, nullptr);
        QVERIFY(client != nullptr);

        CefRefPtr<FakeBrowser> browser(new FakeBrowser(11, kActivityUrl.toString().toStdString()));
        client->GetLifeSpanHandler()->OnAfterCreated(browser);
        QCOMPARE(cef_lifecycle_test::registeredBrowserCount(), std::size_t{1});

        // Arm the delayed GPU retry timer as OnAcceleratedPaint does when the pool is full.
        cef_lifecycle_test::triggerSmokeGpuRetry(client, browser);
        QVERIFY(cef_lifecycle_test::smokeGpuRetryActive(client));

        // Closing the browser must stop and cancel the retry before unregistering.
        client->GetLifeSpanHandler()->OnBeforeClose(browser);
        QVERIFY(!cef_lifecycle_test::smokeGpuRetryActive(client));
        QCOMPARE(cef_lifecycle_test::registeredBrowserCount(), std::size_t{0});

        QCoreApplication::processEvents();
        QCOMPARE(browser->fakeHost().invalidateCount, 0);
        QVERIFY(!completedCalled);
    }
#endif

    void onBeforeCloseSurvivesOwnerDestructionAndResetContextInSignals() {
        const auto uiThread = std::this_thread::get_id();

        // 1. Destroying CefActivityBrowser synchronously inside fileDialogFinished during OnBeforeClose().
        {
            CefRefPtr<RecordingRouter> router(new RecordingRouter(uiThread));
            CefRefPtr<FakeBrowser> browser(new FakeBrowser(21, kActivityUrl.toString().toStdString()));
            CefRefPtr<FakeFileDialogCallback> callback(new FakeFileDialogCallback());

            auto item = std::make_unique<CefActivityBrowser>();
            auto client = CefActivityBrowserTestPeer::attachBrowserClient(*item,
                                                                          kActivityUrl,
                                                                          QStringLiteral("nav-close-1"),
                                                                          router);
            client->GetLifeSpanHandler()->OnAfterCreated(browser);
            CefActivityBrowserTestPeer::setFileDialogCallback(*item, callback, QStringLiteral("dlg-1"));
            CefActivityBrowserTestPeer::setFullscreenState(*item, true);

            bool destroyedInDialogFinish = false;
            QObject::connect(
                item.get(),
                &CefActivityBrowser::fileDialogFinished,
                item.get(),
                [&](const QString& id) {
                    QCOMPARE(id, QStringLiteral("dlg-1"));
                    destroyedInDialogFinish = true;
                    item.reset();
                },
                Qt::DirectConnection);

            client->GetLifeSpanHandler()->OnBeforeClose(browser);
            QVERIFY(destroyedInDialogFinish);
            QVERIFY(!item);
            QCOMPARE(callback->cancelCount, 1);
            QCOMPARE(router->removeCount.load(), 1);
            QCOMPARE(router->removeOnUiThread.load(), 1);
        }

        // 2. Calling resetContext() and attaching a new client inside fullscreenChanged during OnBeforeClose().
        {
            CefRefPtr<RecordingRouter> router1(new RecordingRouter(uiThread));
            CefRefPtr<RecordingRouter> router2(new RecordingRouter(uiThread));
            CefRefPtr<FakeBrowser> browser1(new FakeBrowser(22, kActivityUrl.toString().toStdString()));
            CefRefPtr<FakeBrowser> browser2(new FakeBrowser(23, kActivityUrl.toString().toStdString()));

            CefActivityBrowser item;
            auto client1 = CefActivityBrowserTestPeer::attachBrowserClient(item,
                                                                           kActivityUrl,
                                                                           QStringLiteral("nav-close-2a"),
                                                                           router1);
            client1->GetLifeSpanHandler()->OnAfterCreated(browser1);
            CefActivityBrowserTestPeer::setFullscreenState(item, true);

            CefRefPtr<CefClient> client2;
            bool reattached = false;
            const auto conn = QObject::connect(
                &item,
                &CefActivityBrowser::fullscreenChanged,
                &item,
                [&] {
                    if (reattached || item.fullscreen())
                        return;
                    reattached = true;
                    CefActivityBrowserTestPeer::resetBrowserContext(item);
                    client2 = CefActivityBrowserTestPeer::attachBrowserClient(item,
                                                                              kActivityUrl,
                                                                              QStringLiteral("nav-close-2b"),
                                                                              router2);
                    client2->GetLifeSpanHandler()->OnAfterCreated(browser2);
                },
                Qt::DirectConnection);

            client1->GetLifeSpanHandler()->OnBeforeClose(browser1);
            QObject::disconnect(conn);
            QVERIFY(reattached);
            QVERIFY(CefActivityBrowserTestPeer::hasClient(item));
            QCOMPARE(router1->removeCount.load(), 1);
            QCOMPARE(router2->addCount.load(), 1);
            QCOMPARE(router2->removeCount.load(), 0);

            client2->GetLifeSpanHandler()->OnBeforeClose(browser2);
            QCOMPARE(router2->removeCount.load(), 1);
        }
    }

    void realCreateFailureWhenRuntimeClosingDetachesRouterAndReportsError() {
        test_support::SessionHarness h;
        QVERIFY(h.ready());
        h.session->joinVoiceChannel(1, 10);
        h.calls.simulateConnected(h.session->call()->id());
        QTRY_VERIFY(h.session->call() && h.session->call()->connected());

        auto* session = new ActivitySession(&h.auth,
                                            &h.api,
                                            h.session->users(),
                                            h.http.baseUrl(),
                                            QStringLiteral("board"),
                                            h.session.get(),
                                            &h.activitySocket);
        session->setCall(h.session->call());
        session->open();
        QTRY_VERIFY(!session->apps().empty());
        session->choose(QStringLiteral("board"));
        QTRY_VERIFY(h.activitySocket.isOpen());
        const handlers::ActivitySnapshotFrame snap{
            .activity_id = "activity-one",
            .app_id = "board",
            .revision = 1,
            .server_time_ms = 100'000,
            .participants = {{.user_id = handlers::UserId{42}}, {.user_id = handlers::UserId{7}}},
            .state = *driscord::api::parse<rfl::Generic>(R"({"turn":1})"),
        };
        h.activitySocket.frame(driscord::api::write(handlers::ActivityServerFrame{snap}));
        QTRY_VERIFY(session->connected());
        QVERIFY(session->bridge() != nullptr);

        const auto uiThread = std::this_thread::get_id();
        CefRefPtr<RecordingRouter> router(new RecordingRouter(uiThread));
        QQuickWindow window;
        window.resize(320, 240);
        CefActivityBrowser item;
        item.setSize(QSizeF(320, 240));
        CefActivityBrowserTestPeer::setTestRouter(item, router);
        item.setActivities(session);
        item.setBridge(session->bridge());

        // Transition runtime to closing during Impl::create() (between cefActivitiesReady() and
        // beginCefActivityBrowserCreation()) to exercise the real production creation-failure cleanup.
        bool closedMidCreate = false;
        const auto conn = QObject::connect(
            &item,
            &CefActivityBrowser::urlChanged,
            &item,
            [&] {
                if (closedMidCreate)
                    return;
                closedMidCreate = true;
                cef_lifecycle_test::setTestRuntimeClosing(true);
            },
            Qt::DirectConnection);

        item.setParentItem(window.contentItem());
        QObject::disconnect(conn);

        QVERIFY(closedMidCreate);
        QCOMPARE(item.error(), QStringLiteral("The CEF activity runtime is closing"));
        QCOMPARE(cef_lifecycle_test::pendingBrowserCount(), 0);
        QVERIFY(!CefActivityBrowserTestPeer::hasClient(item));
        QCOMPARE(router->addCount.load(), 1);
        QCOMPARE(router->addOnUiThread.load(), 1);
        QCOMPARE(router->removeCount.load(), 1);
        QCOMPARE(router->removeOnUiThread.load(), 1);
        QCOMPARE(router->removeOffUiThread.load(), 0);
    }

    void synchronizeCachesWindowlessFrameRateAcrossRepeatedCalls() {
        cef_lifecycle_test::installTestRuntime(true, false);
        const auto resetRuntime = qScopeGuard([] { cef_lifecycle_test::resetTestRuntime(); });

        test_support::SessionHarness h;
        QVERIFY(h.ready());
        h.session->joinVoiceChannel(1, 10);
        h.calls.simulateConnected(h.session->call()->id());
        QTRY_VERIFY(h.session->call() && h.session->call()->connected());

        auto* session = new ActivitySession(&h.auth,
                                            &h.api,
                                            h.session->users(),
                                            h.http.baseUrl(),
                                            QStringLiteral("board"),
                                            h.session.get(),
                                            &h.activitySocket);
        session->setCall(h.session->call());
        session->open();
        QTRY_VERIFY(!session->apps().empty());
        session->choose(QStringLiteral("board"));
        QTRY_VERIFY(h.activitySocket.isOpen());
        const handlers::ActivitySnapshotFrame snap{
            .activity_id = "activity-one",
            .app_id = "board",
            .revision = 1,
            .server_time_ms = 100'000,
            .participants = {{.user_id = handlers::UserId{42}}, {.user_id = handlers::UserId{7}}},
            .state = *driscord::api::parse<rfl::Generic>(R"({"turn":1})"),
        };
        h.activitySocket.frame(driscord::api::write(handlers::ActivityServerFrame{snap}));
        QTRY_VERIFY(session->connected());
        const QUrl url = session->browserUrl();
        QVERIFY(session->acceptNavigation(url, true));

        QQuickWindow window;
        window.resize(320, 240);
        CefActivityBrowser item;
        item.setSize(QSizeF(320, 240));
        item.setActivities(session);
        item.setBridge(session->bridge());

        CefRefPtr<RecordingRouter> router(new RecordingRouter(std::this_thread::get_id()));
        CefRefPtr<FakeBrowser> browser(new FakeBrowser(11, url.toString().toStdString()));
        auto client = CefActivityBrowserTestPeer::attachBrowserClient(item, url, session->previewNavigation(), router);
        client->GetLifeSpanHandler()->OnAfterCreated(browser);
        item.setParentItem(window.contentItem());
        QCoreApplication::processEvents();

        auto* host = static_cast<FakeBrowserHost*>(browser->GetHost().get());
        QCOMPARE(host->lastFrameRate, 60);
        const int afterInitialSync = host->setFrameRateCount;
        QCOMPARE(afterInitialSync, 1);

        // Repeated synchronize() ticks with unchanged FPS must not call SetWindowlessFrameRate again.
        for (int i = 0; i < 10; ++i) CefActivityBrowserTestPeer::synchronizeBrowser(item);
        QCOMPARE(host->setFrameRateCount, afterInitialSync);

        // Changing target FPS updates SetWindowlessFrameRate exactly once.
        session->setPictureInPicture(true);
        item.setVideoFps(30);
        CefActivityBrowserTestPeer::synchronizeBrowser(item);
        QCOMPARE(host->lastFrameRate, 30);
        QCOMPARE(host->setFrameRateCount, afterInitialSync + 1);
        CefActivityBrowserTestPeer::synchronizeBrowser(item);
        QCOMPARE(host->setFrameRateCount, afterInitialSync + 1);

        client->GetLifeSpanHandler()->OnBeforeClose(browser);
    }
};

QTEST_MAIN(CefActivityLifecycleTest)
#include "test_cef_activity_lifecycle.moc"
